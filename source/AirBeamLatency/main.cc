// AirBeamLatency measures send-to-sound latency acoustically.
//
// It streams silence with a short click every --interval seconds to a RAOP
// receiver, records the Mac's default microphone, and reports, for each click,
// the time from handing the click's packet to Raop::SendChunk to the click's
// onset in the microphone signal. Both times come from mach_absolute_time, so
// no clock conversion is involved.
//
// With no --ip, it plays the same click through the Mac's default output
// instead. That run measures the measurement chain itself (Mac output latency,
// microphone input latency, air gap), which is the error floor of every RAOP
// number.
//
// Acoustic travel adds about 2.9 ms per metre between speaker and microphone.

#include <AudioToolbox/AudioToolbox.h>
#include <mach/mach_time.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/strings/numbers.h"
#include "absl/flags/parse.h"
#include "helper/errcode.h"
#include "raop/codec.h"
#include "raop/constants.h"
#include "raop/raop.h"
#include "raop/rtp.h"

ABSL_FLAG(std::string, ip, "",
          "RAOP receiver IP. Empty: calibrate with the Mac's own output.");
ABSL_FLAG(int, port, 7000, "RAOP receiver port.");
ABSL_FLAG(std::vector<std::string>, latency, {"auto"},
          "Comma-separated playout latencies, in 44.1 kHz frames, to send in "
          "sync packets. One RAOP session runs per value. Negative values ask "
          "the receiver to play early. auto: use the receiver's "
          "Audio-Latency.");
ABSL_FLAG(int, clicks, 8, "Number of clicks to measure.");
ABSL_FLAG(double, interval, 3.0,
          "Seconds between clicks. Keep it above the expected latency, or a "
          "click is matched to the wrong send.");
ABSL_FLAG(int, volume, 40, "Receiver volume, percent.");
ABSL_FLAG(int, packet_frames, 352,
          "Audio frames per RTP packet, 1 to 352. RAOP senders use 352.");
ABSL_FLAG(double, gain, 1.0,
          "Click level for the run without --ip, 0 to 1. Lower is quieter.");
ABSL_FLAG(std::string, output_uid, "BuiltInSpeakerDevice",
          "Core Audio device UID for the calibration run (no --ip).");

namespace {
using namespace AirBeamCore::raop;

constexpr double kMicRate = 48000;
constexpr double kOutRate = 44100;
constexpr double kClickHz = 3000;
constexpr int kClickFrames = 132;  // 3 ms at 44.1 kHz
constexpr double kPreRollSec = 2.0;

double HostToSec(uint64_t host) {
  static const mach_timebase_info_data_t tb = [] {
    mach_timebase_info_data_t t;
    mach_timebase_info(&t);
    return t;
  }();
  return static_cast<double>(host) * tb.numer / tb.denom / 1e9;
}

uint64_t SecToHost(double sec) {
  static const mach_timebase_info_data_t tb = [] {
    mach_timebase_info_data_t t;
    mach_timebase_info(&t);
    return t;
  }();
  return static_cast<uint64_t>(sec * 1e9 * tb.denom / tb.numer);
}

// Device latency plus first-stream latency, in seconds, for `device` in
// `scope`. Core Audio timestamps exclude these: an input timestamp is this
// much later than the sound reached the microphone, and an output sample
// reaches the air this much after its timestamp.
double DeviceLatencySec(AudioObjectID device, AudioObjectPropertyScope scope) {
  auto get_u32 = [](AudioObjectID id, AudioObjectPropertySelector sel,
                    AudioObjectPropertyScope sc) -> UInt32 {
    AudioObjectPropertyAddress a = {sel, sc, kAudioObjectPropertyElementMain};
    UInt32 v = 0, size = sizeof(v);
    return AudioObjectGetPropertyData(id, &a, 0, nullptr, &size, &v) == noErr
               ? v
               : 0;
  };
  UInt32 frames = get_u32(device, kAudioDevicePropertyLatency, scope);
  AudioObjectPropertyAddress a = {kAudioDevicePropertyStreams, scope,
                                  kAudioObjectPropertyElementMain};
  AudioStreamID stream = 0;
  UInt32 size = sizeof(stream);
  if (AudioObjectGetPropertyData(device, &a, 0, nullptr, &size, &stream) ==
          noErr &&
      size >= sizeof(stream)) {
    frames += get_u32(stream, kAudioStreamPropertyLatency,
                      kAudioObjectPropertyScopeGlobal);
  }
  Float64 rate = 0;
  a = {kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal,
       kAudioObjectPropertyElementMain};
  size = sizeof(rate);
  AudioObjectGetPropertyData(device, &a, 0, nullptr, &size, &rate);
  return rate > 0 ? frames / rate : 0;
}

AudioObjectID DefaultInputDevice() {
  AudioObjectPropertyAddress a = {kAudioHardwarePropertyDefaultInputDevice,
                                  kAudioObjectPropertyScopeGlobal,
                                  kAudioObjectPropertyElementMain};
  AudioObjectID id = 0;
  UInt32 size = sizeof(id);
  AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size,
                             &id);
  return id;
}

