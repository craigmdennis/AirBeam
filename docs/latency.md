# HomePod mini latency measurements

Measured 2026-11-30 with `AirBeamLatency` (`source/AirBeamLatency/main.cc`).

## Setup

- Sender: MacBook Pro (M1), wired Ethernet.
- Receiver: HomePod mini (1st generation, `AudioAccessory5,1`), HomePod software 26.6, on Wi-Fi. Round-trip time 3 to 12 ms, standard deviation 2 ms.
- Microphone: the MacBook Pro's built-in microphone.

## Method

`AirBeamLatency` streams silence over RAOP with a 3 ms, 3 kHz click at a fixed interval. It timestamps each click's packet at `Raop::SendChunk` and records the microphone, both with `mach_absolute_time`. A detector tuned to 3 kHz finds each click's onset. The tool subtracts the microphone input latency that Core Audio reports (30.0 ms for the built-in microphone).

The calibration run (no `--ip`) plays the click through the built-in speakers and subtracts their reported output latency (16.0 ms). It measures 0.1 ms, so the method error is under 1 ms. The result excludes the air gap between HomePod and Mac, about 2.9 ms per metre.

## Results

Send-to-sound delay against the playout latency sent in RAOP sync packets:

| Sync packet latency | Clicks played | Median delay |
|---|---|---|
| Receiver's `Audio-Latency` (1886 frames, 42.8 ms) | 20 of 20 | 225 to 274 ms, varies by session |
| -110 ms (-4851) | 30 of 30 | 119 ms |
| -115 ms (-5071) | 30 of 30 | 120 ms |
| -120 ms (-5292) | 30 of 30 | 113 ms |
| -130 ms (-5733) | 29 of 30 | 101 ms |
| -140 ms (-6174) | 26 of 30 | 94 ms |
| -150 ms (-6615) | 15 of 30 | 88 ms |
| -170 ms (-7497) | 3 of 30 | none reliable |

The HomePod mini adds about 180 to 230 ms to the latency the sync packets request. About 100 ms of that is a deadline: a packet that arrives later than about 80 to 100 ms before its play time is dropped. No click played sooner than about 70 ms after it was sent. A send-to-sound delay of 30 ms is not reachable on this HomePod over AirPlay 1.

### Packet size

RAOP senders put 352 frames (8 ms) in each packet. The HomePod mini also plays 176, 88 and 44-frame packets correctly. A smaller packet is sent sooner after its first frame, so it reaches the HomePod's deadline earlier. The playout latency can then go further negative before drops start:

| Packet size | Most negative latency with no drops | Median delay there |
|---|---|---|
| 352 frames (8 ms) | -120 ms, 30 of 30 | 113 ms |
| 176 frames (4 ms) | -140 ms, 30 of 30 | 104 ms |
| 88 frames (2 ms) | -150 ms, 40 of 40 | 99 ms |
| 44 frames (1 ms) | -150 ms, 40 of 40 | 98 ms |

`AirBeamASP.driver` uses 88-frame packets (`kPacketFrames`) and -6394 frames, -145 ms (`kPlayoutLatencyFrames`), both in `source/AirBeamASP/driver.cc`. That leaves 15 ms of margin before the first drops at -160 ms.

### Final comparison

Same session, 30 clicks each:

| Configuration | Clicks played | Median send-to-sound | Plus packet wait |
|---|---|---|---|
| Original: receiver's `Audio-Latency`, 352-frame packets | 30 of 30 | 280 ms | about 288 ms |
| New: -145 ms, 88-frame packets | 30 of 30 | 103 ms | about 105 ms |

End-to-end delay for an app through `AirBeamASP.driver` also includes the app's Core Audio buffer, typically 5 to 12 ms.

### Through the installed driver

A Developer ID signed and notarized `AirBeamASP.driver` loads in `coreaudiod` on macOS 26. The calibration mode of `AirBeamLatency`, pointed at the AirBeam device with `--output_uid`, schedules each click through Core Audio and times it to the HomePod's output.

The driver gives the FIFO's frames consecutive RTP timestamps from the moment IO starts, so a frame's position in the FIFO must equal its device sample time. Core Audio's first write of each stream starts after sample 0: the driver logged 1360 to 1620 frames (31 to 37 ms) of gap per stream. The driver fills each gap with silence and drops repeated frames (`DeviceTimeline` in `source/AirBeamCore/raop/timeline.h`). Without that alignment, the delay differed between streams, from 171 to 529 ms.

Results with the alignment, 88-frame packets and -145 ms playout latency:

| Run | Clicks played | Median | Range |
|---|---|---|---|
| Three streams of 12 clicks | 36 of 36 after each stream's first click | 105 to 110 ms | 104 to 110 ms |
| One stream of 120 clicks, two minutes | 120 of 120 | 108 ms | 104 to 109 ms |

The delay rises by about 4 ms over the first 20 seconds of a stream, while the HomePod synchronises its clock, then holds steady. The first click of a stream that starts with the click is lost while the driver connects to the HomePod.

Each stream logs one line when it stops:

```
log stream --info --predicate 'eventMessage CONTAINS "AirBeam stream"'
```

## Firewall

With the macOS application firewall on, an ad-hoc-signed `AirBeamLatency` or `AirBeamDoctor` never receives the HomePod's NTP timing requests. SETUP then fails with `500 Internal Server Error` after about 32 seconds. Signing the binary with a Developer ID certificate fixes it:

```
codesign --force --sign "Developer ID Application: <name> (<team>)" build/source/AirBeamLatency/AirBeamLatency
```

`AirBeamASP.driver` runs inside `coreaudiod`, which the firewall allows as built-in signed software.

## Reproduce

```
cmake --build build --target AirBeamLatency
build/source/AirBeamLatency/AirBeamLatency --clicks 5 --interval 1
build/source/AirBeamLatency/AirBeamLatency --ip <homepod-ip> --clicks 30 --interval 1 --latency=-6394 --packet_frames 88
```

The first command after the build is the calibration run. Keep `--interval` above the longest expected delay, or a click is matched to the wrong send.
