// Copyright (c) 2025 ChenKS12138

#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "helper/errcode.h"
#include "helper/network.h"
#include "helper/random.h"
#include "raop/rtp.h"
#include "raop/rtsp_client.h"

namespace AirBeamCore {
namespace raop {
struct RaopStatus {
 public:
  std::atomic<uint16_t> seq_number =
      std::atomic<uint16_t>(helper::RandomGenerator::GetInstance().GenU64());
  uint64_t head_ts = 0;
  uint64_t first_ts = 0;
};

class Raop {
 public:
  Raop(const std::string rtsp_ip_addr, uint32_t rtsp_port)
      : rtsp_ip_addr_(rtsp_ip_addr), rtsp_port_(rtsp_port) {}
  ~Raop();

  Raop(const Raop&) = delete;
  Raop& operator=(const Raop&) = delete;

  helper::ErrCode Start();
  void Stop();
  bool IsStarted() const { return is_started_.load(); }

  void AcceptFrame();
  helper::ErrCode SendChunk(const RtpAudioPacketChunk& chunk);
  helper::ErrCode SetVolume(uint8_t volume);

 private:
  helper::ErrCode GenerateID();
  helper::ErrCode Announce();
  helper::ErrCode BindCtrlAndTimePort();
  helper::ErrCode Setup();
  helper::ErrCode Record();
  helper::ErrCode SyncStart();
  helper::ErrCode KeepAlive();
  helper::ErrCode FirstSendSync();

  void TimeServerLoop();
  void CtrlServerLoop();
  void SyncSenderLoop();
  void KeepAliveLoop();

  // Returns true if the timeout elapsed normally, false if Stop() was
  // requested (caller's loop should exit).
  bool SleepOrStop(std::chrono::milliseconds duration);

  raop::RTSPClient rtsp_client_;

  helper::UDPServer ctrl_server_;
  helper::UDPServer time_server_;
  helper::UDPServer audio_server_;

  helper::NetAddr remote_audio_addr_;
  helper::NetAddr remote_time_addr_;
  helper::NetAddr remote_ctrl_addr_;

  std::string sid_;
  std::string sci_;

  uint64_t latency_ = 0;
  bool first_pkt_ = true;
  uint32_t ssrc_ = 0;

  RaopStatus status_;

  std::atomic<bool> is_started_{false};
  std::atomic<bool> stop_requested_{false};

  std::vector<std::thread> workers_;
  std::mutex stop_mtx_;
  std::condition_variable stop_cv_;

  const std::string rtsp_ip_addr_;
  const uint32_t rtsp_port_;
};
}  // namespace raop
}  // namespace AirBeamCore
