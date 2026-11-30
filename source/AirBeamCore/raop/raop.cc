// Copyright (c) 2025 ChenKS12138

#include "raop.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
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

Raop::~Raop() { Stop(); }

ErrCode Raop::Start() {
  // Reset the stop latch so a fresh Start() after a prior Stop() works.
  // Without this, Stop's atomic exchange would permanently short-circuit
  // and future workers would never be joined.
  stop_requested_.store(false);

  ErrCode ret = rtsp_client_.Connect(rtsp_ip_addr_, rtsp_port_);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.Connect failed, ret=%d", ret);
    return ret;
  }

  // BindCtrlAndTimePort spawns TimeServerLoop and binds three UDP sockets.
  // Any failure past that point must Stop() before returning, otherwise
  // the time-server thread keeps blocking on a fd that the next Start()
  // will Close()-and-rebind, racing the live reader.
  auto fail = [this](ErrCode code, const char* step) {
    ABDebugLog("Raop::Start failed at %s, ret=%d", step, code);
    Stop();
    return code;
  };

  if ((ret = GenerateID()) != kOk) return fail(ret, "GenerateID");
  if ((ret = Announce()) != kOk) return fail(ret, "Announce");
  if ((ret = BindCtrlAndTimePort()) != kOk)
    return fail(ret, "BindCtrlAndTimePort");
  if ((ret = Setup()) != kOk) return fail(ret, "Setup");
  if ((ret = Record()) != kOk) return fail(ret, "Record");
  if ((ret = SyncStart()) != kOk) return fail(ret, "SyncStart");
  if ((ret = KeepAlive()) != kOk) return fail(ret, "KeepAlive");
  if ((ret = FirstSendSync()) != kOk) return fail(ret, "FirstSendSync");

  ssrc_ =
      static_cast<uint32_t>(helper::RandomGenerator::GetInstance().GenU64());
  is_started_.store(true);
  return kOk;
}

void Raop::Stop() {
  if (stop_requested_.exchange(true)) return;
  is_started_.store(false);

  // Shutdown(SHUT_RDWR) wakes any thread blocked in recvfrom/send without
  // freeing the fd. We then Close() to release it. Doing Close() alone leaves
  // a race: between close() and the reader noticing, the kernel can reuse the
  // fd number for an unrelated open() in the same process, and the worker
  // would then read from the wrong fd.
  ctrl_server_.Shutdown();
  time_server_.Shutdown();
  audio_server_.Shutdown();
  rtsp_client_.Shutdown();

  ctrl_server_.Close();
  time_server_.Close();
  audio_server_.Close();
  rtsp_client_.Close();

  stop_cv_.notify_all();

  for (auto& t : workers_) {
    if (t.joinable()) t.join();
  }
  workers_.clear();
}

bool Raop::SleepOrStop(std::chrono::milliseconds duration) {
  std::unique_lock<std::mutex> lock(stop_mtx_);
  return !stop_cv_.wait_for(lock, duration,
                            [this]() { return stop_requested_.load(); });
}

void Raop::AcceptFrame(uint64_t frames) {
  if (!is_started_.load()) return;
  auto now = NtpTime::Now();
  uint64_t now_ts = now.IntoTimestamp(kSampleRate44100);
  if (now_ts < (status_.head_ts + frames)) {
    uint64_t sleep_frames = (status_.head_ts + frames) - now_ts;
    auto sleep_duration =
        std::chrono::seconds(sleep_frames / kSampleRate44100) +
        std::chrono::nanoseconds(static_cast<uint32_t>(
            (sleep_frames % kSampleRate44100) *
            static_cast<uint64_t>(UINT32_MAX) / (kSampleRate44100 - 1)));
    std::this_thread::sleep_for(sleep_duration);
  }
}

ErrCode Raop::SendChunk(const RtpAudioPacketChunk& chunk) {
  if (!is_started_.load()) return kOk;
  status_.seq_number += 1;
  RtpAudioPacket packet;
  packet.header.proto = 0x80;
  packet.header.type = first_pkt_ ? 0xE0 : 0x60;
  packet.header.seq = status_.seq_number;
  packet.timestamp = status_.head_ts;
  packet.ssrc = ssrc_;
  packet.data = chunk;
  first_pkt_ = false;
  std::vector<uint8_t> buffer;
  packet.Serialize(buffer);
  std::string data(reinterpret_cast<const char*>(buffer.data()),
                   buffer.size());
  ErrCode ret = audio_server_.Write(remote_audio_addr_, data);
  if (ret != kOk) {
    ABDebugLog("audio_server_.Write failed, ret=%d", ret);
    return ret;
  }
  // Advance by the frames actually sent (4 bytes per stereo 16-bit frame),
  // so a short chunk does not leave a gap in the RTP timeline.
  status_.head_ts += chunk.len_ / 4;
  return kOk;
}

