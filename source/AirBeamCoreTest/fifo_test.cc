#include "raop/fifo.h"

#include <gtest/gtest.h>

#include <atomic>
#include <numeric>
#include <random>
#include <thread>
#include <vector>

using namespace AirBeamCore::raop;

TEST(ConcurrentByteFIFOTest, BasicWriteAndRead) {
  ConcurrentByteFIFO fifo(8);

  std::vector<uint8_t> input = {1, 2, 3, 4};
  std::vector<uint8_t> output(4);

  EXPECT_EQ(fifo.Write(input.data(), input.size()), 4);
  EXPECT_FALSE(fifo.Empty());

  EXPECT_EQ(fifo.Read(output.data(), output.size()), 4);
  EXPECT_TRUE(fifo.Empty());
  EXPECT_EQ(input, output);
}

TEST(ConcurrentByteFIFOTest, WriteBlocksWhenFull) {
  ConcurrentByteFIFO fifo(4);

  std::vector<uint8_t> input = {1, 2, 3, 4};
  EXPECT_EQ(fifo.Write(input.data(), input.size()), 4);
  EXPECT_TRUE(fifo.Full());

  std::thread reader([&fifo]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    uint8_t temp[4];
    fifo.Read(temp, 4);
  });

  std::thread writer([&fifo]() {
    std::vector<uint8_t> data = {5, 6, 7, 8};
    // 会阻塞直到 reader 释放空间
    fifo.Write(data.data(), data.size());
  });

  reader.join();
  writer.join();

  EXPECT_TRUE(fifo.Full());
}

TEST(ConcurrentByteFIFOTest, ReadBlocksWhenEmpty) {
  ConcurrentByteFIFO fifo(4);

  std::thread writer([&fifo]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    uint8_t data[4] = {10, 11, 12, 13};
    fifo.Write(data, 4);
  });

  std::vector<uint8_t> output(4);
  size_t read = fifo.Read(output.data(), 4);

  writer.join();
  EXPECT_EQ(read, 4);
  EXPECT_EQ(output[0], 10);
  EXPECT_EQ(output[3], 13);
}

TEST(ConcurrentByteFIFOTest, ConcurrentReadWrite) {
  ConcurrentByteFIFO fifo(16);
  std::vector<uint8_t> write_data(1000);
  std::iota(write_data.begin(), write_data.end(), 0);  // 填充 0~999

  std::vector<uint8_t> read_data(1000);

  std::thread writer([&]() {
    size_t offset = 0;
    while (offset < write_data.size()) {
      size_t chunk = std::min<size_t>(8, write_data.size() - offset);
      offset += fifo.Write(&write_data[offset], chunk);
    }
  });

  std::thread reader([&]() {
    size_t offset = 0;
    while (offset < read_data.size()) {
      size_t chunk = std::min<size_t>(8, read_data.size() - offset);
      offset += fifo.Read(&read_data[offset], chunk);
    }
  });

  writer.join();
  reader.join();

  EXPECT_EQ(write_data, read_data);
}

TEST(ConcurrentByteFIFOTest, WriteTimeoutWhenFull) {
  ConcurrentByteFIFO fifo(2);
  std::vector<uint8_t> input = {1, 2};
  EXPECT_EQ(fifo.Write(input.data(), input.size()), 2);
  EXPECT_TRUE(fifo.Full());

  std::vector<uint8_t> more = {3, 4};
  // 由于已满，且timeout很短，应该直接超时返回0
  auto start = std::chrono::steady_clock::now();
  size_t written =
      fifo.Write(more.data(), more.size(), std::chrono::milliseconds(30));
  auto end = std::chrono::steady_clock::now();
  EXPECT_EQ(written, 0);
  EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                .count(),
            25);
}

TEST(ConcurrentByteFIFOTest, ReadTimeoutWhenEmpty) {
  ConcurrentByteFIFO fifo(2);
  uint8_t buf[2];
  // 由于为空，且timeout很短，应该直接超时返回0
  auto start = std::chrono::steady_clock::now();
  size_t read = fifo.Read(buf, 2, std::chrono::milliseconds(30));
  auto end = std::chrono::steady_clock::now();
  EXPECT_EQ(read, 0);
  EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                .count(),
            25);
}

