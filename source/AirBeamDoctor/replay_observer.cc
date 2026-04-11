// Copyright (c) 2025 ChenKS12138

#include "replay_observer.h"

#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "absl/strings/escaping.h"

namespace AirBeamDoctor {

using json = nlohmann::json;

ReplayObserver& ReplayObserver::GetInstance() {
  static ReplayObserver instance;
  return instance;
}

bool ReplayObserver::LoadFromFile(const std::string& path) {
  std::lock_guard<std::mutex> lock(mtx_);

  std::ifstream ifs(path);
  if (!ifs.is_open()) {
    return false;
  }

  try {
    json j;
    ifs >> j;

    if (j.contains("environment")) {
      auto& env = j["environment"];
      if (env.contains("sid"))
        snapshot_.env_sid = env["sid"].get<std::string>();
      if (env.contains("sci"))
        snapshot_.env_sci = env["sci"].get<std::string>();
      if (env.contains("ssrc"))
        snapshot_.env_ssrc = env["ssrc"].get<uint64_t>();
      if (env.contains("seq_number"))
        snapshot_.env_seq_number = env["seq_number"].get<uint16_t>();
    }

    if (j.contains("rtsp_exchanges") && j["rtsp_exchanges"].is_array()) {
      for (const auto& exchange : j["rtsp_exchanges"]) {
        RtspExchangeRecord record;
        record.seq = exchange.value("seq", 0u);

        if (exchange.contains("request")) {
          auto& req = exchange["request"];
          record.request_method = req.value("method", "");
          record.request_uri = req.value("uri", "");
          if (req.contains("headers") && req["headers"].is_object()) {
            for (auto& [key, value] : req["headers"].items()) {
              record.request_headers.emplace_back(key,
                                                  value.get<std::string>());
            }
          }
          record.request_body = req.value("body", "");
        }

        if (exchange.contains("response")) {
          auto& resp = exchange["response"];
          record.response_status_code = resp.value("status_code", 0u);
          record.response_status_text = resp.value("status_text", "");
          if (resp.contains("headers") && resp["headers"].is_object()) {
            for (auto& [key, value] : resp["headers"].items()) {
              record.response_headers.emplace_back(key,
                                                   value.get<std::string>());
            }
          }
          record.response_body = resp.value("body", "");
        }

        snapshot_.rtsp_exchanges.push_back(record);
      }
    }

    if (j.contains("rtp_packets") && j["rtp_packets"].is_array()) {
      for (const auto& pkt : j["rtp_packets"]) {
        RtpPacketRecord record;
        record.seq = pkt.value("seq", 0u);
        record.proto = pkt.value("proto", 0);
        record.type = pkt.value("type", 0);
        record.rtp_seq = pkt.value("rtp_seq", (uint16_t)0);
        record.timestamp = pkt.value("timestamp", 0u);
        record.ssrc = pkt.value("ssrc", 0u);
        if (pkt.contains("payload_base64")) {
          std::string b64 = pkt["payload_base64"].get<std::string>();
          absl::Base64Unescape(b64, &record.payload_base64);
        }
        snapshot_.rtp_packets.push_back(record);
      }
    }

    return true;
  } catch (const std::exception& e) {
    return false;
  }
}

bool ReplayObserver::GetDeterministicEnvironment(std::string& sid,
                                                 std::string& sci,
                                                 uint64_t& ssrc,
                                                 uint16_t& seq) {
  std::lock_guard<std::mutex> lock(mtx_);
  sid = snapshot_.env_sid;
  sci = snapshot_.env_sci;
  ssrc = snapshot_.env_ssrc;
  seq = snapshot_.env_seq_number;
  return true;
}

VerificationResult ReplayObserver::VerifyRtspExchange(
    const AirBeamCore::raop::RtspReqMessage& request,
    AirBeamCore::raop::RtspRespMessage& response) {
  if (current_rtsp_idx_ >= snapshot_.rtsp_exchanges.size()) {
    return {false, "No more recorded RTSP exchanges"};
  }

  const auto& recorded = snapshot_.rtsp_exchanges[current_rtsp_idx_];

  std::string actual_method =
      request.GetStartLine().substr(0, request.GetStartLine().find(' '));
  if (actual_method != recorded.request_method) {
    return {false, "Request method mismatch: expected " +
                       recorded.request_method + ", got " + actual_method};
  }

  size_t uri_start = request.GetStartLine().find(' ') + 1;
  size_t uri_end = request.GetStartLine().rfind(' ');
  std::string actual_uri =
      request.GetStartLine().substr(uri_start, uri_end - uri_start);

  size_t actual_sid_pos = actual_uri.rfind('/');
  size_t recorded_sid_pos = recorded.request_uri.rfind('/');
  if (actual_sid_pos != std::string::npos &&
      recorded_sid_pos != std::string::npos) {
    std::string actual_sid = actual_uri.substr(actual_sid_pos);
    std::string recorded_sid = recorded.request_uri.substr(recorded_sid_pos);
    if (actual_sid != recorded_sid) {
      return {false, "Request URI SID mismatch"};
    }
  }

  current_rtsp_idx_++;
  return {true, ""};
}

VerificationResult ReplayObserver::VerifyRtpPacket(
    uint8_t proto, uint8_t type, uint16_t rtp_seq, uint32_t timestamp,
    uint32_t ssrc, const uint8_t* payload, size_t payload_len) {
  if (current_rtp_idx_ >= snapshot_.rtp_packets.size()) {
    return {false, "No more recorded RTP packets"};
  }

  const auto& recorded = snapshot_.rtp_packets[current_rtp_idx_];

  if (ssrc != recorded.ssrc) {
    return {false, "RTP SSRC mismatch"};
  }

  if (payload_len != recorded.payload_base64.size()) {
    return {false, "RTP payload length mismatch"};
  }

  if (payload && !recorded.payload_base64.empty()) {
    if (memcmp(payload, recorded.payload_base64.data(), payload_len) != 0) {
      return {false, "RTP payload content mismatch"};
    }
  }

  current_rtp_idx_++;
  return {true, ""};
}

bool ReplayObserver::OnBeforeRtspExchange(
    const AirBeamCore::raop::RtspReqMessage& request,
    AirBeamCore::raop::RtspRespMessage& response) {
  std::lock_guard<std::mutex> lock(mtx_);

  size_t idx_before = current_rtsp_idx_;
  auto result = VerifyRtspExchange(request, response);
  if (!result.success) {
    return false;
  }

  const auto& recorded = snapshot_.rtsp_exchanges[idx_before];

  std::string headers_str;
  for (const auto& [key, value] : recorded.response_headers) {
    headers_str += key + ": " + value + "\r\n";
  }

  std::string response_str = "RTSP/1.0 " +
                             std::to_string(recorded.response_status_code) +
                             " " + recorded.response_status_text + "\r\n" +
                             headers_str + "\r\n" + recorded.response_body;

  auto parsed = AirBeamCore::raop::RtspMessage::Parse(response_str);
  response = *static_cast<AirBeamCore::raop::RtspRespMessage*>(&parsed);

  return true;
}

void ReplayObserver::OnRtpPacket(uint8_t proto, uint8_t type, uint16_t seq,
                                 uint32_t timestamp, uint32_t ssrc,
                                 const uint8_t* payload, size_t len) {
  std::lock_guard<std::mutex> lock(mtx_);

  auto result =
      VerifyRtpPacket(proto, type, seq, timestamp, ssrc, payload, len);
}

size_t ReplayObserver::GetRtspExchangeCount() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return snapshot_.rtsp_exchanges.size();
}

size_t ReplayObserver::GetRtpPacketCount() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return snapshot_.rtp_packets.size();
}

size_t ReplayObserver::GetCurrentRtspIndex() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return current_rtsp_idx_;
}

size_t ReplayObserver::GetCurrentRtpIndex() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return current_rtp_idx_;
}

}  // namespace AirBeamDoctor