AudioObjectID DeviceForUID(const std::string& uid_str) {
  CFStringRef uid = CFStringCreateWithCString(nullptr, uid_str.c_str(),
                                              kCFStringEncodingUTF8);
  AudioObjectID id = 0;
  AudioValueTranslation t = {&uid, sizeof(uid), &id, sizeof(id)};
  AudioObjectPropertyAddress a = {kAudioHardwarePropertyDeviceForUID,
                                  kAudioObjectPropertyScopeGlobal,
                                  kAudioObjectPropertyElementMain};
  UInt32 size = sizeof(t);
  AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size,
                             &t);
  CFRelease(uid);
  return id;
}

float ClickSample(int n) {
  return 0.8f * std::sin(2 * M_PI * kClickHz * n / kOutRate);
}

AudioStreamBasicDescription MonoFloat(double rate) {
  AudioStreamBasicDescription f = {};
  f.mSampleRate = rate;
  f.mFormatID = kAudioFormatLinearPCM;
  f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  f.mChannelsPerFrame = 1;
  f.mBitsPerChannel = 32;
  f.mFramesPerPacket = 1;
  f.mBytesPerFrame = f.mBytesPerPacket = 4;
  return f;
}

class Mic {
 public:
  bool Start() {
    auto format = MonoFloat(kMicRate);
    if (AudioQueueNewInput(&format, OnInput, this, nullptr, nullptr, 0,
                           &queue_) != noErr) {
      return false;
    }
    for (int i = 0; i < 8; ++i) {
      AudioQueueBufferRef buf;
      AudioQueueAllocateBuffer(queue_, 256 * sizeof(float), &buf);
      AudioQueueEnqueueBuffer(queue_, buf, 0, nullptr);
    }
    return AudioQueueStart(queue_, nullptr) == noErr;
  }

  void Stop() {
    AudioQueueStop(queue_, true);
    AudioQueueDispose(queue_, true);
  }

  // Seconds from host time `t` to the onset of the click heard after it, or
  // -1 when no click stands out within `window` seconds. Writes the peak
  // 3 kHz level to `peak`.
  //
  // The signal is demodulated at the click frequency and summed over one
  // click length, so speech and broadband noise contribute little. The level
  // of a window starting at sample i reaches half its peak when half the
  // window overlaps the click, so the click starts n/2 samples after the
  // first index at half peak.
  double OnsetAfter(double t, double window, float& peak) {
    std::lock_guard<std::mutex> lock(mtx_);
    peak = 0;
    auto it = std::upper_bound(
        marks_.begin(), marks_.end(), t,
        [](double v, const std::pair<double, size_t>& m) {
          return v < m.first;
        });
    if (it == marks_.begin()) return -1;
    --it;
    const long n = std::lround(kClickFrames / kOutRate * kMicRate);
    long start = static_cast<long>(it->second) +
                 std::lround((t - it->first) * kMicRate);
    long end = std::min(start + static_cast<long>(window * kMicRate),
                        static_cast<long>(samples_.size()) - n);
    if (start < 0 || start >= end) return -1;

    // Prefix sums of the demodulated signal over [start, end + n).
    const double w = 2 * M_PI * kClickHz / kMicRate;
    const long len = end - start;
    std::vector<double> ci(len + n + 1, 0), cq(len + n + 1, 0);
    for (long k = 0; k < len + n; ++k) {
      double x = samples_[start + k];
      ci[k + 1] = ci[k] + x * std::cos(w * k);
      cq[k + 1] = cq[k] + x * std::sin(w * k);
    }
    std::vector<double> level(len);
    for (long i = 0; i < len; ++i) {
      double re = ci[i + n] - ci[i], im = cq[i + n] - cq[i];
      level[i] = std::sqrt(re * re + im * im) / n;
    }
    long peak_at = std::max_element(level.begin(), level.end()) - level.begin();
    peak = static_cast<float>(level[peak_at]);
    std::vector<double> sorted = level;
    std::nth_element(sorted.begin(), sorted.begin() + len / 2, sorted.end());
    if (level[peak_at] < 10 * sorted[len / 2]) return -1;

    long i = peak_at;
    while (i > 0 && level[i - 1] >= 0.5 * level[peak_at]) --i;
    return (i + n / 2.0) / kMicRate;
  }

