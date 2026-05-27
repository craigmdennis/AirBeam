#include "raop/fifo.h"

#include <gtest/gtest.h>

#include <numeric>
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