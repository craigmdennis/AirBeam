// Copyright (c) 2025 ChenKS12138

#pragma once

#include <cstdint>

namespace AirBeamCore {

namespace raop {
constexpr uint64_t kSampleRate44100 = 44'100;
constexpr uint64_t kPCMChunkLength = 352;
// Seconds between the NTP epoch (1900-01-01 00:00:00 UTC) and the Unix epoch
// (1970-01-01 00:00:00 UTC) = 70 years * 365.25 days/year = 2,208,988,800.
// Used to convert std::chrono::system_clock (Unix epoch) into NTP wall time.
constexpr uint32_t kNtpUnixEpochOffsetSec = 0x83AA7E80;
}  // namespace raop
}  // namespace AirBeamCore