 private:
  static void OnInput(void* self_ptr, AudioQueueRef queue,
                      AudioQueueBufferRef buf, const AudioTimeStamp* ts,
                      UInt32, const AudioStreamPacketDescription*) {
    auto* self = static_cast<Mic*>(self_ptr);
    if (ts->mFlags & kAudioTimeStampHostTimeValid) {
      std::lock_guard<std::mutex> lock(self->mtx_);
      const float* data = static_cast<const float*>(buf->mAudioData);
      size_t n = buf->mAudioDataByteSize / sizeof(float);
      self->marks_.emplace_back(HostToSec(ts->mHostTime),
                                self->samples_.size());
      self->samples_.insert(self->samples_.end(), data, data + n);
    }
    AudioQueueEnqueueBuffer(queue, buf, 0, nullptr);
  }

  AudioQueueRef queue_ = nullptr;
  std::mutex mtx_;
  std::vector<float> samples_;
  // (host seconds of a buffer's first sample, index of that sample)
  std::vector<std::pair<double, size_t>> marks_;
};

// Plays each click through the Mac's default output, scheduled 200 ms ahead
// at a known host time. Returns the host times the clicks were scheduled for.
std::vector<double> SendLocal(const std::string& output_uid, int clicks,
                              double interval) {
  std::vector<double> sends;
  auto format = MonoFloat(kOutRate);
  AudioQueueRef queue;
  if (AudioQueueNewOutput(&format, [](void*, AudioQueueRef, AudioQueueBufferRef) {},
                          nullptr, nullptr, nullptr, 0, &queue) != noErr) {
    fprintf(stderr, "AudioQueueNewOutput failed\n");
    return sends;
  }
  CFStringRef uid = CFStringCreateWithCString(nullptr, output_uid.c_str(),
                                              kCFStringEncodingUTF8);
  OSStatus set = AudioQueueSetProperty(queue, kAudioQueueProperty_CurrentDevice,
                                       &uid, sizeof(uid));
  CFRelease(uid);
  if (set != noErr) {
    fprintf(stderr, "Output device %s not found\n", output_uid.c_str());
    return sends;
  }
  AudioQueueSetParameter(queue, kAudioQueueParam_Volume,
                         static_cast<float>(absl::GetFlag(FLAGS_gain)));
  AudioQueueStart(queue, nullptr);
  std::this_thread::sleep_for(std::chrono::duration<double>(kPreRollSec));
  for (int c = 0; c < clicks; ++c) {
    AudioQueueBufferRef buf;
    AudioQueueAllocateBuffer(queue, 1024 * sizeof(float), &buf);
    auto* data = static_cast<float*>(buf->mAudioData);
    for (int n = 0; n < 1024; ++n) data[n] = n < kClickFrames ? ClickSample(n) : 0;
    buf->mAudioDataByteSize = 1024 * sizeof(float);

    AudioTimeStamp at = {};
    at.mFlags = kAudioTimeStampHostTimeValid;
    at.mHostTime = mach_absolute_time() + SecToHost(0.2);
    AudioTimeStamp actual = {};
    AudioQueueEnqueueBufferWithParameters(queue, buf, 0, nullptr, 0, 0, 0,
                                          nullptr, &at, &actual);
    bool actual_valid = actual.mFlags & kAudioTimeStampHostTimeValid;
    sends.push_back(HostToSec(actual_valid ? actual.mHostTime : at.mHostTime));
    std::this_thread::sleep_for(std::chrono::duration<double>(interval));
  }
  AudioQueueStop(queue, true);
  AudioQueueDispose(queue, true);
  return sends;
}

// Streams silence with clicks to a RAOP receiver. Returns the host times the
// click packets were handed to Raop::SendChunk.
std::vector<double> SendRaop(const std::string& ip, int port, bool override,
                             int latency, int volume, int clicks,
                             double interval, int packet_frames) {
  std::vector<double> sends;
  Raop raop(ip, port);
  if (override) raop.SetLatencyOverride(latency);
  if (raop.Start() != AirBeamCore::helper::kOk) {
    fprintf(stderr, "Raop::Start failed\n");
    return sends;
  }
  raop.SetVolume(volume);
  printf("Audio-Latency reported: %llu frames (%.1f ms)\n",
         static_cast<unsigned long long>(raop.GetReportedLatency()),
         raop.GetReportedLatency() * 1000.0 / kOutRate);
  printf("Sync packet latency used: %lld frames (%.1f ms)\n",
         static_cast<long long>(raop.GetLatency()),
         raop.GetLatency() * 1000.0 / kOutRate);

  const long frames_per_click = std::lround(interval * kOutRate);
  const long total = std::lround((kPreRollSec + clicks * interval) * kOutRate);
  long next_click = std::lround(kPreRollSec * kOutRate);

  // Each click starts on a packet boundary, so the packet that carries its
  // first frame is the one timestamped as the send.
  next_click -= next_click % packet_frames;
  long click_start = -1;
  RtpAudioPacketChunk chunk, encoded;
  for (long f = 0; f < total; f += packet_frames) {
    chunk.len_ = packet_frames * 4;
    std::memset(chunk.data_, 0, sizeof(chunk.data_));
    bool click = static_cast<int>(sends.size()) < clicks && f >= next_click;
    if (click) {
      click_start = f;
      next_click += frames_per_click;
      next_click -= next_click % packet_frames;
    }
    auto* pcm = reinterpret_cast<int16_t*>(chunk.data_);
    for (int n = 0; n < packet_frames; ++n) {
      long k = f + n - click_start;
      if (click_start >= 0 && k >= 0 && k < kClickFrames) {
        int16_t v = static_cast<int16_t>(ClickSample(k) * 32767);
        pcm[2 * n] = v;
        pcm[2 * n + 1] = v;
      }
    }
    PCMCodec::Encode(chunk, encoded);
    encoded.len_ = chunk.len_;
    raop.AcceptFrame(packet_frames);
    double t = HostToSec(mach_absolute_time());
    if (raop.SendChunk(encoded) != AirBeamCore::helper::kOk) {
      fprintf(stderr, "Raop::SendChunk failed\n");
      break;
    }
    if (click) sends.push_back(t);
  }
  raop.Stop();
  return sends;
}
}  // namespace

