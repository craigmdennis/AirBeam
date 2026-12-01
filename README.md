# AirBeam

<img src="./resources/AirBeam.png" width="160" height="160" alt="AirBeam icon">

AirBeam makes a HomePod usable as a Mac speaker for games, video calls, and anything else where sound has to keep up with the screen.

## Why AirBeam exists

A Mac can already send its sound to a HomePod over AirPlay. AirPlay holds about two seconds of audio in a buffer before the HomePod plays it, so that several speakers in a home stay in step with each other. For music, nobody notices. For a game, a gunshot arrives two seconds after the muzzle flash, and the HomePod is unusable.

AirBeam adds a separate speaker to the Mac's Sound settings for each HomePod on the network. Sound sent to that speaker goes to the HomePod over the older AirPlay 1 protocol, which lets the sender choose the playout delay. AirBeam asks for the shortest delay the HomePod plays without dropping audio, and sends the audio in smaller packets than AirPlay normally uses.

## Install

<img width="640" height="400" alt="AirBeam 0 2 0 (Finder) 2026-12-01 at 12 10 31@2x" src="https://github.com/user-attachments/assets/07ca1f07-3df2-4e64-8ce8-f36c0f67c2fd" />

You need:

- A Mac with Apple silicon (M1 or later). Intel Macs are not supported.
- macOS 13 or later. Only macOS 26 is tested.
- A HomePod or HomePod mini on the same network as the Mac.

Steps:

1. Download the `.dmg` file of the latest version from the [releases page](https://github.com/craigmdennis/AirBeam/releases).
2. Open the downloaded file. Drag **AirBeam** into the **Applications** folder.
4. Open **AirBeam** from the Applications folder. If macOS asks whether to open an app downloaded from the internet, click **Open**.
5. Click **Install**. When macOS asks for your Mac password, enter it.
6. Open **Control Center**, click the arrow next to **Sound**, and choose your HomePod's name followed by **(Low Latency)**, for example **Living Room (Low Latency)**.

<img width="440" height="271" alt="AirBeam (AirBeam) 2026-12-01 at 12 11 03@2x" src="https://github.com/user-attachments/assets/616ef541-167d-4c4c-95e0-047f87b2ddf3" />

The entry without "(Low Latency)" is macOS's own AirPlay output, with the two-second delay.

The AirBeam app is needed only to install and uninstall. The low-latency speakers stay available after the app is closed and after the Mac restarts. The Mac's volume slider sets the HomePod's volume.

### Uninstall

<img width="440" height="271" alt="AirBeam (AirBeam) 2026-12-01 at 12 10 54@2x" src="https://github.com/user-attachments/assets/3335f00f-1569-48f5-a81d-1bce39646bac" />

Open **AirBeam**, click **Uninstall…**, and confirm. When macOS asks for your Mac password, enter it.

### If a HomePod does not appear

- Wait a few seconds after installing. AirBeam finds HomePods on the network as they announce themselves.
- Check that the Mac and the HomePod are on the same network.
- Restart the Mac.

Only HomePods appear. Other AirPlay speakers, such as an Apple TV or a Sonos speaker, are left out on purpose. Each HomePod in a stereo pair appears as its own speaker.

## Results

The delay was measured from the moment a sound is played to the moment the HomePod's sound reaches the Mac's microphone. A test tool plays a short click at a fixed interval and timestamps the click and the recording with the same clock. A calibration run through the Mac's own speakers measures the error of the method at under 1 ms.

Test setup: HomePod mini (1st generation, software 26.6) on Wi-Fi, and a MacBook Pro (M1) on wired Ethernet.

| Path | Median delay |
|---|---|
| macOS AirPlay output | about 2 seconds ([Shairport Sync documentation](https://github.com/mikebrady/shairport-sync)) |
| AirBeam audio sender with its original settings | 280 ms |
| AirBeam audio sender, current settings | 103 ms |
| An app playing through **Living Room (Low Latency)** | 108 ms, 120 of 120 clicks played over two minutes |

The last row is the delay a game sees, apart from the game's own audio buffer, which is typically 5 to 12 ms.

No click played sooner than about 70 ms after it was sent, however early AirBeam asked for it. The HomePod mini drops audio that arrives less than about 90 ms before its play time, and the network adds 3 to 12 ms. A delay near 30 ms is out of reach on this HomePod over AirPlay 1.

[docs/latency.md](docs/latency.md) holds every measurement table and the commands to repeat them.

## Known issues

- **The first sound after silence can be lost.** AirBeam connects to the HomePod when sound starts, which takes a moment. A sound played in that moment does not reach the HomePod.
- **The delay settles over the first 20 seconds.** It starts about 4 ms lower than its settled value while the HomePod synchronises its clock.
- **Settings are measured on one model.** The playout settings come from a HomePod mini (1st generation). Other HomePod models are untested and may need different values.
- **Apple silicon only.** The release build contains no Intel code.

## How it works

AirBeam has three parts:

- **The driver** (`AirBeamASP.driver`) is a Core Audio plug-in built with [libASPL](https://github.com/gavv/libASPL). macOS loads it into its audio service, `coreaudiod`. The driver browses Bonjour for AirPlay receivers, keeps the HomePods, and adds one output device per HomePod. It places each buffer Core Audio hands it at that buffer's position on the device clock, so every frame's timestamp matches the moment the app played it.
- **The audio sender** (`source/AirBeamCore/raop`) streams uncompressed audio to the HomePod over RAOP, the AirPlay 1 protocol. It sends a playout latency of -145 ms in its sync packets, which asks the HomePod to play earlier than its own schedule. It also sends 88 frames (2 ms) per packet, where AirPlay senders normally send 352 frames (8 ms).
- **The app** (`AirBeam.app`) copies the driver into `/Library/Audio/Plug-Ins/HAL` and restarts `coreaudiod`.

macOS loads a Core Audio plug-in only when it carries a Developer ID signature and Apple's notarization. The release build has both.

## Build from source

Requirements: Xcode command line tools, CMake 3.22 or later, and Ninja.

```shell
git clone https://github.com/craigmdennis/AirBeam.git
cd AirBeam
cmake -S . -B build -G Ninja
cmake --build build --target AirBeam
open build/source/AirBeam/AirBeam.app
```

An unsigned driver installs but macOS does not load it. To build a signed and notarized disk image, store notary credentials once, then run the release script:

```shell
xcrun notarytool store-credentials <profile> --apple-id <apple-id> --team-id <team-id>
SIGN_IDENTITY="Developer ID Application: <name> (<team-id>)" NOTARY_PROFILE=<profile> scripts/release.sh
```

The script writes `dist/AirBeam-<version>.dmg`.

### Diagnostic tools

- **AirBeamDoctor** lists the AirPlay receivers on the network and streams a test file to the chosen one: `bash ./run_airbeam_doctor.sh`.
- **AirBeamLatency** measures the delay with the Mac's microphone. Its usage is in [docs/latency.md](docs/latency.md).

When the macOS firewall is on, both tools need a Developer ID signature. Without one, the firewall blocks the timing requests that the HomePod sends back, and the HomePod refuses the stream after about 30 seconds.

## Differences from upstream

This repository is a fork of [ChenKS12138/AirBeam](https://github.com/ChenKS12138/AirBeam). The driver, the app, and the audio sender come from upstream. The fork changes them as follows.

### Delay

| | Upstream | This fork |
|---|---|---|
| Playout latency in sync packets | the HomePod's own value, 1886 frames (42.8 ms) | -145 ms, which asks the HomePod to play earlier |
| Frames per packet | 352 (8 ms) | 88 (2 ms) |
| RTP timestamps | numbered by frame count from the moment the stream starts | aligned to the sample time Core Audio gives each buffer |
| Measured delay | 280 ms from the audio sender | 108 ms from an app playing a sound |

Core Audio's first write of a stream starts 31 to 37 ms after the device clock starts. Numbered by frame count, the timestamps shifted by that gap. Before the alignment, measured streams settled at delays from 171 to 529 ms.

### Reliability

- **No exit on network errors.** Upstream calls `exit(-1)` on a network error. The driver runs inside `coreaudiod`, so the exit stops all audio on the Mac. The fork returns the error and stops the stream.
- **No blocking in the audio thread.** Upstream writes to its buffer with a blocking call from Core Audio's real-time thread, which freezes all Mac audio when the buffer is full. The fork drops audio instead.
- **No crash on Macs with two addresses.** Upstream frees the Bonjour address context in a callback that runs once per address. A receiver that advertises two addresses then makes the driver read freed memory.
- **Correct sync timestamps.** Upstream converts RTP timestamps to NTP time with incorrect arithmetic. The fork corrects it, with unit tests.
- **Audio after a pause.** The buffer between Core Audio and the audio sender reopens each time a stream starts.

### Installation

- **Signed and notarized release.** The upstream README states that its pre-built release has problems. A locally built, unsigned driver does not load on macOS 26. The fork's release is signed with a Developer ID and notarized, and `scripts/release.sh` builds it.
- **Restart of the audio service.** After install and uninstall, the app restarts `coreaudiod` with `pkill`, run as root. System Integrity Protection blocks `launchctl kickstart` for `coreaudiod`. `killall` does not work either, because the app's privileged tool keeps the logged-in user as the real user ID, and `killall` then matches only that user's processes.

### Device list

- **HomePods only.** Upstream adds a device for every AirPlay 1 receiver, including Apple TVs, Sonos speakers, and Macs. The fork reads the model from each receiver's Bonjour record and keeps HomePods.
- **Readable names.** Upstream shows the raw Bonjour name, such as `AABBCCDDEEFF@Living\032Room`. The fork shows `Living Room (Low Latency)`.

### Measurement

- **AirBeamLatency** measures the delay with the Mac's microphone. Upstream has no measurement tool.
- [docs/latency.md](docs/latency.md) holds every measurement.

### Unchanged

- The first sound after silence can be lost, as listed under [Known issues](#known-issues).
- The About panel (**AirBeam → About AirBeam**) links to the upstream author's Buy Me a Coffee page, next to links to this repository and to upstream.

## Credits

AirBeam is a fork of [ChenKS12138/AirBeam](https://github.com/ChenKS12138/AirBeam), which created the driver, the app, and the audio sender.

- [gavv/libASPL](https://github.com/gavv/libASPL) for building Core Audio plug-ins.
- [LinusU/rust-raop-player](https://github.com/LinusU/rust-raop-player) as a reference for the RAOP protocol.
