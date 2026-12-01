// Copyright (c) 2025 ChenKS12138

#include "aspl/Driver.hpp"

#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreAudio/CoreAudio.h>
#include <os/log.h>
#include <arpa/inet.h>
#include <fmt/core.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "aspl/ControlRequestHandler.hpp"
#include "aspl/Device.hpp"
#include "aspl/IORequestHandler.hpp"
#include "aspl/Plugin.hpp"
#include "helper/errcode.h"
#include "helper/logger.h"
#include "macos/bonjour_browse.h"
#include "macos/volume_observer.h"
#include "raop/codec.h"
#include "raop/fifo.h"
#include "raop/raop.h"
#include "raop/timeline.h"

namespace {

using namespace AirBeamCore::raop;
using namespace AirBeamCore::helper;
using namespace AirBeamCore::macos;

constexpr UInt32 SampleRate = 44100;
constexpr UInt32 ChannelCount = 2;

// 64 KB ≈ 370 ms of 44.1 kHz stereo 16-bit PCM (~176 KB/s). Enough to ride
// through a typical Wi-Fi retransmit burst while keeping the latency-drift
// ceiling low; cuts worst-case backlog ~4× vs the prior 256 KB setting.
const size_t kFiFOCapacity = 64 * 1024;

// Audio frames per RTP packet. RAOP senders use 352 (8 ms). A smaller packet
// is sent sooner after its first frame, so it waits less in the Mac and meets
// the HomePod's arrival deadline with a more negative playout latency.
constexpr uint64_t kPacketFrames = 88;  // 2 ms

// Playout latency sent in RAOP sync packets, in 44.1 kHz frames. Negative
// asks the HomePod to play earlier than its own Audio-Latency schedule.
// Measured acoustically with AirBeamLatency on a HomePod mini (1st gen,
// software 26.6), Mac on Ethernet, HomePod on Wi-Fi, 88-frame packets:
//   receiver's Audio-Latency (1886), 352-frame packets: ~225-274 ms
//   -6394 (-145 ms): ~103 ms send-to-sound, 40/40 clicks played
//   -6615 (-150 ms): ~99 ms, 40/40;  -7056 (-160 ms): 26/30
// Below about -155 ms packets arrive after the HomePod's deadline and are
// dropped. ponytail: one value for every HomePod model; other models and
// worse Wi-Fi may need a less negative value, so re-measure before changing.
constexpr int64_t kPlayoutLatencyFrames = -6394;

class RaopHandler : public aspl::ControlRequestHandler,
                    public aspl::IORequestHandler {
 public:
  explicit RaopHandler(aspl::Device& device, const std::string& ip,
                       uint32_t port)
      : raop_(std::make_shared<Raop>(ip, port)),
        fifo_(kFiFOCapacity),
        device_(device) {
    raop_->SetLatencyOverride(kPlayoutLatencyFrames);
    auto volume_control =
        device_.GetVolumeControlByIndex(kAudioObjectPropertyScopeOutput, 0);
    volume_control->SetScalarValue(0.5);
  }

  ~RaopHandler() { StopWorkers(); }

  OSStatus OnStartIO() override {
    ErrCode ret = raop_->Start();
    if (ret != kOk) {
      ABDebugLog("raop_->Start failed, ret=%d", ret);
      // Surface as device-not-ready rather than crashing coreaudiod.
      return kAudioHardwareNotRunningError;
    }
    StartWorkers();
    return kAudioHardwareNoError;
  }

  void OnStopIO() override { StopWorkers(); }

  void OnWriteMixedOutput(const std::shared_ptr<aspl::Stream>& stream,
                          Float64 zeroTimestamp, Float64 timestamp,
                          const void* buff, UInt32 buffBytesSize) override {
    // Real-time audio thread — must never block. Drop on full instead of
    // freezing coreaudiod, which would silence all macOS audio.
    //
    // The consumer gives the FIFO's frames consecutive RTP timestamps from
    // the moment IO started, so FIFO position must equal device sample time.
    // Gaps get silence and repeated samples are dropped; otherwise every
    // later frame plays early or late by the difference.
    constexpr uint64_t kBytesPerFrame = ChannelCount * sizeof(int16_t);
    static const uint8_t kSilence[4096] = {};
    const uint64_t frames = buffBytesSize / kBytesPerFrame;
    auto align = timeline_.Align(timestamp, frames);
    for (uint64_t left = align.silence_frames * kBytesPerFrame; left > 0;) {
      size_t n = left < sizeof(kSilence) ? left : sizeof(kSilence);
      fifo_.TryWrite(kSilence, n);
      left -= n;
    }
    const uint64_t skip = align.skip_frames * kBytesPerFrame;
    fifo_.TryWrite(reinterpret_cast<const uint8_t*>(buff) + skip,
                   buffBytesSize - skip);
  }

 private:
  std::shared_ptr<Raop> raop_;
  ConcurrentByteFIFO fifo_;
  DeviceTimeline timeline_;
  aspl::Device& device_;
  // Declared AFTER raop_ so it destructs FIRST (C++ destroys members in
  // reverse declaration order). Its volume-change callback captures `this`
  // and calls raop_->SetVolume — if the observer outlived raop_, a callback
  // firing during teardown would touch a half-destroyed Raop. The explicit
  // resets in StopWorkers are belt-and-braces against the race where the
  // init thread creates the observer between Stop's first reset and join.
  std::unique_ptr<VolumeObserver> volume_observer_ = nullptr;

  std::atomic<bool> stop_{false};
  std::thread consumer_thread_;
  std::thread volume_init_thread_;

  // Mirrors the Raop class idiom: stop_cv_ + stop_mtx_ + SleepOrStop()
  // gives the volume-init thread a CV-based interruptible sleep instead
  // of a 100ms sleep_for poll, cutting shutdown latency to near-zero.
  std::mutex stop_mtx_;
  std::condition_variable stop_cv_;

  // Returns true if the timeout elapsed normally, false if Stop was
  // requested (caller's loop should exit). Safe under spurious wakeups
  // and when stop_ is already set before the wait begins — the predicate
  // is checked synchronously by wait_for.
  bool SleepOrStop(std::chrono::milliseconds duration) {
    std::unique_lock<std::mutex> lock(stop_mtx_);
    return !stop_cv_.wait_for(lock, duration,
                              [this]() { return stop_.load(); });
  }

  void StartWorkers() {
    if (consumer_thread_.joinable()) return;
    stop_.store(false);
    // StopWorkers stopped the FIFO on the previous StopIO. Without this,
    // every StartIO after the first pause streamed silence.
    fifo_.Reset();
    timeline_.Reset();

    consumer_thread_ = std::thread([this]() {
      while (!stop_.load()) {
        RtpAudioPacketChunk chunk, encoded;
        size_t read_cnt = fifo_.Read(chunk.data_, kPacketFrames * 4);
        if (read_cnt == 0) {
          if (stop_.load()) return;
          continue;
        }
        chunk.len_ = read_cnt;
        PCMCodec::Encode(chunk, encoded);
        encoded.len_ = chunk.len_;
        raop_->AcceptFrame(kPacketFrames);
        if (raop_->SendChunk(encoded) != kOk) {
          // Network/peer dropped. Stop the worker; do not exit coreaudiod.
          return;
        }
      }
    });

    volume_init_thread_ = std::thread([this]() {
      auto device_uid = device_.GetDeviceUID();
      AudioObjectID output_device_id = 0;
      while (!stop_.load()) {
        OSStatus status = VolumeObserver::FindAudioDeviceByUID(
            device_uid, output_device_id);
        if (status == noErr) break;
        if (status == kAudioHardwareUnknownPropertyError) {
          if (!SleepOrStop(std::chrono::milliseconds(100))) return;
          continue;
        }
        return;
      }
      if (stop_.load()) return;
      raop_->SetVolume(50);
      volume_observer_ = std::make_unique<VolumeObserver>(
          output_device_id, [this](Float32 volume) {
            uint8_t volume_percent = volume * 100;
            raop_->SetVolume(volume_percent);
          });
    });
  }

  void StopWorkers() {
    if (stop_.exchange(true)) return;
    // First reset: stops any currently-registered listener from invoking the
    // callback into raop_ from a CoreAudio thread while we tear down.
    volume_observer_.reset();
    fifo_.Stop();
    raop_->Stop();
    // Wake the volume_init_thread out of any SleepOrStop wait.
    stop_cv_.notify_all();
    if (consumer_thread_.joinable()) consumer_thread_.join();
    if (volume_init_thread_.joinable()) volume_init_thread_.join();
    // Second reset closes the race window: volume_init may have read
    // stop_==false, then we set stop_=true and reset (no-op, still nullptr),
    // then volume_init created the observer just before its loop exited.
    // The first reset never saw it. Now that the thread is joined, this
    // reset definitely runs after any possible assignment.
    volume_observer_.reset();
    // One line per stream, visible with
    //   log stream --info --predicate 'eventMessage CONTAINS "AirBeam stream"'
    // FIFO drops mean the sender fell behind; silence and skipped frames
    // mean Core Audio's writes had gaps or repeats.
    os_log_info(OS_LOG_DEFAULT,
                "AirBeam stream stopped: fifo drop bytes=%{public}llu, "
                "silence frames=%{public}llu, skipped frames=%{public}llu",
                static_cast<unsigned long long>(fifo_.GetDropCount()),
                static_cast<unsigned long long>(timeline_.SilenceTotal()),
                static_cast<unsigned long long>(timeline_.SkipTotal()));
  }
};

class DriverHelper {
 protected:
  struct DeviceInfo {
    std::shared_ptr<aspl::Device> device_;
    BonjourBrowse::ServiceInfo service_info_;
  };

