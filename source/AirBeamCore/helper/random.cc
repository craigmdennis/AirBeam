// Copyright (c) 2025 ChenKS12138

#include "random.h"

#include <random>

#include "fmt/core.h"

namespace AirBeamCore {
namespace helper {

RandomGenerator::RandomGenerator() {}

RandomGenerator& RandomGenerator::GetInstance() {
  static RandomGenerator instance;
  return instance;
}

void RandomGenerator::SetDeterministicValues(const std::string& sid,
                                             const std::string& sci,
                                             uint64_t ssrc,
                                             uint16_t seq_number) {
  std::lock_guard<std::mutex> lock(mtx_);
  deterministic_sid_ = sid;
  deterministic_sci_ = sci;
  deterministic_ssrc_ = ssrc;
  deterministic_seq_number_ = seq_number;
  use_deterministic_.store(true, std::memory_order_release);
}

uint64_t RandomGenerator::GenU64() {
  if (use_deterministic_.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(mtx_);
    return deterministic_ssrc_;
  }
  std::random_device rd;
  std::mt19937_64 gen(rd());
  std::uniform_int_distribution<uint64_t> dis;
  return dis(gen);
}

const std::string RandomGenerator::GenNumStr(int length) {
  if (use_deterministic_.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(mtx_);
    return deterministic_sid_;
  }
  static std::mt19937 gen(std::random_device{}());
  std::uniform_int_distribution<int> dist(0, 9);
  std::string result;
  result.reserve(length);
  for (int i = 0; i < length; ++i) {
    result += fmt::format("{}", dist(gen));
  }
  return result;
}

const std::string RandomGenerator::GenHexStr(int length) {
  if (use_deterministic_.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(mtx_);
    return deterministic_sci_;
  }
  static const char hex_chars[] = "0123456789abcdef";
  std::string result;
  result.reserve(length);
  for (int i = 0; i < length; ++i) {
    result += hex_chars[std::rand() % 16];
  }
  return result;
}

}  // namespace helper
}  // namespace AirBeamCore
