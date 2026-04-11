// Copyright (c) 2025 ChenKS12138

#pragma once

#include <cstdint>
#include <mutex>
#include <string>

#include "raop/raop_observer.h"
#include "snapshot_data.h"

namespace AirBeamDoctor {

class ReplayObserver : public AirBeamCore::raop::RaopObserver {
 public:
  static ReplayObserver& GetInstance();

  bool LoadFromFile(const std::string& path);

  bool GetDeterministicEnvironment(std::string& sid, std::string& sci,
                                   uint64_t& ssrc, uint16_t& seq) override;

  bool OnBeforeRtspExchange(
      const AirBeamCore::raop::RtspReqMessage& request,
      AirBeamCore::raop::RtspRespMessage& response) override;

  void OnRtpPacket(uint8_t proto, uint8_t type, uint16_t seq,
                   uint32_t timestamp, uint32_t ssrc, const uint8_t* payload,
                   size_t len) override;

  bool ShouldSkipNetwork() override { return true; }
  bool ShouldSkipAcceptFrame() override { return true; }

  size_t GetRtspExchangeCount() const;
  size_t GetRtpPacketCount() const;
  size_t GetCurrentRtspIndex() const;
  size_t GetCurrentRtpIndex() const;

 private:
  ReplayObserver() = default;

  VerificationResult VerifyRtspExchange(
      const AirBeamCore::raop::RtspReqMessage& request,
      AirBeamCore::raop::RtspRespMessage& response);
  VerificationResult VerifyRtpPacket(uint8_t proto, uint8_t type,
                                     uint16_t rtp_seq, uint32_t timestamp,
                                     uint32_t ssrc, const uint8_t* payload,
                                     size_t payload_len);

  SnapshotData snapshot_;
  mutable std::mutex mtx_;
  size_t current_rtsp_idx_ = 0;
  size_t current_rtp_idx_ = 0;
};

}  // namespace AirBeamDoctor