ErrCode Raop::SetVolume(uint8_t volume_percent) {
  status_.seq_number += 1;
  Volume volume = Volume::FromPercent(volume_percent);
  std::string body = fmt::format("volume: {}\r\n", volume.GetValue());
  std::string uri = fmt::format("rtsp://{}/{}", rtsp_ip_addr_, sid_);

  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("SET_PARAMETER")
          .SetUri(uri)
          .AddHeader("Content-Type", "text/parameters")
          .AddHeader("Content-Length", std::to_string(body.size()))
          .AddHeader("CSeq", std::to_string(status_.seq_number++))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .AddHeader("Session", "1")
          .SetBody(body)
          .Build();
  RtspRespMessage response;
  ErrCode ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
    return ret;
  }
  return kOk;
}

ErrCode Raop::GenerateID() {
  constexpr int kSidLen = 10;
  sid_ = helper::RandomGenerator::GetInstance().GenNumStr(kSidLen);
  constexpr int kSciLen = 16;
  sci_ = helper::RandomGenerator::GetInstance().GenHexStr(kSciLen);
  return kOk;
}

ErrCode Raop::Announce() {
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

  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("ANNOUNCE")
          .SetUri(uri)
          .AddHeader("Content-Type", "application/sdp")
          .AddHeader("Content-Length", std::to_string(sdp.size()))
          .AddHeader("CSeq", std::to_string(status_.seq_number++))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .SetBody(sdp)
          .Build();
  RtspRespMessage response;
  ErrCode ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
    return ret;
  }
  return kOk;
}

ErrCode Raop::BindCtrlAndTimePort() {
  ErrCode ret = ctrl_server_.Bind();
  if (ret != kOk) {
    ABDebugLog("ctrl_server_.Bind, ret=%d", ret);
    return ret;
  }
  ret = time_server_.Bind();
  if (ret != kOk) {
    ABDebugLog("time_server_.Bind, ret=%d", ret);
    return ret;
  }
  ret = audio_server_.Bind();
  if (ret != kOk) {
    ABDebugLog("audio_server_.Bind failed, ret=%d", ret);
    return ret;
  }
  workers_.emplace_back([this]() { TimeServerLoop(); });
  return kOk;
}

void Raop::TimeServerLoop() {
  helper::NetAddr remote_addr;
  std::string data;
  uint8_t buffer[32];
  while (!stop_requested_.load()) {
    memset(buffer, 0, sizeof(buffer));
    ErrCode ret = time_server_.Read(remote_addr, data);
    if (ret != kOk) {
      if (stop_requested_.load()) return;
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
      if (stop_requested_.load()) return;
      ABDebugLog("time_server_.Write failed, ret=%d", ret);
      return;
    }
  }
}

ErrCode Raop::Setup() {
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

  auto request =
      AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
          .SetMethod("SETUP")
          .SetUri(uri)
          .AddHeader("Transport", transport)
          .AddHeader("CSeq", std::to_string(status_.seq_number++))
          .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
          .AddHeader("Client-Instance", sci_)
          .Build();
  RtspRespMessage response;
  ErrCode ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
    return ret;
  }

  auto transport_map = ParseKVStr(response.GetHeader("Transport"), "=", ";");
  if (!absl::SimpleAtoi(transport_map["server_port"],
                        &remote_audio_addr_.port_)) {
    ABDebugLog("absl::SimpleAtoi(transport_map[\"server_port\"], ...) failed");
    return kErrUnknown;
  }
  if (!absl::SimpleAtoi(transport_map["control_port"],
                        &remote_ctrl_addr_.port_)) {
    ABDebugLog("absl::SimpleAtoi(transport_map[\"control_port\"], ...) failed");
    return kErrUnknown;
  }
  if (!absl::SimpleAtoi(transport_map["timing_port"],
                        &remote_time_addr_.port_)) {
    ABDebugLog("absl::SimpleAtoi(transport_map[\"timing_port\"], ...) failed");
    return kErrUnknown;
  }

  remote_audio_addr_.ip_ = rtsp_client_.GetRemoteNetAddr().ip_;
  remote_ctrl_addr_.ip_ = rtsp_client_.GetRemoteNetAddr().ip_;
  remote_time_addr_.ip_ = rtsp_client_.GetRemoteNetAddr().ip_;
  return kOk;
}

