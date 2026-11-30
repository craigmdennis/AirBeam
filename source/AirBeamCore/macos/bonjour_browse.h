// Copyright (c) 2025 ChenKS12138

#pragma once

#include <arpa/inet.h>
#include <dns_sd.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <thread>

namespace AirBeamCore {
namespace macos {
class BonjourBrowse {
 public:
  enum class EventType {
    kServiceOnline = 1,
    kServiceOffline = 2,
  };
  struct ServiceInfo {
    std::string name;
    std::string fullname;
    std::string ip;
    uint16_t port;
    // TXT record key/value pairs from DNS-SD. Values are stored as-is (raw
    // bytes interpreted as a std::string). For HomePods, expected keys
    // include "am" (model, e.g. "AudioAccessory5,1"). Some receivers omit
    // the TXT record entirely, in which case this map is empty.
    std::map<std::string, std::string> txt;
    bool operator==(const ServiceInfo& other) const;
  };

 protected:
  struct ContextForAddr {
    BonjourBrowse* browser;
    std::string serviceName;
    std::string fullName;
    uint16_t port;
    std::map<std::string, std::string> txt;
  };

 public:
  using ServiceFoundCallback =
      std::function<void(EventType, const ServiceInfo&)>;

  BonjourBrowse();
  ~BonjourBrowse();

  // Name to show for a DNS-SD service fullname such as
  // "AABBCCDDEEFF@Living\032Room._raop._tcp.local.": the instance
  // label, without the RAOP hardware-address prefix, with DNS-SD escapes
  // ("\032", "\.") decoded. Gives "Living Room".
  static std::string DisplayName(const std::string& fullname);

  bool startBrowse(const std::string& serviceType,
                   ServiceFoundCallback callback);
  void stop();

 private:
  DNSServiceRef browseRef_;
  std::thread browseThread_;
  std::atomic<bool> running_;
  ServiceFoundCallback callback_;

  void browseLoop();

  // Poll a DNSServiceRef until a callback fires, max ~3s total. Returns
  // true if a callback ran; false on timeout or error. Centralizes the
  // previous one-shot select() pattern that silently dropped slow resolves.
  static bool ProcessUntilCallback(DNSServiceRef ref,
                                   const std::atomic<bool>& running);

  static std::map<std::string, std::string> ParseTxt(
      uint16_t txtLen, const unsigned char* txtRecord);

  static void DNSSD_API BrowseCallback(
      DNSServiceRef sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
      DNSServiceErrorType errorCode, const char* serviceName,
      const char* regtype, const char* replyDomain, void* context);
  static void DNSSD_API ResolveCallback(
      DNSServiceRef sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
      DNSServiceErrorType errorCode, const char* fullname,
      const char* hosttarget, uint16_t port, uint16_t txtLen,
      const unsigned char* txtRecord, void* context);
  static void DNSSD_API GetAddrInfoCallback(
      DNSServiceRef sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
      DNSServiceErrorType errorCode, const char* hostname,
      const struct sockaddr* address, uint32_t ttl, void* context);
  // RFC 6763 §4.3: instance names embedded in a fullname must escape '.'
  // and '\\' with a backslash so DNS-SD label boundaries stay unambiguous.
  static std::string escapeDnsSdInstance(const char* name);
};
}  // namespace macos
}  // namespace AirBeamCore
