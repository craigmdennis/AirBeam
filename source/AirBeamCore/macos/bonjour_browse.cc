// Copyright (c) 2025 ChenKS12138

#include "bonjour_browse.h"

#include <cctype>
#include <memory>

#include "helper/logger.h"

namespace AirBeamCore {
namespace macos {
bool BonjourBrowse::ServiceInfo::operator==(const ServiceInfo& other) const {
  // std::map::operator== compares size and then element-by-element using each
  // key/value's operator==. Two empty maps compare equal.
  return name == other.name && fullname == other.fullname && ip == other.ip &&
         port == other.port && txt == other.txt;
}

BonjourBrowse::BonjourBrowse() : browseRef_(nullptr), running_(false) {}

BonjourBrowse::~BonjourBrowse() { stop(); }

bool BonjourBrowse::startBrowse(const std::string& serviceType,
                                ServiceFoundCallback callback) {
  if (running_) return false;
  callback_ = callback;

  ABDebugLog("DNSServiceBrowse");
  DNSServiceErrorType err =
      DNSServiceBrowse(&browseRef_, 0, 0, serviceType.c_str(), nullptr,
                       &BonjourBrowse::BrowseCallback, this);

  if (err != kDNSServiceErr_NoError) {
    ABDebugLog("DNSServiceBrowse failed: %d", err);
    return false;
  }

  running_ = true;
  browseThread_ = std::thread(&BonjourBrowse::browseLoop, this);
  return true;
}

void BonjourBrowse::stop() {
  if (!running_) return;

  running_ = false;

  if (browseRef_) {
    DNSServiceRefDeallocate(browseRef_);
    browseRef_ = nullptr;
  }

  if (browseThread_.joinable()) {
    browseThread_.join();
  }
}

void BonjourBrowse::browseLoop() {
  ABDebugLog("start browse loop");
  int fd = DNSServiceRefSockFD(browseRef_);
  if (fd == -1) {
    ABDebugLog("DNSServiceRefSockFD failed");
    return;
  }

  while (running_) {
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(fd, &readfds);

    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;

    int result = select(fd + 1, &readfds, nullptr, nullptr, &tv);
    if (result > 0 && FD_ISSET(fd, &readfds)) {
      DNSServiceProcessResult(browseRef_);
    }
  }
}

bool BonjourBrowse::ProcessUntilCallback(DNSServiceRef ref,
                                         const std::atomic<bool>& running) {
  int fd = DNSServiceRefSockFD(ref);
  if (fd == -1) return false;

  constexpr int kTotalTimeoutMs = 3000;
  constexpr int kPollMs = 100;
  int elapsed = 0;
  while (elapsed < kTotalTimeoutMs && running.load()) {
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(fd, &readfds);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = kPollMs * 1000;
    int result = select(fd + 1, &readfds, nullptr, nullptr, &tv);
    if (result > 0 && FD_ISSET(fd, &readfds)) {
      DNSServiceProcessResult(ref);
      return true;
    }
    elapsed += kPollMs;
  }
  return false;
}

std::map<std::string, std::string> BonjourBrowse::ParseTxt(
    uint16_t txtLen, const unsigned char* txtRecord) {
  // Parse via Apple's dns_sd helpers (RFC 6763 §6) rather than walking the
  // length-prefixed wire format by hand. Keys are ASCII and case-sensitive
  // by convention; values are arbitrary bytes stored verbatim. An empty or
  // missing record yields an empty map.
  std::map<std::string, std::string> out;
  if (!txtRecord || txtLen == 0) return out;
  uint16_t count = TXTRecordGetCount(txtLen, txtRecord);
  for (uint16_t i = 0; i < count; ++i) {
    char keyBuf[256] = {0};
    uint8_t valueLen = 0;
    const void* valuePtr = nullptr;
    if (TXTRecordGetItemAtIndex(txtLen, txtRecord, i, sizeof(keyBuf), keyBuf,
                                &valueLen, &valuePtr) ==
        kDNSServiceErr_NoError) {
      std::string value;
      if (valuePtr && valueLen > 0) {
        value.assign(static_cast<const char*>(valuePtr), valueLen);
      }
      out[keyBuf] = std::move(value);
    }
  }
  return out;
}

void DNSSD_API BonjourBrowse::BrowseCallback(
    DNSServiceRef sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
    DNSServiceErrorType errorCode, const char* serviceName, const char* regtype,
    const char* replyDomain, void* context) {
  ABDebugLog("browse callback %d", errorCode);
  if (errorCode != kDNSServiceErr_NoError) return;

  BonjourBrowse* self = static_cast<BonjourBrowse*>(context);

  if (flags & kDNSServiceFlagsAdd) {
    DNSServiceRef resolveRef;
    DNSServiceErrorType err =
        DNSServiceResolve(&resolveRef, 0, interfaceIndex, serviceName, regtype,
                          replyDomain, &BonjourBrowse::ResolveCallback, self);

    if (err == kDNSServiceErr_NoError) {
      ProcessUntilCallback(resolveRef, self->running_);
      DNSServiceRefDeallocate(resolveRef);
    }
  } else {
    if (self && self->callback_) {
      ServiceInfo service_info;
      service_info.name = serviceName;
      // BrowseCallback gives the instance name only; the offline path needs
      // the full DNS-SD name so callers can match the entry they were given
      // at online time. Online events come from DNSServiceResolve, whose
      // `fullname` is already DNS-SD-escaped — must escape here too or
      // HomePods with '.' or '\' in their name will never match on offline.
      service_info.fullname =
          escapeDnsSdInstance(serviceName) + "." + regtype + replyDomain;
      service_info.ip = "";
      service_info.port = 0;
      self->callback_(EventType::kServiceOffline, service_info);
    }
  }
}

void DNSSD_API BonjourBrowse::ResolveCallback(
    DNSServiceRef sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
    DNSServiceErrorType errorCode, const char* fullname, const char* hosttarget,
    uint16_t port, uint16_t txtLen, const unsigned char* txtRecord,
    void* context) {
  if (errorCode != kDNSServiceErr_NoError) return;

  BonjourBrowse* self = static_cast<BonjourBrowse*>(context);
  if (!self) return;

  port = ntohs(port);

  auto ctx = std::make_unique<ContextForAddr>();
  ctx->browser = self;
  ctx->fullName = fullname;
  ctx->port = port;
  ctx->txt = ParseTxt(txtLen, txtRecord);

  DNSServiceRef addrRef;
  DNSServiceErrorType err = DNSServiceGetAddrInfo(
      &addrRef, 0, interfaceIndex, kDNSServiceProtocol_IPv4, hosttarget,
      &BonjourBrowse::GetAddrInfoCallback, ctx.get());

  if (err == kDNSServiceErr_NoError) {
    // ctx stays owned here until after DNSServiceRefDeallocate. DNS-SD calls
    // GetAddrInfoCallback once per address (a Mac advertising itself returns
    // both 127.0.0.1 and its LAN IP in one result), so the callback must not
    // free it; doing so made the second call read freed memory and crash.
    ProcessUntilCallback(addrRef, self->running_);
    DNSServiceRefDeallocate(addrRef);
  }
}

void DNSSD_API BonjourBrowse::GetAddrInfoCallback(
    DNSServiceRef sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
    DNSServiceErrorType errorCode, const char* hostname,
    const struct sockaddr* address, uint32_t ttl, void* context) {
  if (!context) return;
  // Borrowed: ResolveCallback owns ctx and may see this callback run more
  // than once for one request.
  auto* ctx = static_cast<ContextForAddr*>(context);
  if (errorCode != kDNSServiceErr_NoError) return;

  BonjourBrowse* self = ctx->browser;

  char ipStr[INET6_ADDRSTRLEN] = {0};
  if (address->sa_family == AF_INET) {
    inet_ntop(AF_INET, &((struct sockaddr_in*)address)->sin_addr, ipStr,
              sizeof(ipStr));
  } else if (address->sa_family == AF_INET6) {
    inet_ntop(AF_INET6, &((struct sockaddr_in6*)address)->sin6_addr, ipStr,
              sizeof(ipStr));
  }

  if (self && self->callback_) {
    ServiceInfo service_info;
    service_info.name = DisplayName(ctx->fullName);
    service_info.fullname = ctx->fullName;
    service_info.ip = ipStr;
    service_info.port = ctx->port;
    service_info.txt = ctx->txt;  // copy: later calls need it too
    self->callback_(EventType::kServiceOnline, service_info);
  }
}

std::string BonjourBrowse::DisplayName(const std::string& fullname) {
  std::string instance = fullname.substr(0, fullname.find("._"));
  std::string out;
  for (size_t i = 0; i < instance.size(); ++i) {
    char c = instance[i];
    auto digit = [&](size_t k) {
      return std::isdigit(static_cast<unsigned char>(instance[k])) != 0;
    };
    if (c == '\\' && i + 3 < instance.size() && digit(i + 1) && digit(i + 2) &&
        digit(i + 3)) {
      out.push_back(static_cast<char>(std::stoi(instance.substr(i + 1, 3))));
      i += 3;
    } else if (c == '\\' && i + 1 < instance.size()) {
      out.push_back(instance[++i]);
    } else {
      out.push_back(c);
    }
  }
  // RAOP prefixes the instance name with "<hardware address>@".
  size_t at = out.find('@');
  return at == std::string::npos ? out : out.substr(at + 1);
}

std::string BonjourBrowse::escapeDnsSdInstance(const char* name) {
  std::string out;
  for (const char* p = name; *p; ++p) {
    if (*p == '.' || *p == '\\') out.push_back('\\');
    out.push_back(*p);
  }
  return out;
}
}  // namespace macos
}  // namespace AirBeamCore
