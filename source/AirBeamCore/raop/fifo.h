// Copyright (c) 2025 ChenKS12138

#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

namespace AirBeamCore {
namespace raop {
class ConcurrentByteFIFO {
 public:
  explicit ConcurrentByteFIFO(size_t capacity)
      : buffer_(capacity),
        capacity_(capacity),
        head_(0),
        tail_(0),
        size_(0),
        stopped_(false) {}

  size_t Write(
      const uint8_t* data, size_t length,
      std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

  size_t Read(uint8_t* data, size_t length,
              std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

  size_t TryWrite(const uint8_t* data, size_t length);
  size_t TryRead(uint8_t* data, size_t length);

  void Stop();

  bool Empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return size_ == 0;
  }

  bool Full() const;

 private:
  size_t WriteContiguous(const uint8_t* data, size_t length);
  size_t ReadContiguous(uint8_t* data, size_t length);

  std::vector<uint8_t> buffer_;
  const size_t capacity_;
  size_t head_;
  size_t tail_;
  size_t size_;
  bool stopped_;

  mutable std::mutex mutex_;
  std::condition_variable not_full_cv_;
  std::condition_variable not_empty_cv_;
};
}  // namespace raop
}  // namespace AirBeamCore
