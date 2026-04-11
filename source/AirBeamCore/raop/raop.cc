// Copyright (c) 2025 ChenKS12138

#include "raop.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>

#include "absl/strings/numbers.h"
#include "constants.h"
#include "fmt/core.h"
#include "helper/errcode.h"
#include "helper/logger.h"
#include "helper/network.h"
#include "helper/random.h"
#include "rtp.h"
#include "rtsp.h"

namespace AirBeamCore {

namespace raop {

using namespace helper;

void Raop::Start() {
  if (observer_) {
    rtsp_client_.SetObserver(observer_);
  }

  if (observer_ && observer_->ShouldSkipNetwork()) {
    GenerateID();
    Announce();
    Setup();
    Record();
    is_started_ = true;
    return;
  }

  int ret = rtsp_client_.Connect(rtsp_ip_addr_, rtsp_port_);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.Connect failed, ret=%d", ret);
    return;
  }

  GenerateID();
  Announce();
  BindCtrlAndTimePort();
  Setup();
  Record();
  SyncStart();
  KeepAlive();
  FirstSendSync();
  is_started_ = true;
}

void Raop::Stop() {
  if (!is_started_) return;
  should_stop_.store(true);

  ctrl_server_.Close();
  time_server_.Close();
  audio_server_.Close();

  for (auto& t : threads_) {
    if (t.joinable()) {
      t.join();
    }
  }
  threads_.clear();

  if (rtsp_client_.GetRemoteNetAddr().ip_.length() > 0) {
    std::string uri = fmt::format("rtsp://{}/{}", rtsp_ip_addr_, sid_);
    auto request =
        AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
            .SetMethod("TEARDOWN")
            .SetUri(uri)
            .AddHeader("CSeq", std::to_string(status_.seq_number.fetch_add(1)))
            .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
            .AddHeader("Client-Instance", sci_)
            .AddHeader("Session", "1")
            .Build();
    RtspRespMessage response;
    rtsp_client_.DoRequest(request, response);
  }

  rtsp_client_.Close();
  is_started_ = false;
}

void Raop::AcceptFrame() {
  if (!is_started_) return;

  if (observer_ && observer_->ShouldSkipAcceptFrame()) {
    return;
  }

  auto now = NtpTime::Now();
  uint64_t now_ts = now.IntoTimestamp(kSampleRate44100);
  if (now_ts < (status_.head_ts + kPCMChunkLength)) {
    uint64_t sleep_frames = (status_.head_ts + kPCMChunkLength) - now_ts;
    auto sleep_duration =
        std::chrono::seconds(sleep_frames / kSampleRate44100) +
        std::chrono::nanoseconds((sleep_frames % kSampleRate44100) *
                                 1'000'000'000ULL / kSampleRate44100);
    std::this_thread::sleep_for(sleep_duration);
  }
}

void Raop::SendChunk(const RtpAudioPacketChunk& chunk) {
  if (!is_started_) return;

  uint16_t seq = status_.seq_number.fetch_add(1);
  RtpAudioPacket packet;
  packet.header.proto = 0x80;
  packet.header.type = first_pkt_ ? 0xE0 : 0x60;
  packet.header.seq = seq;
  packet.timestamp = status_.head_ts;
  packet.ssrc = ssrc_;
  packet.data = chunk;
  first_pkt_ = false;
  std::vector<uint8_t> buffer;
  packet.Serialize(buffer);

  if (observer_ && observer_->ShouldSkipNetwork()) {
    observer_->OnRtpPacket(packet.header.proto, packet.header.type,
                           packet.header.seq, packet.timestamp, packet.ssrc,
                           buffer.data() + 12, buffer.size() - 12);
    status_.head_ts += kPCMChunkLength;
    return;
  }

  if (observer_) {
    observer_->OnRtpPacket(packet.header.proto, packet.header.type,
                           packet.header.seq, packet.timestamp, packet.ssrc,
                           buffer.data() + 12, buffer.size() - 12);
  }

  std::string data(reinterpret_cast<const char*>(buffer.data()), buffer.size());
  int ret = audio_server_.Write(remote_audio_addr_, data);
  if (ret != kOk) {
    ABDebugLog("audio_server_.Write failed, ret=%d", ret);
    return;
  }
  status_.head_ts += kPCMChunkLength;
}

void Raop::SetVolume(uint8_t volume_percent) {
  uint16_t seq = status_.seq_number.fetch_add(1);
  Volume volume = Volume::FromPercent(volume_percent);
  std::string body = fmt::format("volume: {}\r\n", volume.GetValue());
  std::string uri = fmt::format("rtsp://{}/{}", rtsp_ip_addr_, sid_);

  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("SET_PARAMETER")
          .SetUri(uri)
          .AddHeader("Content-Type", "text/parameters")
          .AddHeader("Content-Length", std::to_string(body.size()))
          .AddHeader("CSeq", std::to_string(seq))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .AddHeader("Session", "1")
          .SetBody(body)
          .Build();
  RtspRespMessage response;
  int ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
  }
}

void Raop::GenerateID() {
  uint16_t seq_num = status_.seq_number.load();
  uint64_t ssrc_u64 = ssrc_;
  if (observer_ &&
      observer_->GetDeterministicEnvironment(sid_, sci_, ssrc_u64, seq_num)) {
    ssrc_ = static_cast<uint32_t>(ssrc_u64);
    status_.seq_number = seq_num;
    return;
  }

  constexpr int kSidLen = 10;
  sid_ = helper::RandomGenerator::GetInstance().GenNumStr(kSidLen);
  constexpr int kSciLen = 16;
  sci_ = helper::RandomGenerator::GetInstance().GenHexStr(kSciLen);
  ssrc_ =
      static_cast<uint32_t>(helper::RandomGenerator::GetInstance().GenU64());

  if (observer_) {
    observer_->OnEnvironmentGenerated(sid_, sci_, static_cast<uint64_t>(ssrc_),
                                      status_.seq_number.load());
  }
}

void Raop::Announce() {
  std::string uri = fmt::format("rtsp://{}/{}", rtsp_ip_addr_, sid_);

  std::vector<std::tuple<std::string, std::string>> sdp_map = {
      {"v", "0"},
      {"o", fmt::format("iTunes {} 0 IN IP4 {}", sid_,
                        rtsp_client_.GetLocalNetAddr().ip_)},
      {"s", "iTunes"},
      {"c", fmt::format("IN IP4 {}", rtsp_ip_addr_)},
      {"t", "0 0"},
      {"m", "audio 0 RTP/AVP 96"},
      {"a", "rtpmap:96 L16/44100/2"}};
  std::string sdp = JoinKVStrOrdered(sdp_map, "=", "\r\n") + "\r\n";

  uint16_t seq = status_.seq_number.fetch_add(1);
  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("ANNOUNCE")
          .SetUri(uri)
          .AddHeader("Content-Type", "application/sdp")
          .AddHeader("Content-Length", std::to_string(sdp.size()))
          .AddHeader("CSeq", std::to_string(seq))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .SetBody(sdp)
          .Build();
  RtspRespMessage response;
  int ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
  }
}

