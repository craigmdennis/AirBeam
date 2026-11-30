// Copyright (c) 2025 ChenKS12138

#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

namespace AirBeamCore {
namespace raop {

// ConcurrentByteFIFO — bounded MPSC-ish byte ring with three lifecycle states:
//
//   open            : initial state. Write/TryWrite accept bytes; Read/TryRead
//                     deliver them. Blocking Write blocks when full; blocking
//                     Read blocks when empty.
//   writer_closed   : entered by CloseWriter(). No more producer input is
//                     expected. Write() returns 0 immediately; TryWrite()
//                     returns 0. Read()/TryRead() continue to drain remaining
//                     bytes; once the buffer is empty, blocking Read() returns
//                     0 instead of waiting for new data.
//   stopped         : entered by Stop(). Terminal. Blocking Write() returns 0;
//                     blocking Read() returns 0 even if bytes remain (drops
//                     residual). TryRead() still returns whatever is buffered
//                     until callers stop draining — Stop() is a hard stop for
//                     blocking waiters, not a destructor.
//
// Valid transitions:
//   open          -> writer_closed (CloseWriter)
//   open          -> stopped       (Stop)
//   writer_closed -> stopped       (Stop)
//   any state     -> open, empty   (Reset)
//
// CloseWriter() and Stop() are each idempotent. CloseWriter() after Stop() is
// a no-op. Reset() is the only way back to open; call it only when no thread
// is blocked in Read or Write.
class ConcurrentByteFIFO {
 public:
  explicit ConcurrentByteFIFO(size_t capacity)
      : buffer_(capacity),
        capacity_(capacity),
        head_(0),
        tail_(0),
        size_(0),
        stopped_(false),
        writer_closed_(false),
        drops_(0) {}

  size_t Write(
      const uint8_t* data, size_t length,
      std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

  size_t Read(uint8_t* data, size_t length,
              std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

  size_t TryWrite(const uint8_t* data, size_t length);
  size_t TryRead(uint8_t* data, size_t length);

  // Signal that no further writes will arrive. Wakes any blocked reader so it
  // can drain and return cleanly when the buffer empties. Idempotent.
  void CloseWriter();

  // Hard stop. Wakes all blocked waiters; subsequent blocking Read/Write
  // return 0 even if data remains. Idempotent.
  void Stop();
  // Discards buffered bytes and returns to open. The drop counter is kept.
  void Reset();

  // Total bytes dropped by TryWrite() because the FIFO was full or closed.
  // Lifetime-cumulative; uses relaxed atomics — value is a pure counter, no
  // happens-before ordering implied with other state. Safe to call from any
  // thread.
  uint64_t GetDropCount() const noexcept;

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
  bool writer_closed_;
  std::atomic<uint64_t> drops_;

  mutable std::mutex mutex_;
  std::condition_variable not_full_cv_;
  std::condition_variable not_empty_cv_;
};
}  // namespace raop
}  // namespace AirBeamCore
