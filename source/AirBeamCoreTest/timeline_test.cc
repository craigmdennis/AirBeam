#include "raop/timeline.h"

#include <gtest/gtest.h>

using AirBeamCore::raop::DeviceTimeline;

// The FIFO frame index must equal the device sample time, so a frame's RTP
// timestamp matches the device clock.
TEST(DeviceTimelineTest, FirstWriteAfterZeroIsPrecededBySilence) {
  DeviceTimeline t;
  auto a = t.Align(100, 512);
  EXPECT_EQ(a.silence_frames, 100u);
  EXPECT_EQ(a.skip_frames, 0u);
}

TEST(DeviceTimelineTest, ContiguousWritesNeedNoChange) {
  DeviceTimeline t;
  t.Align(0, 512);
  auto a = t.Align(512, 512);
  EXPECT_EQ(a.silence_frames, 0u);
  EXPECT_EQ(a.skip_frames, 0u);
}

TEST(DeviceTimelineTest, GapIsFilledWithSilence) {
  DeviceTimeline t;
  t.Align(0, 512);
  auto a = t.Align(612, 512);
  EXPECT_EQ(a.silence_frames, 100u);
  EXPECT_EQ(a.skip_frames, 0u);
}

TEST(DeviceTimelineTest, OverlapIsSkipped) {
  DeviceTimeline t;
  t.Align(0, 512);
  auto a = t.Align(412, 512);
  EXPECT_EQ(a.silence_frames, 0u);
  EXPECT_EQ(a.skip_frames, 100u);
  // The next write continues from the end of the overlapping one.
  auto b = t.Align(924, 512);
  EXPECT_EQ(b.silence_frames, 0u);
  EXPECT_EQ(b.skip_frames, 0u);
}

TEST(DeviceTimelineTest, FullyRepeatedWriteIsSkippedEntirely) {
  DeviceTimeline t;
  t.Align(0, 512);
  auto a = t.Align(0, 512);
  EXPECT_EQ(a.skip_frames, 512u);
  EXPECT_EQ(t.Align(512, 512).skip_frames, 0u);
}

TEST(DeviceTimelineTest, ResetStartsAgainAtZero) {
  DeviceTimeline t;
  t.Align(0, 512);
  t.Reset();
  EXPECT_EQ(t.Align(0, 512).silence_frames, 0u);
}