TEST(ConcurrentByteFIFOTest, TryWriteReturnsPartialWhenNearFull) {
  ConcurrentByteFIFO fifo(4);
  uint8_t a[3] = {1, 2, 3};
  EXPECT_EQ(fifo.TryWrite(a, 3), 3u);
  uint8_t b[3] = {4, 5, 6};
  EXPECT_EQ(fifo.TryWrite(b, 3), 1u);
  EXPECT_TRUE(fifo.Full());
}

TEST(ConcurrentByteFIFOTest, TryWriteDropsWhenFull) {
  ConcurrentByteFIFO fifo(2);
  uint8_t a[2] = {1, 2};
  EXPECT_EQ(fifo.TryWrite(a, 2), 2u);
  uint8_t b[2] = {3, 4};
  EXPECT_EQ(fifo.TryWrite(b, 2), 0u);
}

TEST(ConcurrentByteFIFOTest, TryReadReturnsZeroWhenEmpty) {
  ConcurrentByteFIFO fifo(4);
  uint8_t out[4];
  EXPECT_EQ(fifo.TryRead(out, 4), 0u);
}

TEST(ConcurrentByteFIFOTest, BulkWriteWrapsAroundCorrectly) {
  ConcurrentByteFIFO fifo(8);
  uint8_t initial[5] = {1, 2, 3, 4, 5};
  fifo.Write(initial, 5);
  uint8_t drained[3];
  fifo.Read(drained, 3);
  uint8_t more[5] = {10, 11, 12, 13, 14};
  EXPECT_EQ(fifo.Write(more, 5), 5u);
  uint8_t out[7];
  EXPECT_EQ(fifo.Read(out, 7), 7u);
  EXPECT_EQ(out[0], 4);
  EXPECT_EQ(out[1], 5);
  EXPECT_EQ(out[2], 10);
  EXPECT_EQ(out[6], 14);
}

TEST(ConcurrentByteFIFOTest, StopUnblocksBlockedReader) {
  ConcurrentByteFIFO fifo(4);
  std::thread stopper([&fifo]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    fifo.Stop();
  });
  uint8_t buf[4];
  size_t r = fifo.Read(buf, 4);
  stopper.join();
  EXPECT_EQ(r, 0u);
}

TEST(ConcurrentByteFIFOTest, StopUnblocksBlockedWriter) {
  ConcurrentByteFIFO fifo(2);
  uint8_t initial[2] = {1, 2};
  fifo.Write(initial, 2);
  std::thread stopper([&fifo]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    fifo.Stop();
  });
  uint8_t more[2] = {3, 4};
  size_t w = fifo.Write(more, 2);
  stopper.join();
  EXPECT_EQ(w, 0u);
}

// Drop-counter accounting: TryWrite reports the surplus bytes that didn't fit
// (and reports the full payload size when fully closed/stopped).
TEST(ConcurrentByteFIFOTest, TryWriteIncrementsDropCounter) {
  ConcurrentByteFIFO fifo(4);
  EXPECT_EQ(fifo.GetDropCount(), 0u);

  uint8_t a[3] = {1, 2, 3};
  EXPECT_EQ(fifo.TryWrite(a, 3), 3u);
  EXPECT_EQ(fifo.GetDropCount(), 0u);

  // 1 byte fits, 2 bytes drop.
  uint8_t b[3] = {4, 5, 6};
  EXPECT_EQ(fifo.TryWrite(b, 3), 1u);
  EXPECT_EQ(fifo.GetDropCount(), 2u);

  // Already full — all 4 drop.
  uint8_t c[4] = {7, 8, 9, 10};
  EXPECT_EQ(fifo.TryWrite(c, 4), 0u);
  EXPECT_EQ(fifo.GetDropCount(), 6u);
}