 public:
  DriverHelper()
      : context_(std::make_shared<aspl::Context>()),
        plugin_(std::make_shared<aspl::Plugin>(context_)),
        driver_(std::make_shared<aspl::Driver>(context_, plugin_)),
        devices_mapping_() {
    static const std::string kServiceType = "_raop._tcp";
    using namespace std::placeholders;
    ABDebugLog("DriverHelper startBrowse %s", kServiceType.c_str());
    browse_.startBrowse(
        kServiceType,
        std::bind(&DriverHelper::HandleBrowseCallback, this, _1, _2));
  }

  std::shared_ptr<aspl::Driver> GetDriver() { return driver_; }

 private:
  void HandleBrowseCallback(BonjourBrowse::EventType event_type,
                            const BonjourBrowse::ServiceInfo& service_info) {
    using namespace std::chrono;

    std::lock_guard<std::mutex> guard(device_mapping_mutex_);

    if (event_type == BonjourBrowse::EventType::kServiceOnline) {
      ABDebugLog("service online %s %s %s %lu", service_info.fullname.c_str(),
                 service_info.name.c_str(), service_info.ip.c_str(),
                 service_info.port);

      // Filter out non-HomePod RAOP receivers (Apple TVs, AirPort Expresses,
      // third-party RAOP devices). HomePods advertise the model via the TXT
      // record's "am" entry — e.g. "AudioAccessory1,1" or "AudioAccessory5,1".
      // Comparison is case-sensitive (DNS-SD TXT values are stored verbatim;
      // Apple uses the documented "AudioAccessory" prefix). Receivers with no
      // "am" field at all are also excluded.
      auto am_it = service_info.txt.find("am");
      const std::string kHomePodModelPrefix = "AudioAccessory";
      if (am_it == service_info.txt.end() ||
          am_it->second.compare(0, kHomePodModelPrefix.size(),
                                kHomePodModelPrefix) != 0) {
        ABDebugLog("Ignoring non-HomePod RAOP service: %s am=%s",
                   service_info.fullname.c_str(),
                   am_it == service_info.txt.end() ? "(missing)"
                                                   : am_it->second.c_str());
        return;
      }

      auto it = devices_mapping_.find(service_info.fullname);
      if (it != devices_mapping_.end()) {
        if (it->second.service_info_ == service_info) {
          ABDebugLog("device already exists %s", service_info.fullname.c_str());
          return;
        }
        ABDebugLog("device exists service changed %s",
                   service_info.fullname.c_str());
        RemoveDevice(it->second.service_info_);
      }

      AddDevice(service_info);
      ABDebugLog("device %s added", service_info.fullname.c_str());
      return;
    }

    if (event_type == BonjourBrowse::EventType::kServiceOffline) {
      ABDebugLog("kServiceOffline %s", service_info.fullname.c_str());
      RemoveDevice(service_info);
      ABDebugLog("device %s removed", service_info.fullname.c_str());
      return;
    }
  }

