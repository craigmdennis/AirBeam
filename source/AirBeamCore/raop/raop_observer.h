// Copyright (c) 2025 ChenKS12138

#pragma once

#include <cstdint>
#include <string>

#include "raop/rtsp.h"

namespace AirBeamCore {
namespace raop {

// Observer interface for Raop.
//
// Thread Safety:
// - Callbacks may be invoked from multiple threads concurrently.
// - Implementations must be thread-safe.
//
// Lifetime:
// - Observer must outlive the Raop instance.
// - Unregister by calling SetObserver(nullptr) before destroying observer.
class RaopObserver {
 public:
  virtual ~RaopObserver() = default;

  virtual bool OnBeforeRtspExchange(const RtspReqMessage& request,
                                    RtspRespMessage& response) {
    return true;
  }

  virtual void OnAfterRtspExchange(const RtspReqMessage& request,
                                   const RtspRespMessage& response) {}

  virtual void OnRtpPacket(uint8_t proto, uint8_t type, uint16_t seq,
                           uint32_t timestamp, uint32_t ssrc,
                           const uint8_t* payload, size_t len) {}

  virtual void OnEnvironmentGenerated(const std::string& sid,
                                      const std::string& sci, uint64_t ssrc,
                                      uint16_t seq) {}

  virtual bool GetDeterministicEnvironment(std::string& sid, std::string& sci,
                                           uint64_t& ssrc, uint16_t& seq) {
    return false;
  }

  virtual bool ShouldSkipNetwork() { return false; }

  virtual bool ShouldSkipAcceptFrame() { return false; }
};

}  // namespace raop
}  // namespace AirBeamCore
