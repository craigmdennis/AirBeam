// Copyright (c) 2025 ChenKS12138

#pragma once

#include <netinet/in.h>

#include <string>

#include "errcode.h"

namespace AirBeamCore {
namespace helper {
struct NetAddr {
  std::string ip_;
  uint32_t port_;
  std::string ToString() const;
};

class TCPClient {
 public:
  TCPClient();
  virtual ~TCPClient();

  ErrCode Connect(const std::string& ip, int port);
  ErrCode Write(const std::string& data);
  ErrCode Read(std::string& data);
  const NetAddr& GetLocalNetAddr() { return local_addr_; };
  const NetAddr& GetRemoteNetAddr() { return remote_addr_; }
  // Wake any thread blocked in recv/send via shutdown(SHUT_RDWR) without
  // releasing the fd. Use this before Close() when worker threads might be
  // blocked on this socket — close() alone leaves a window in which the fd
  // number can be reused for an unrelated open in the same process before
  // the reader notices, and the reader then reads from the wrong fd.
  void Shutdown();
  void Close();

 private:
  int sockfd_ = -1;
  NetAddr remote_addr_;
  NetAddr local_addr_;
};

class UDPServer {
 public:
  UDPServer();
  virtual ~UDPServer();

  ErrCode Bind();
  ErrCode Write(const NetAddr& remote_addr, const std::string& data);
  ErrCode Read(NetAddr& remote_addr, std::string& data);
  const NetAddr& GetLocalNetAddr() { return local_addr_; };
  // See TCPClient::Shutdown. Wakes a thread blocked in recvfrom() without
  // freeing the fd, so a subsequent Close() is race-free.
  void Shutdown();
  void Close();

 private:
  int sockfd_ = -1;
  NetAddr local_addr_;
};

}  // namespace helper
}  // namespace AirBeamCore