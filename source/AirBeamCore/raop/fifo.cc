// Copyright (c) 2025 ChenKS12138

#include "fifo.h"

#include <algorithm>
#include <cstring>

namespace AirBeamCore {
namespace raop {

size_t ConcurrentByteFIFO::WriteContiguous(const uint8_t* data, size_t length) {
  size_t writable = std::min(length, capacity_ - size_);
  size_t first_run = std::min(writable, capacity_ - head_);
  std::memcpy(&buffer_[head_], data, first_run);
  if (writable > first_run) {
    std::memcpy(&buffer_[0], data + first_run, writable - first_run);
  }
  head_ = (head_ + writable) % capacity_;
  size_ += writable;
  return writable;
}

size_t ConcurrentByteFIFO::ReadContiguous(uint8_t* data, size_t length) {
  size_t readable = std::min(length, size_);
  size_t first_run = std::min(readable, capacity_ - tail_);
  std::memcpy(data, &buffer_[tail_], first_run);
  if (readable > first_run) {
    std::memcpy(data + first_run, &buffer_[0], readable - first_run);
  }
  tail_ = (tail_ + readable) % capacity_;
  size_ -= readable;
  return readable;
}

size_t ConcurrentByteFIFO::Write(const uint8_t* data, size_t length,
                                 std::chrono::milliseconds timeout) {
  size_t written = 0;
  while (written < length) {
    std::unique_lock<std::mutex> lock(mutex_);
    // In writer_closed or stopped state we accept no more input.
    if (stopped_ || writer_closed_) break;
    if (size_ == capacity_) {
      if (timeout == std::chrono::milliseconds(0)) {
        not_full_cv_.wait(lock, [this]() {
          return size_ < capacity_ || stopped_ || writer_closed_;
        });
      } else if (!not_full_cv_.wait_for(lock, timeout, [this]() {
                   return size_ < capacity_ || stopped_ || writer_closed_;
                 })) {
        break;
      }
    }
    if (stopped_ || writer_closed_) break;

    size_t w = WriteContiguous(data + written, length - written);
    written += w;
    lock.unlock();
    if (w > 0) not_empty_cv_.notify_one();
  }
  return written;
}

size_t ConcurrentByteFIFO::Read(uint8_t* data, size_t length,
                                std::chrono::milliseconds timeout) {
  size_t read_count = 0;
  while (read_count < length) {
    std::unique_lock<std::mutex> lock(mutex_);
    // Hard stop: bail even if bytes remain.
    if (stopped_) break;
    if (size_ == 0) {
      // Writer-closed + empty: no more data ever; return cleanly.
      if (writer_closed_) break;
      if (timeout == std::chrono::milliseconds(0)) {
        not_empty_cv_.wait(lock, [this]() {
          return size_ > 0 || stopped_ || writer_closed_;
        });
      } else if (!not_empty_cv_.wait_for(lock, timeout, [this]() {
                   return size_ > 0 || stopped_ || writer_closed_;
                 })) {
        break;
      }
    }
    if (stopped_) break;
    if (size_ == 0 && writer_closed_) break;

    size_t r = ReadContiguous(data + read_count, length - read_count);
    read_count += r;
    lock.unlock();
    if (r > 0) not_full_cv_.notify_one();
  }
  return read_count;
}

size_t ConcurrentByteFIFO::TryWrite(const uint8_t* data, size_t length) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (stopped_ || writer_closed_) {
    // Writer is no longer accepting input — every requested byte is dropped.
    if (length > 0) {
      drops_.fetch_add(static_cast<uint64_t>(length),
                       std::memory_order_relaxed);
    }
    return 0;
  }
  size_t w = WriteContiguous(data, length);
  if (length > w) {
    drops_.fetch_add(static_cast<uint64_t>(length - w),
                     std::memory_order_relaxed);
  }
  lock.unlock();
  if (w > 0) not_empty_cv_.notify_one();
  return w;
}

size_t ConcurrentByteFIFO::TryRead(uint8_t* data, size_t length) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (size_ == 0) return 0;
  size_t r = ReadContiguous(data, length);
  lock.unlock();
  if (r > 0) not_full_cv_.notify_one();
  return r;
}

void ConcurrentByteFIFO::CloseWriter() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (writer_closed_) return;
    writer_closed_ = true;
  }
  // Wake any blocked writer (return 0) and any blocked reader (so it can
  // observe the empty + writer_closed condition and return).
  not_full_cv_.notify_all();
  not_empty_cv_.notify_all();
}

void ConcurrentByteFIFO::Stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = true;
  }
  not_full_cv_.notify_all();
  not_empty_cv_.notify_all();
}

void ConcurrentByteFIFO::Reset() {
  std::lock_guard<std::mutex> lock(mutex_);
  head_ = tail_ = size_ = 0;
  stopped_ = false;
  writer_closed_ = false;
}

uint64_t ConcurrentByteFIFO::GetDropCount() const noexcept {
  return drops_.load(std::memory_order_relaxed);
}

bool ConcurrentByteFIFO::Full() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return size_ == capacity_;
}

}  // namespace raop
}  // namespace AirBeamCore