// Prints one line per click and a RESULT line for one run.
void Report(Mic& mic, const std::string& label,
            const std::vector<double>& sends, double interval,
            double correction) {
  std::vector<double> heard;
  for (size_t i = 0; i < sends.size(); ++i) {
    float peak = 0;
    double raw = mic.OnsetAfter(sends[i], interval - 0.1, peak);
    if (raw < 0) {
      printf("  click %2zu: not heard (peak %.4f)\n", i, peak);
    } else {
      double ms = (raw - correction) * 1000;
      printf("  click %2zu: %7.1f ms (peak %.4f)\n", i, ms, peak);
      heard.push_back(ms);
    }
  }
  std::sort(heard.begin(), heard.end());
  if (heard.empty()) {
    printf("RESULT %s heard=0/%zu\n", label.c_str(), sends.size());
  } else {
    printf("RESULT %s heard=%zu/%zu min=%.1f median=%.1f max=%.1f ms\n",
           label.c_str(), heard.size(), sends.size(), heard.front(),
           heard[heard.size() / 2], heard.back());
  }
  fflush(stdout);
}

int main(int argc, char* argv[]) {
  absl::ParseCommandLine(argc, argv);
  const std::string ip = absl::GetFlag(FLAGS_ip);
  const int clicks = absl::GetFlag(FLAGS_clicks);
  const double interval = absl::GetFlag(FLAGS_interval);
  const std::string output_uid = absl::GetFlag(FLAGS_output_uid);

  // Corrections so a result is send-to-air for RAOP, and only the air gap
  // (about 0.3 ms on a MacBook) for the calibration run.
  const double mic_latency = DeviceLatencySec(DefaultInputDevice(),
                                              kAudioObjectPropertyScopeInput);
  const double out_latency =
      ip.empty() ? DeviceLatencySec(DeviceForUID(output_uid),
                                    kAudioObjectPropertyScopeOutput)
                 : 0;
  printf("Corrections: microphone input %.1f ms, local output %.1f ms\n",
         mic_latency * 1000, out_latency * 1000);

  Mic mic;
  if (!mic.Start()) {
    fprintf(stderr, "Microphone capture failed to start\n");
    return 1;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(500));

  if (ip.empty()) {
    auto sends = SendLocal(output_uid, clicks, interval);
    std::this_thread::sleep_for(std::chrono::duration<double>(interval));
    Report(mic, "local", sends, interval, mic_latency + out_latency);
  } else {
    for (const std::string& value : absl::GetFlag(FLAGS_latency)) {
      const bool override = value != "auto";
      int frames = 0;
      if (override && !absl::SimpleAtoi(value, &frames)) {
        fprintf(stderr, "Bad --latency value: %s\n", value.c_str());
        continue;
      }
      printf("== latency %d frames (%.1f ms)\n", frames,
             frames * 1000.0 / kOutRate);
      const int packet_frames =
          std::clamp(absl::GetFlag(FLAGS_packet_frames), 1,
                     static_cast<int>(kPCMChunkLength));
      printf("Packet: %d frames (%.1f ms). An app's sound waits up to this "
             "long before its packet is sent.\n",
             packet_frames, packet_frames * 1000.0 / kOutRate);
      auto sends = SendRaop(ip, absl::GetFlag(FLAGS_port), override, frames,
                            absl::GetFlag(FLAGS_volume), clicks, interval,
                            packet_frames);
      // Let the last click play out before analysing it.
      std::this_thread::sleep_for(std::chrono::duration<double>(interval));
      Report(mic, "latency=" + value, sends, interval, mic_latency);
    }
  }
  mic.Stop();
  return 0;
}