// Concurrent stress test with bulk semantics: variable-sized chunks, FIFO
// capacity well below the total payload so the buffer wraps many times. The
// reader must reconstruct the writer's iota sequence byte-for-byte.
TEST(ConcurrentByteFIFOTest, ConcurrentBulkStressPreservesOrder) {
  constexpr size_t kCapacity = 4096;
  constexpr size_t kTotal = 1 * 1024 * 1024;  // 1 MiB

  ConcurrentByteFIFO fifo(kCapacity);

  std::vector<uint8_t> write_data(kTotal);
  // Deterministic sequence the reader can reproduce. uint8_t wraps mod 256 —
  // that is the canonical form on both sides, so write/read comparisons stay
  // self-consistent without any extra normalisation.
  std::iota(write_data.begin(), write_data.end(),
            static_cast<uint8_t>(0));
  std::vector<uint8_t> read_data(kTotal, 0xFF);

  std::thread writer([&]() {
    std::mt19937 rng(0xC0FFEEu);
    std::uniform_int_distribution<size_t> dist(16, 2048);
    size_t offset = 0;
    while (offset < kTotal) {
      size_t chunk = std::min(dist(rng), kTotal - offset);
      size_t w = fifo.Write(&write_data[offset], chunk);
      ASSERT_EQ(w, chunk) << "blocking Write must not return short in this test";
      offset += w;
    }
  });

  std::thread reader([&]() {
    std::mt19937 rng(0xBADF00Du);
    std::uniform_int_distribution<size_t> dist(16, 2048);
    size_t offset = 0;
    while (offset < kTotal) {
      size_t chunk = std::min(dist(rng), kTotal - offset);
      size_t r = fifo.Read(&read_data[offset], chunk);
      ASSERT_EQ(r, chunk) << "blocking Read must not return short in this test";
      offset += r;
    }
  });

  writer.join();
  reader.join();

  EXPECT_EQ(write_data, read_data);
  EXPECT_TRUE(fifo.Empty());
  // Capacity (4096) << total (1 MiB) → the ring wrapped many times during
  // this run, so the bulk wrap-around path was exercised.
  EXPECT_GT(kTotal / kCapacity, 64u);
}

// Exact-capacity wrap boundary: fill, drain, fill again. The first fill ends
// with head_ at 0 (wrapped); the second fill must lay bytes down from offset
// 0 without corrupting itself or the drained snapshot.
TEST(ConcurrentByteFIFOTest, ExactCapacityWrapBoundary) {
  constexpr size_t kCapacity = 32;
  ConcurrentByteFIFO fifo(kCapacity);

  std::vector<uint8_t> first(kCapacity);
  std::iota(first.begin(), first.end(), static_cast<uint8_t>(0));
  EXPECT_EQ(fifo.TryWrite(first.data(), first.size()), kCapacity);
  EXPECT_TRUE(fifo.Full());

  std::vector<uint8_t> first_out(kCapacity);
  EXPECT_EQ(fifo.TryRead(first_out.data(), first_out.size()), kCapacity);
  EXPECT_TRUE(fifo.Empty());
  EXPECT_EQ(first, first_out);

  // head_ and tail_ have both advanced exactly capacity_ bytes — they wrap to
  // 0. The next write must start cleanly at offset 0 with no overlap into the
  // bytes we just read.
  std::vector<uint8_t> second(kCapacity);
  std::iota(second.begin(), second.end(), static_cast<uint8_t>(100));
  EXPECT_EQ(fifo.TryWrite(second.data(), second.size()), kCapacity);
  EXPECT_TRUE(fifo.Full());

  std::vector<uint8_t> second_out(kCapacity);
  EXPECT_EQ(fifo.TryRead(second_out.data(), second_out.size()), kCapacity);
  for (size_t i = 0; i < kCapacity; ++i) {
    EXPECT_EQ(second_out[i], static_cast<uint8_t>(100 + i))
        << "mismatch at index " << i;
  }
  // Confirm the first read's contents weren't disturbed by the second write.
  for (size_t i = 0; i < kCapacity; ++i) {
    EXPECT_EQ(first_out[i], static_cast<uint8_t>(i))
        << "first_out clobbered at index " << i;
  }
}

// Lifecycle edges around the terminal Stop() state.
TEST(ConcurrentByteFIFOTest, TryWriteAfterStopReturnsZero) {
  ConcurrentByteFIFO fifo(8);
  fifo.Stop();
  uint8_t data[4] = {1, 2, 3, 4};
  EXPECT_EQ(fifo.TryWrite(data, 4), 0u);
  // Per contract, fully-dropped TryWrite payload is counted as dropped bytes.
  EXPECT_EQ(fifo.GetDropCount(), 4u);
}