ErrCode Raop::Record() {
  uint64_t start_seq = status_.seq_number++;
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
  ErrCode ret = rtsp_client_.DoRequest(request, response);
  if (ret != kOk) {
    ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
    return ret;
  }
  if (!absl::SimpleAtoi(response.GetHeader("Audio-Latency"),
                        &reported_latency_)) {
    ABDebugLog(
        "absl::SimpleAtoi(response.GetHeader(\"Audio-Latency\"), ...) failed");
    return kErrUnknown;
  }
  latency_ = has_latency_override_ ? latency_override_
                                   : static_cast<int64_t>(reported_latency_);
  return kOk;
}

ErrCode Raop::SyncStart() {
  workers_.emplace_back([this]() { CtrlServerLoop(); });
  workers_.emplace_back([this]() { SyncSenderLoop(); });
  return kOk;
}

void Raop::CtrlServerLoop() {
  NetAddr ctrl_remote_addr;
  while (!stop_requested_.load()) {
    std::string buffer;
    ErrCode ret = ctrl_server_.Read(ctrl_remote_addr, buffer);
    if (ret != kOk) {
      if (stop_requested_.load()) return;
      ABDebugLog("ctrl_server_.Read failed, ret=%d", ret);
      return;
    }
    // RtpLostPacket parses NACK retransmit requests; we currently do not
    // honor them (no retransmit buffer), so the deserialize is informational.
    (void)RtpLostPacket::Deserialize(
        reinterpret_cast<uint8_t*>(buffer.data()), buffer.size());
  }
}

void Raop::SyncSenderLoop() {
  while (!stop_requested_.load()) {
    auto rsp = RtpSyncPacket::Build(status_.head_ts, kSampleRate44100,
                                    latency_, false);
    uint8_t buffer[sizeof(RtpSyncPacket)];
    rsp.Serialize(buffer);
    std::string data(reinterpret_cast<const char*>(buffer), sizeof(buffer));
    ErrCode ret = ctrl_server_.Write(remote_ctrl_addr_, data);
    if (ret != kOk) {
      if (stop_requested_.load()) return;
      ABDebugLog("ctrl_server_.Write failed, ret=%d", ret);
      return;
    }
    if (!SleepOrStop(std::chrono::seconds(1))) return;
  }
}

ErrCode Raop::KeepAlive() {
  workers_.emplace_back([this]() { KeepAliveLoop(); });
  return kOk;
}

void Raop::KeepAliveLoop() {
  while (!stop_requested_.load()) {
    if (!SleepOrStop(std::chrono::seconds(5))) return;
    auto request =
        AirBeamCore::raop::RtspMsgBuilder<AirBeamCore::raop::RtspReqMessage>()
            .SetMethod("OPTIONS")
            .SetUri("*")
            .AddHeader("CSeq", std::to_string(status_.seq_number++))
            .AddHeader("User-Agent", "iTunes/7.6.2 (Windows; N;)")
            .AddHeader("Client-Instance", sci_)
            .AddHeader("Session", "1")
            .Build();
    RtspRespMessage response;
    ErrCode ret = rtsp_client_.DoRequest(request, response);
    if (ret != kOk) {
      if (stop_requested_.load()) return;
      ABDebugLog("rtsp_client_.DoRequest failed, ret=%d", ret);
      return;
    }
  }
}

ErrCode Raop::FirstSendSync() {
  uint64_t now_ts = NtpTime::Now().IntoTimestamp(kSampleRate44100);
  status_.head_ts = now_ts;
  status_.first_ts = status_.head_ts;
  auto pkt =
      RtpSyncPacket::Build(status_.head_ts, kSampleRate44100, latency_, true);
  uint8_t buffer[sizeof(RtpSyncPacket)];
  pkt.Serialize(buffer);
  std::string data(reinterpret_cast<const char*>(buffer), sizeof(buffer));
  ErrCode ret = ctrl_server_.Write(remote_ctrl_addr_, data);
  ABDebugLog("ctrl_server_.Write,len=%lu", data.size());
  if (ret != kOk) {
    ABDebugLog("ctrl_server_.Write failed, ret=%d", ret);
    return ret;
  }
  return kOk;
}

}  // namespace raop
}  // namespace AirBeamCore
