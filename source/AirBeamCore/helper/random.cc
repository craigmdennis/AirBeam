// Copyright (c) 2025 ChenKS12138

#include "random.h"

#include "fmt/core.h"

namespace AirBeamCore {
namespace helper {

RandomGenerator::RandomGenerator() : gen_(std::random_device{}()) {}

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
  std::lock_guard<std::mutex> lock(mtx_);
  std::uniform_int_distribution<uint64_t> dis;
  return dis(gen_);
}

const std::string RandomGenerator::GenNumStr(int length) {
  if (use_deterministic_.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(mtx_);
    return deterministic_sid_;
  }
  std::lock_guard<std::mutex> lock(mtx_);
  std::uniform_int_distribution<int> dist(0, 9);
  std::string result;
  result.reserve(length);
  for (int i = 0; i < length; ++i) {
    result += fmt::format("{}", dist(gen_));
  }
  return result;
}

const std::string RandomGenerator::GenHexStr(int length) {
  if (use_deterministic_.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(mtx_);
    return deterministic_sci_;
  }
  std::lock_guard<std::mutex> lock(mtx_);
  static const char hex_chars[] = "0123456789abcdef";
  std::uniform_int_distribution<int> dist(0, 15);
  std::string result;
  result.reserve(length);
  for (int i = 0; i < length; ++i) {
    result += hex_chars[dist(gen_)];
  }
  return result;
}

}  // namespace helper
}  // namespace AirBeamCore