TEST(ConcurrentByteFIFOTest, TryReadDrainsAfterStop) {
  ConcurrentByteFIFO fifo(8);
  uint8_t in[4] = {1, 2, 3, 4};
  ASSERT_EQ(fifo.TryWrite(in, 4), 4u);
  fifo.Stop();

  uint8_t out[4] = {};
  // Stop() is a hard stop for *blocking* waiters; TryRead is non-blocking and
  // continues to surface whatever is buffered.
  EXPECT_EQ(fifo.TryRead(out, 4), 4u);
  for (size_t i = 0; i < 4; ++i) EXPECT_EQ(out[i], in[i]);
  EXPECT_TRUE(fifo.Empty());
  uint8_t more[4] = {};
  EXPECT_EQ(fifo.TryRead(more, 4), 0u);
}

// Lifecycle edges around the softer CloseWriter() state.
TEST(ConcurrentByteFIFOTest, WriteAfterCloseWriterReturnsZero) {
  ConcurrentByteFIFO fifo(8);
  fifo.CloseWriter();
  uint8_t data[4] = {1, 2, 3, 4};
  EXPECT_EQ(fifo.Write(data, 4), 0u);
  EXPECT_EQ(fifo.TryWrite(data, 4), 0u);
  // TryWrite onto a closed writer drops everything it was asked to enqueue.
  EXPECT_EQ(fifo.GetDropCount(), 4u);
}

TEST(ConcurrentByteFIFOTest, ReadDrainsAfterCloseWriter) {
  ConcurrentByteFIFO fifo(16);
  uint8_t in[5] = {10, 20, 30, 40, 50};
  ASSERT_EQ(fifo.Write(in, 5), 5u);
  fifo.CloseWriter();

  // Blocking Read drains the buffered bytes...
  uint8_t out[5] = {};
  EXPECT_EQ(fifo.Read(out, 5), 5u);
  for (size_t i = 0; i < 5; ++i) EXPECT_EQ(out[i], in[i]);

  // ...and then returns 0 immediately rather than blocking forever.
  uint8_t more[5] = {};
  auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(fifo.Read(more, 5), 0u);
  auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed)
                .count(),
            100);
}

TEST(ConcurrentByteFIFOTest, CloseWriterUnblocksBlockedReader) {
  ConcurrentByteFIFO fifo(4);
  std::thread closer([&fifo]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    fifo.CloseWriter();
  });
  uint8_t buf[4] = {};
  size_t r = fifo.Read(buf, 4);
  closer.join();
  EXPECT_EQ(r, 0u);
}

TEST(ConcurrentByteFIFOTest, CloseWriterIsIdempotent) {
  ConcurrentByteFIFO fifo(4);
  fifo.CloseWriter();
  fifo.CloseWriter();  // second call is a no-op
  uint8_t data[2] = {1, 2};
  EXPECT_EQ(fifo.Write(data, 2), 0u);
}

TEST(ConcurrentByteFIFOTest, StopAfterCloseWriterIsTerminal) {
  ConcurrentByteFIFO fifo(8);
  uint8_t in[3] = {7, 8, 9};
  ASSERT_EQ(fifo.Write(in, 3), 3u);
  fifo.CloseWriter();
  fifo.Stop();
  // After Stop, blocking Read returns 0 even though 3 bytes are still buffered.
  uint8_t out[3] = {};
  EXPECT_EQ(fifo.Read(out, 3), 0u);
}
// The driver stops the FIFO on every StopIO and must stream again on the next
// StartIO. Reset() reopens it empty, so stale audio from before the pause is
// not played late.
TEST(ConcurrentByteFIFOTest, ResetReopensAfterStopAndClearsData) {
  ConcurrentByteFIFO fifo(8);
  uint8_t stale[3] = {1, 2, 3};
  ASSERT_EQ(fifo.Write(stale, 3), 3u);
  fifo.Stop();
  ASSERT_EQ(fifo.TryWrite(stale, 3), 0u);

  fifo.Reset();
  EXPECT_TRUE(fifo.Empty());
  uint8_t fresh[2] = {9, 8};
  EXPECT_EQ(fifo.TryWrite(fresh, 2), 2u);
  uint8_t out[2] = {};
  EXPECT_EQ(fifo.Read(out, 2), 2u);
  EXPECT_EQ(out[0], 9);
  EXPECT_EQ(out[1], 8);
}
