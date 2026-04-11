// Copyright (c) 2025 ChenKS12138

#pragma once

#include <cstdint>
#include <mutex>
#include <string>

#include "raop/raop_observer.h"
#include "snapshot_data.h"

namespace AirBeamDoctor {

class RecordingObserver : public AirBeamCore::raop::RaopObserver {
 public:
  static RecordingObserver& GetInstance();

  void SetOutputPath(const std::string& path);
  void SetAudioPcmPath(const std::string& path);

  void OnAfterRtspExchange(
      const AirBeamCore::raop::RtspReqMessage& request,
      const AirBeamCore::raop::RtspRespMessage& response) override;

  void OnRtpPacket(uint8_t proto, uint8_t type, uint16_t seq,
                   uint32_t timestamp, uint32_t ssrc, const uint8_t* payload,
                   size_t len) override;

  void OnEnvironmentGenerated(const std::string& sid, const std::string& sci,
                              uint64_t ssrc, uint16_t seq) override;

  bool SaveToFile();

 private:
  RecordingObserver() = default;

  std::string output_path_;
  std::string audio_pcm_path_;
  SnapshotData snapshot_;
  std::mutex mtx_;
  uint32_t rtsp_seq_ = 0;
  uint32_t rtp_seq_ = 0;
};

}  // namespace AirBeamDoctor
