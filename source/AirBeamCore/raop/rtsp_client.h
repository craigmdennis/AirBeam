// Copyright (c) 2025 ChenKS12138

#pragma once

#include <mutex>

#include "helper/network.h"
#include "raop/raop_observer.h"
#include "rtsp.h"

namespace AirBeamCore {
namespace raop {
class RTSPClient : public helper::TCPClient {
 public:
  void SetObserver(RaopObserver* observer) { observer_ = observer; }
  int DoRequest(const RtspReqMessage& request, RtspRespMessage& response);

 private:
  std::mutex mtx_;
  RaopObserver* observer_ = nullptr;
};
}  // namespace raop
}  // namespace AirBeamCore