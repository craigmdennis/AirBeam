// Copyright (c) 2025 ChenKS12138

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace AirBeamDoctor {

struct RtspExchangeRecord {
  uint32_t seq;
  std::string request_method;
  std::string request_uri;
  std::vector<std::pair<std::string, std::string>> request_headers;
  std::string request_body;

  uint32_t response_status_code;
  std::string response_status_text;
  std::vector<std::pair<std::string, std::string>> response_headers;
  std::string response_body;
};

struct RtpPacketRecord {
  uint32_t seq;
  uint8_t proto;
  uint8_t type;
  uint16_t rtp_seq;
  uint32_t timestamp;
  uint32_t ssrc;
  std::string payload_base64;
};

struct SnapshotMetadata {
  std::string version;
  std::string record_time;
  std::string audio_pcm_path;
};

struct SnapshotData {
  SnapshotMetadata metadata;

  std::string env_sid;
  std::string env_sci;
  uint64_t env_ssrc;
  uint16_t env_seq_number;
  std::vector<uint64_t> env_ntp_timestamps;

  std::vector<RtspExchangeRecord> rtsp_exchanges;
  std::vector<RtpPacketRecord> rtp_packets;
};

struct VerificationResult {
  bool success;
  std::string error_message;
};

}  // namespace AirBeamDoctor
