// Copyright (c) 2025 ChenKS12138

#include "recording_observer.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "absl/strings/escaping.h"

namespace AirBeamDoctor {

RecordingObserver& RecordingObserver::GetInstance() {
  static RecordingObserver instance;
  return instance;
}

void RecordingObserver::SetOutputPath(const std::string& path) {
  std::lock_guard<std::mutex> lock(mtx_);
  output_path_ = path;
  snapshot_.metadata.version = "1.0";

  auto now = std::chrono::system_clock::now();
  auto now_time_t = std::chrono::system_clock::to_time_t(now);
  std::stringstream ss;
  ss << std::put_time(std::gmtime(&now_time_t), "%Y-%m-%dT%H:%M:%SZ");
  snapshot_.metadata.record_time = ss.str();
}

void RecordingObserver::SetAudioPcmPath(const std::string& path) {
  std::lock_guard<std::mutex> lock(mtx_);
  audio_pcm_path_ = path;
  snapshot_.metadata.audio_pcm_path = path;
}

void RecordingObserver::OnEnvironmentGenerated(const std::string& sid,
                                               const std::string& sci,
                                               uint64_t ssrc, uint16_t seq) {
  std::lock_guard<std::mutex> lock(mtx_);
  snapshot_.env_sid = sid;
  snapshot_.env_sci = sci;
  snapshot_.env_ssrc = ssrc;
  snapshot_.env_seq_number = seq;
}

void RecordingObserver::OnAfterRtspExchange(
    const AirBeamCore::raop::RtspReqMessage& request,
    const AirBeamCore::raop::RtspRespMessage& response) {
  std::lock_guard<std::mutex> lock(mtx_);

  RtspExchangeRecord record;
  record.seq = rtsp_seq_++;

  record.request_method =
      request.GetStartLine().substr(0, request.GetStartLine().find(' '));

  size_t uri_start = request.GetStartLine().find(' ') + 1;
  size_t uri_end = request.GetStartLine().rfind(' ');
  record.request_uri =
      request.GetStartLine().substr(uri_start, uri_end - uri_start);

  for (const auto& [key, value] : request.GetHeaders()) {
    record.request_headers.emplace_back(key, value);
  }
  record.request_body = request.GetBody();

  auto status_line = response.GetStartLine();
  size_t first_space = status_line.find(' ');
  size_t second_space = status_line.find(' ', first_space + 1);
  record.response_status_code = std::stoul(
      status_line.substr(first_space + 1, second_space - first_space - 1));
  record.response_status_text = status_line.substr(second_space + 1);

  for (const auto& [key, value] : response.GetHeaders()) {
    record.response_headers.emplace_back(key, value);
  }
  record.response_body = response.GetBody();

  snapshot_.rtsp_exchanges.push_back(record);
}

void RecordingObserver::OnRtpPacket(uint8_t proto, uint8_t type, uint16_t seq,
                                    uint32_t timestamp, uint32_t ssrc,
                                    const uint8_t* payload, size_t len) {
  std::lock_guard<std::mutex> lock(mtx_);

  RtpPacketRecord record;
  record.seq = rtp_seq_++;
  record.proto = proto;
  record.type = type;
  record.rtp_seq = seq;
  record.timestamp = timestamp;
  record.ssrc = ssrc;

  std::string payload_str(reinterpret_cast<const char*>(payload), len);
  record.payload_base64 = absl::Base64Escape(payload_str);

  snapshot_.rtp_packets.push_back(record);
}

bool RecordingObserver::SaveToFile() {
  std::lock_guard<std::mutex> lock(mtx_);

  std::ofstream ofs(output_path_);
  if (!ofs.is_open()) {
    return false;
  }

  ofs << "{\n";
  ofs << "  \"metadata\": {\n";
  ofs << "    \"version\": \"" << snapshot_.metadata.version << "\",\n";
  ofs << "    \"record_time\": \"" << snapshot_.metadata.record_time << "\",\n";
  ofs << "    \"audio_pcm_path\": \"" << snapshot_.metadata.audio_pcm_path
      << "\"\n";
  ofs << "  },\n";

  ofs << "  \"environment\": {\n";
  ofs << "    \"sid\": \"" << snapshot_.env_sid << "\",\n";
  ofs << "    \"sci\": \"" << snapshot_.env_sci << "\",\n";
  ofs << "    \"ssrc\": " << snapshot_.env_ssrc << ",\n";
  ofs << "    \"seq_number\": " << snapshot_.env_seq_number << ",\n";
  ofs << "    \"ntp_timestamps\": [";
  for (size_t i = 0; i < snapshot_.env_ntp_timestamps.size(); ++i) {
    if (i > 0) ofs << ", ";
    ofs << snapshot_.env_ntp_timestamps[i];
  }
  ofs << "]\n";
  ofs << "  },\n";

  ofs << "  \"rtsp_exchanges\": [\n";
  for (size_t i = 0; i < snapshot_.rtsp_exchanges.size(); ++i) {
    const auto& exchange = snapshot_.rtsp_exchanges[i];
    ofs << "    {\n";
    ofs << "      \"seq\": " << exchange.seq << ",\n";
    ofs << "      \"request\": {\n";
    ofs << "        \"method\": \"" << exchange.request_method << "\",\n";
    ofs << "        \"uri\": \"" << exchange.request_uri << "\",\n";
    ofs << "        \"headers\": {\n";
    for (size_t j = 0; j < exchange.request_headers.size(); ++j) {
      const auto& [key, value] = exchange.request_headers[j];
      ofs << "          \"" << key << "\": \"" << value << "\"";
      if (j < exchange.request_headers.size() - 1) ofs << ",";
      ofs << "\n";
    }
    ofs << "        },\n";
    ofs << "        \"body\": \"" << absl::CEscape(exchange.request_body)
        << "\"\n";
    ofs << "      },\n";
    ofs << "      \"response\": {\n";
    ofs << "        \"status_code\": " << exchange.response_status_code
        << ",\n";
    ofs << "        \"status_text\": \"" << exchange.response_status_text
        << "\",\n";
    ofs << "        \"headers\": {\n";
    for (size_t j = 0; j < exchange.response_headers.size(); ++j) {
      const auto& [key, value] = exchange.response_headers[j];
      ofs << "          \"" << key << "\": \"" << value << "\"";
      if (j < exchange.response_headers.size() - 1) ofs << ",";
      ofs << "\n";
    }
    ofs << "        },\n";
    ofs << "        \"body\": \"" << absl::CEscape(exchange.response_body)
        << "\"\n";
    ofs << "      }\n";
    ofs << "    }";
    if (i < snapshot_.rtsp_exchanges.size() - 1) ofs << ",";
    ofs << "\n";
  }
  ofs << "  ],\n";

  ofs << "  \"rtp_packets\": [\n";
  for (size_t i = 0; i < snapshot_.rtp_packets.size(); ++i) {
    const auto& pkt = snapshot_.rtp_packets[i];
    ofs << "    {\n";
    ofs << "      \"seq\": " << pkt.seq << ",\n";
    ofs << "      \"proto\": " << static_cast<int>(pkt.proto) << ",\n";
    ofs << "      \"type\": " << static_cast<int>(pkt.type) << ",\n";
    ofs << "      \"rtp_seq\": " << pkt.rtp_seq << ",\n";
    ofs << "      \"timestamp\": " << pkt.timestamp << ",\n";
    ofs << "      \"ssrc\": " << pkt.ssrc << ",\n";
    ofs << "      \"payload_base64\": \"" << pkt.payload_base64 << "\"\n";
    ofs << "    }";
    if (i < snapshot_.rtp_packets.size() - 1) ofs << ",";
    ofs << "\n";
  }
  ofs << "  ]\n";

  ofs << "}\n";

  return true;
}

}  // namespace AirBeamDoctor