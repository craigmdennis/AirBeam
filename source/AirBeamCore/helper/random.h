// Copyright (c) 2025 ChenKS12138

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <random>
#include <string>

namespace AirBeamCore {
namespace helper {
class RandomGenerator {
 private:
  RandomGenerator();

 public:
  static RandomGenerator& GetInstance();
  uint64_t GenU64();
  const std::string GenNumStr(int length);
  const std::string GenHexStr(int length);

  void SetDeterministicValues(const std::string& sid, const std::string& sci,
                              uint64_t ssrc, uint16_t seq_number);

 private:
  std::string deterministic_sid_;
  std::string deterministic_sci_;
  uint64_t deterministic_ssrc_ = 0;
  uint16_t deterministic_seq_number_ = 0;
  std::atomic<bool> use_deterministic_{false};
  std::mutex mtx_;
  std::mt19937_64 gen_;
};
}  // namespace helper
}  // namespace AirBeamCore