  void AddDevice(const BonjourBrowse::ServiceInfo& service_info) {
    aspl::DeviceParameters deviceParams;
    // macOS lists its own AirPlay output under the plain HomePod name, so
    // the suffix tells the two apart in Sound settings.
    deviceParams.Name = service_info.name + " (Low Latency)";
    deviceParams.SampleRate = SampleRate;
    deviceParams.ChannelCount = ChannelCount;
    deviceParams.EnableMixing = true;

    auto device = std::make_shared<aspl::Device>(context_, deviceParams);
    device->AddStreamWithControlsAsync(aspl::Direction::Output);
    auto raop_handler = std::make_shared<RaopHandler>(*device, service_info.ip,
                                                      service_info.port);

    device->SetControlHandler(raop_handler);
    device->SetIOHandler(raop_handler);
    plugin_->AddDevice(device);
    devices_mapping_[service_info.fullname] = {device, service_info};
  }

  void RemoveDevice(const BonjourBrowse::ServiceInfo& service_info) {
    // Silent no-op if the service was never registered — e.g. a non-HomePod
    // RAOP receiver filtered at AddDevice time goes offline, or an offline
    // event arrives without a prior online event.
    auto it = devices_mapping_.find(service_info.fullname);
    if (it == devices_mapping_.end()) {
      return;
    }
    plugin_->RemoveDevice(it->second.device_);
    devices_mapping_.erase(it);
  }

 private:
  std::shared_ptr<aspl::Context> context_;
  std::shared_ptr<aspl::Plugin> plugin_;
  std::shared_ptr<aspl::Driver> driver_;
  std::map<std::string, DeviceInfo> devices_mapping_;
  std::mutex device_mapping_mutex_;
  BonjourBrowse browse_;
};

std::shared_ptr<aspl::Driver> CreateRaopDriver() {
  static DriverHelper helper;
  return helper.GetDriver();
}

}  // namespace

extern "C" void* AirBeamASPEntryPoint(CFAllocatorRef allocator,
                                      CFUUIDRef typeUUID) {
  if (!CFEqual(typeUUID, kAudioServerPlugInTypeUUID)) {
    return nullptr;
  }

  static std::shared_ptr<aspl::Driver> driver = CreateRaopDriver();

  return driver->GetReference();
}
