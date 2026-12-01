# AirBeam

<img src="./resources/AirBeam.png" width="160" height="160" alt="AirBeam icon">

AirBeam makes a HomePod usable as a Mac speaker for games, video calls, and anything else where sound has to keep up with the screen.

## Why AirBeam exists

A Mac can already send its sound to a HomePod over AirPlay. AirPlay holds about two seconds of audio in a buffer before the HomePod plays it, so that several speakers in a home stay in step with each other. For music, nobody notices. For a game, a gunshot arrives two seconds after the muzzle flash, and the HomePod is unusable.

AirBeam adds a separate speaker to the Mac's Sound settings for each HomePod on the network. Sound sent to that speaker goes to the HomePod over the older AirPlay 1 protocol, which lets the sender choose the playout delay. AirBeam asks for the shortest delay the HomePod plays without dropping audio, and sends the audio in smaller packets than AirPlay normally uses.

## Install

You need:

- A Mac with Apple silicon (M1 or later). Intel Macs are not supported.
- macOS 13 or later. Only macOS 26 is tested.
- A HomePod or HomePod mini on the same network as the Mac.

No release is published yet. Until one is, build the disk image as described in [Build from source](#build-from-source), then follow these steps from step 2.

Steps:

1. Download `AirBeam-0.1.0.dmg` from the [latest release](https://github.com/craigmdennis/AirBeam/releases/latest).
2. Open the downloaded file. Drag **AirBeam** into the **Applications** folder.
3. Open **AirBeam** from the Applications folder. If macOS asks whether to open an app downloaded from the internet, click **Open**.
4. Click **Install**. When macOS asks for your Mac password, enter it.
5. Open **Control Center**, click the arrow next to **Sound**, and choose your HomePod's name followed by **(Low Latency)**, for example **Living Room (Low Latency)**.

The entry without "(Low Latency)" is macOS's own AirPlay output, with the two-second delay.

The AirBeam app is needed only to install and uninstall. The low-latency speakers stay available after the app is closed and after the Mac restarts. The Mac's volume slider sets the HomePod's volume.

### Uninstall

Open **AirBeam** and click **Uninstall**. When macOS asks for your Mac password, enter it.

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

## Credits

AirBeam is a fork of [ChenKS12138/AirBeam](https://github.com/ChenKS12138/AirBeam), which created the driver, the app, and the audio sender.

- [gavv/libASPL](https://github.com/gavv/libASPL) for building Core Audio plug-ins.
- [LinusU/rust-raop-player](https://github.com/LinusU/rust-raop-player) as a reference for the RAOP protocol.
