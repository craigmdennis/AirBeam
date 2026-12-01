// Keeps a byte stream aligned to a Core Audio device's sample clock.

#pragma once

#include <cstdint>

namespace AirBeamCore {
namespace raop {

// Core Audio hands an output device buffers stamped with the device sample
// time of their first frame. RAOP numbers frames by their position in the
// stream. Align() says how to write each buffer so that stream position N is
// device sample N: silence before a buffer that starts after the end of the
// previous one, and frames skipped where a buffer repeats samples already
// written.
class DeviceTimeline {
 public:
  struct Alignment {
    uint64_t silence_frames = 0;  // write this many silent frames first
    uint64_t skip_frames = 0;     // then drop this many frames from the buffer
  };

  Alignment Align(double sample_time, uint64_t frames) {
    Alignment a;
    const int64_t start = static_cast<int64_t>(sample_time);
    if (start > next_) {
      a.silence_frames = static_cast<uint64_t>(start - next_);
    } else if (start < next_) {
      const uint64_t overlap = static_cast<uint64_t>(next_ - start);
      a.skip_frames = overlap < frames ? overlap : frames;
    }
    const int64_t end = start + static_cast<int64_t>(frames);
    if (end > next_) next_ = end;
    silence_total_ += a.silence_frames;
    skip_total_ += a.skip_frames;
    return a;
  }

  void Reset() {
    next_ = 0;
    silence_total_ = 0;
    skip_total_ = 0;
  }

  uint64_t SilenceTotal() const { return silence_total_; }
  uint64_t SkipTotal() const { return skip_total_; }

 private:
  int64_t next_ = 0;  // device sample time of the next frame the stream needs
  uint64_t silence_total_ = 0;
  uint64_t skip_total_ = 0;
};

}  // namespace raop
}  // namespace AirBeamCore