void Raop::BindCtrlAndTimePort() {
  int ret = 0;
  ret = ctrl_server_.Bind();
  if (ret != kOk) {
    ABDebugLog("ctrl_server_.Bind, ret=%d", ret);
    return;
  }
  ret = time_server_.Bind();
  if (ret != kOk) {
    ABDebugLog("time_server_.Bind, ret=%d", ret);
    return;
  }
  threads_.emplace_back([this]() {
    helper::NetAddr remote_addr;
    uint8_t buffer[32];
    std::string data;
    while (!should_stop_.load()) {
      memset(buffer, 0, sizeof(buffer));
      int ret = time_server_.Read(remote_addr, data);
      if (ret != kOk) {
        if (should_stop_.load()) return;
        ABDebugLog("time_server_.Read failed, ret=%d", ret);
        return;
      }
      memcpy(buffer, data.data(), data.size());
      auto recv_pkt = RtpTimePacket::Deserialize(buffer, data.size());
      RtpTimePacket send_pkt;
      send_pkt.header.proto = recv_pkt.header.proto;
      send_pkt.header.type = 0x53 | 0x80;
      send_pkt.header.seq = recv_pkt.header.seq;
      send_pkt.dummy = 0;
      send_pkt.recv_time = NtpTime::Now();
      send_pkt.ref_time = recv_pkt.send_time;
      send_pkt.send_time = NtpTime::Now();
      memset(buffer, 0, 32);
      send_pkt.Serialize(buffer);
      data.assign(reinterpret_cast<const char*>(buffer), sizeof(buffer));
      ret = time_server_.Write(remote_addr, data);
      if (ret != kOk) {
        if (should_stop_.load()) return;
        ABDebugLog("time_server_.Write failed, ret=%d", ret);
        return;
      }
    }
  });
  ret = audio_server_.Bind();
  if (ret != kOk) {
    ABDebugLog("audio_server_.Bind failed, ret=%d", ret);
  }
}

void Raop::Setup() {
  int ret = 0;

  ABDebugLog("Raop::Setup ctrl server port =%d",
             ctrl_server_.GetLocalNetAddr().port_);

  std::string uri = fmt::format("rtsp://{}/{}", rtsp_ip_addr_, sid_);
  std::vector<std::tuple<std::string, std::string>> transport_params = {
      {"interleaved", "0-1"},
      {"mode", "record"},
      {"control_port", std::to_string(ctrl_server_.GetLocalNetAddr().port_)},
      {"timing_port", std::to_string(time_server_.GetLocalNetAddr().port_)},
  };
  std::string transport =
      "RTP/AVP/UDP;unicast;" + JoinKVStrOrdered(transport_params, "=", ";");

  uint16_t seq = status_.seq_number.fetch_add(1);
  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("SETUP")
          .SetUri(uri)
          .AddHeader("Transport", transport)
          .AddHeader("CSeq", std::to_string(seq))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .Build();
  RtspRespMessage response;
  ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
    return;
  }

  auto transport_map = ParseKVStr(response.GetHeader("Transport"), "=", ";");
  if (!absl::SimpleAtoi(transport_map["server_port"],
                        &remote_audio_addr_.port_)) {
    ABDebugLog("absl::SimpleAtoi(transport_map[\"server_port\"], ...) failed");
    return;
  }
  if (!absl::SimpleAtoi(transport_map["control_port"],
                        &remote_ctrl_addr_.port_)) {
    ABDebugLog("absl::SimpleAtoi(transport_map[\"control_port\"], ...) failed");
    return;
  }
  if (!absl::SimpleAtoi(transport_map["timing_port"],
                        &remote_time_addr_.port_)) {
    ABDebugLog("absl::SimpleAtoi(transport_map[\"timing_port\"], ...) failed");
    return;
  }

  remote_audio_addr_.ip_ = rtsp_client_.GetRemoteNetAddr().ip_;
  remote_ctrl_addr_.ip_ = rtsp_client_.GetRemoteNetAddr().ip_;
  remote_time_addr_.ip_ = rtsp_client_.GetRemoteNetAddr().ip_;
}

void Raop::Record() {
  uint64_t start_seq = status_.seq_number.fetch_add(1);
  uint64_t start_ts = NtpTime::Now().IntoTimestamp(kSampleRate44100);
  std::string uri = fmt::format("rtsp://{}/{}", rtsp_ip_addr_, sid_);
  std::string range = "npt=0-";
  std::vector<std::tuple<std::string, std::string>> rtp_info_map = {
      {"seq", std::to_string(start_seq)},
      {"rtptime", std::to_string(start_ts)},
  };
  std::string rtp_info = JoinKVStrOrdered(rtp_info_map, "=", ";");
  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("RECORD")
          .SetUri(uri)
          .AddHeader("Range", range)
          .AddHeader("RTP-Info", rtp_info)
          .AddHeader("CSeq", std::to_string(start_seq))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .AddHeader("Session", "1")
          .Build();

  RtspRespMessage response;
  int ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
    return;
  }
  response.GetHeader("Audio-Latency");
  if (!absl::SimpleAtoi(response.GetHeader("Audio-Latency"), &latency_)) {
    ABDebugLog(
        "absl::SimpleAtoi(response.GetHeader(\"Audio-Latency\"), ...) failed");
  }
}

void Raop::SyncStart() {
  threads_.emplace_back([this]() {
    NetAddr ctrl_remote_addr;
    while (!should_stop_.load()) {
      std::string buffer;
      int ret = ctrl_server_.Read(ctrl_remote_addr, buffer);
      if (ret != kOk) {
        if (should_stop_.load()) return;
        ABDebugLog("ctrl_server_.Read failed, ret=%d", ret);
        return;
      }
      auto recv_pkt = RtpLostPacket::Deserialize(
          reinterpret_cast<uint8_t*>(buffer.data()), buffer.size());
    }
  });
  threads_.emplace_back([this]() {
    while (!should_stop_.load()) {
      auto rsp = RtpSyncPacket::Build(status_.head_ts, kSampleRate44100,
                                      latency_, false);
      uint8_t buffer[sizeof(RtpSyncPacket)];
      rsp.Serialize(buffer);
      std::string data(reinterpret_cast<const char*>(buffer),
                       sizeof(RtpSyncPacket));
      int ret = ctrl_server_.Write(remote_ctrl_addr_, data);
      if (ret != kOk) {
        if (should_stop_.load()) return;
        ABDebugLog("ctrl_server_.Write failed, ret=%d", ret);
        return;
      }
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
  });
}

void Raop::KeepAlive() {
  threads_.emplace_back([this]() {
    while (!should_stop_.load()) {
      std::this_thread::sleep_for(std::chrono::seconds(5));
      if (should_stop_.load()) return;
      auto request =
          AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
              .SetMethod("OPTIONS")
              .SetUri("*")
              .AddHeader("CSeq",
                         std::to_string(status_.seq_number.fetch_add(1)))
              .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
              .AddHeader("Client-Instance", sci_)
              .AddHeader("Session", "1")
              .Build();
      RtspRespMessage response;
      int ret = rtsp_client_.DoRequest(request, response);
      if (ret != kOk) {
        if (should_stop_.load()) return;
        ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
        return;
      }
    }
  });
}

void Raop::FirstSendSync() {
  uint64_t now_ts = NtpTime::Now().IntoTimestamp(kSampleRate44100);
  status_.head_ts = now_ts;
  status_.first_ts = status_.head_ts;
  auto pkt =
      RtpSyncPacket::Build(status_.head_ts, kSampleRate44100, latency_, true);
  uint8_t buffer[sizeof(RtpSyncPacket)];
  pkt.Serialize(buffer);
  std::string data(reinterpret_cast<const char*>(buffer),
                   sizeof(RtpSyncPacket));
  int ret = ctrl_server_.Write(remote_ctrl_addr_, data);
  ABDebugLog("ctrl_server_.Write,len=%lu", data.size());
  if (ret != kOk) {
    ABDebugLog("ctrl_server_.Write failed, ret=%d", ret);
  }
}
}  // namespace raop

}  // namespace AirBeamCore
