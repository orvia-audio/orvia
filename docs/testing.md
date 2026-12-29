# Build and verify Orvia

The workspace uses [Blood 0.0.25](https://github.com/anomalyco/blood/releases/tag/v0.0.25). Prepare Python 3.9 or newer, Git, a C23 compiler with `#embed` support and the platform dependencies below. Run commands from the repository root. [tools/prepare.py](../tools/prepare.py) checks SHA-256 before unpacking the compiler and native libraries. Keep `orvia` and `orvia-engine` in the same directory. The mixer starts its sibling automatically.

## Windows 11 x64

Install the Visual Studio 2022 C++ tools, Windows SDK, Clang 20 or later and .NET SDK. Use an x64 Developer PowerShell with the compiler and redistributable paths set.

```powershell
python tools/prepare.py --compiler
$env:PATH = "$PWD\target\blood\bin;$PWD\target\tools;$env:PATH"
$env:BLOOD_TOOLCHAIN_AUTO = '0'
$env:BLOOD_CPU = 'generic'
blood pkg fetch
dotnet tool install wix --version 4.0.6 --tool-path target/tools
./installer/test-product-version.ps1
./installer/build.ps1
./target/release/orvia.exe
```

The standard MSI works with installed virtual audio cables. It does not install a driver. The [Windows workflow](../.github/workflows/windows.yml) also builds a separate lab package. Windows Installer resumes an active engine after an upgrade or repair.

## macOS

Use an Apple silicon build host with recent Xcode Command Line Tools and a macOS 26 or newer SDK. The build host produces both macOS 13+ images. The second packaging command below is for Intel Macs.

```sh
python3 tools/prepare.py --compiler
export PATH="$PWD/target/blood:$PATH"
export BLOOD_TOOLCHAIN_AUTO=0 BLOOD_CPU=generic MACOSX_DEPLOYMENT_TARGET=14.4
blood pkg fetch
bash installer/desktop.sh arm64
bash installer/desktop.sh x86_64
bash installer/macos/test-package.sh dist/*-aarch64.dmg
```

The unmodified compiler runtime expects macOS 14.4. [compile.py](../installer/compile.py) links release IR for 13.0 and redirects four synchronization calls to [wait.c](../installer/macos/wait.c). The wrapper selects system functions on 14.4+ and a condition variable implementation on earlier releases. Exercise that path on a newer host with `python3 installer/compile.py arm64 --test-fallback` and `python3 tests/launch.py target/fallback/arm64/orvia`.

The app is ad-hoc signed. If Gatekeeper blocks first launch, review the app in **System Settings → Privacy & Security**.

Orvia uses the current Core Audio buffer size. The build removes one shared buffer size write from the verified miniaudio header and keeps its read of the device period. It fails if the pinned source no longer contains exactly one matching write. The Windows build uses the upstream header unchanged.

### Isolating audio interruptions

The [driver test](../installer/macos/test-route.py) runs only on disposable GitHub-hosted Macs. It verifies and temporarily loads BlackHole 16ch and 2ch. The [probe](../installer/macos/tone.c) addresses those devices by UID at 48 kHz and never changes a system default. It keeps the default buffer periods, records them and checks that they remain unchanged. Compare them with the engine's actual callback lengths before simulating a failure.

1. With Orvia stopped, native Core Audio callbacks generate and record a 440 Hz tone on each loop. A gap here occurred outside the engine. Both direct loops must pass before the route test starts. After an interrupted control the probe requires two clean controls in a row, covering the duration of both gain tests. A second interruption ends the preflight. CI removes the drivers and requests one fresh Mac. The replacement job must pass the preflight and both gains on the same uploaded disk image.
2. The probe stops generating on 2ch, keeps feeding 16ch and records both devices. The packaged engine routes 16ch to 2ch at full and half gain. Each take has one warm-up second and four two-second windows. Both channels at both ends must pass every window within 6 Hz of 440 Hz, within 5% of the expected amplitude and with less than 1 ms of continuous near-silence. A gap crossing a window boundary counts. The half-to-full level ratio must be between 0.45 and 0.55.
3. A source gap or discontinuous sample clock can invalidate a take. The probe logs all attempts and allows at most two repeats per gain. A receiver gap with a clean reference and continuous clock fails immediately. If the signal fails or all three takes are interrupted, the controller stops the engine and repeats the direct control on the same open devices. This last recording is diagnostic only. The original failure stands. Once the engine starts, no outcome can trigger a fresh host. Both drivers are removed and their absence is checked on exit.

The Intel image always gets a native launch test on Intel, including when its direct control fails. After two interruptions before engine startup, [the fallback job](../.github/workflows/desktop.yml) uses a different host pool. It verifies Rosetta translation on Apple silicon and runs the same x86_64 package, with unchanged device periods and signal checks. A translated pass verifies that package's routing on the replacement host. It cannot establish native Intel timing. The Apple silicon image runs natively in all cases.

The packaging job builds the two probe binaries once with both architectures. Every route job downloads the same `macOS-route-probes` artifact. This keeps the probe native even when the Intel app runs under Rosetta and avoids starting a compiler on the measurement host. Before it opens the devices, [a replay test](../installer/macos/test-tone.c) feeds valid and interrupted 512-frame buffers to the probe, including a one-channel gap across two windows. During each recording a separate 10 ms sleep in the probe measures scheduling delays outside the engine. It cannot invalidate a take.

The fixture sets `ORVIA_AUDIO_TRACE=1` on the engine. At shutdown it reports whether the last deadline request succeeded. Each endpoint reports callback lengths, the longest callback interval, observed worker progress, stereo near-silence after startup and the individual missing and dropped counts. Device teardown is excluded. Times use the host monotonic clock in milliseconds. Worker progress is sampled at device callbacks, so a long gap between callbacks also limits what can be inferred about the worker. The trace contains no device names or recorded samples. Use it with the [comparison results](performance.md#follow-up-measurements) to distinguish an input interruption, an empty queue and a gap downstream of playback.

### Building on an Intel Mac

The pinned compiler for macOS runs on Apple silicon. CI uses the same compiler version on Linux to produce self-contained LLVM IR and native sources for both targets. From a fresh Ubuntu checkout with Python, Git and Clang 20 installed, run the following commands.

```sh
python3 tools/prepare.py --compiler --miniaudio
export BLOOD_CC=clang-20
export PATH="$PWD/target/blood:$PATH"
export BLOOD_TOOLCHAIN_AUTO=0 BLOOD_CPU=generic MACOSX_DEPLOYMENT_TARGET=14.4
blood pkg fetch
python3 installer/compile.py arm64 --emit-ir
python3 installer/compile.py x86_64 --emit-ir
tar -czf apple-ir.tar.gz -C target apple-ir
```

Copy your archive to a checkout of the same commit on the Mac. Link and sign with the local SDK. Use a fresh archive after any source or dependency change.

```sh
mkdir -p target
tar -xzf apple-ir.tar.gz -C target
bash installer/desktop.sh x86_64 --from-ir
bash installer/desktop.sh arm64 --from-ir
bash installer/macos/test-package.sh dist/*-x86_64.dmg
```

## Ubuntu 24.04 amd64

Install the packages listed in the Linux job of the [desktop workflow](../.github/workflows/desktop.yml). The GPU package needs headers in a system include directory. Use a clean build environment or check for conflicting WebGPU headers before installing them. The binary links the pinned library from the workspace. Use `installer/desktop.sh` for the desktop build. [compile.py](../installer/compile.py) replaces the half-float unpack function in a temporary copy of the UI shader so software Vulkan devices without that operation can render the mixer.

```sh
python3 tools/prepare.py --compiler --wgpu
sudo install -d /usr/local/include/webgpu
sudo install -m644 target/wgpu/include/webgpu/*.h /usr/local/include/webgpu/
export PATH="$PWD/target/blood:$PATH"
export BLOOD_TOOLCHAIN_AUTO=0 BLOOD_CPU=generic
. installer/linux/environment.sh
blood pkg fetch
bash installer/desktop.sh
target/release/orvia
```

Packages are written to `dist/`. Quit Orvia from the tray or menu bar before replacing or removing the macOS or Linux app. On Ubuntu, install the DEB and sign out and back in to load its PipeWire configuration.

## Audio routing checks

Run the [workspace checks](../CONTRIBUTING.md#checks). The native transport test uses simulated device callbacks, so it opens no audio devices. On Windows use `clang` and omit `-pthread -lm`. On Linux use `clang-20` if the default Clang predates C23.

```sh
clang -std=c23 -Wall -Wextra -Werror -O2 tests/transport.c -pthread -lm -o target/transport
target/transport
blood --frozen build measure.main --opt 3 -o target/measure
target/measure mono-input
python3 bench/compare.py target/measure --verify --rounds 0
```

The transport test runs all 144 pairs of twelve input and output periods from 128 to 4,096 frames. Two starting phases on both the processed and monitor paths give 576 cases. It also simulates two minutes with the output clock 100 ppm faster or slower on three pairs and tests individual callback delays. On the 2,880-frame pair it delays capture or playback by 40 ms at every millisecond of phase. A separate test checks that two pending capture bursts retain all fresh frames even when the first one expires. These checks cover startup, continuous playback and the engine's missing and dropped frame counters. The [larger delay sweep](performance.md#late-device-callbacks) also covers schedules that still lose audio.

The processor still works in 480-frame blocks. A device period longer than two blocks can leave too little audio for the next callback, or fill the queue before playback begins. The engine accounts for the first capture burst and may start partway through a playback buffer. A pair of large periods can span more than 100 ms. In this case, the playback queue can retain up to 200 ms while both ends are delivering data. If either end stalls for over 100 ms, the engine drops frames older than 100 ms. Independent stall tests check both directions. Each queue has space for an extra 100 ms burst so a pending read can expire old samples before losing fresh ones. For capture periods above 1,440 frames the initial fill target can increase by up to 30 ms. A restart uses the shorter target.

Each live route owns a processing thread and joins it before closing the devices. If the supervisor is taking a display snapshot, the worker can keep the last controls and skip a display update. An incomplete spectrum window restarts after a missed update.

On macOS the worker requests a latency-critical activity and [time-constrained scheduling](https://developer.apple.com/library/archive/documentation/Darwin/Conceptual/KernelProgramming/scheduler/scheduler.html) while processing. It asks for 1 ms of CPU time within 2 ms per 10 ms block and tries an interactive QoS override if the request fails. It leaves this mode before rebuilding the filter or stopping. With capture and playback periods at most 960 frames, the processed route reserves up to 60 ms for scheduling delays. The target leaves room for both devices in the 100 ms startup budget. Direct monitoring keeps its shorter target. The macOS transport test holds the worker for 50 ms while both devices deliver 512 frames on schedule and checks 64 playback offsets.

The last check needs FFmpeg. It verifies fixed filter delays against the [listening samples](samples/README.md) and checks noise reduction on their decoded inputs. Use `stereo-input` for two independent channels, `mirrored-input` for a shared signal, `bypass` for suppression off, `quiet-low-cut` or `quiet-compressor` for quiet blocks, and `calibration` for guided adjustment. Live cases report median and p99 processing time in nanoseconds per 10 ms block after warm-up. See the [measurement report](performance.md) for the paired tests.

`python3 tests/launch.py path/to/orvia` starts both executables in a temporary profile. The test checks duplicate launches, engine requests, damaged settings, old preferences and log retention. On Linux it also uses xdotool to restart the engine. After installing the DEB, run the end-to-end audio test in a clean Linux session with `xvfb-run -a dbus-run-session -- python3 installer/linux/test-route.py`. It starts a separate PipeWire server and supplies its own audio. Add `--resample` for a shorter run with a 44.1 kHz sound server and mono input feeding a 48 kHz receiver. The test removes and restores the selected microphone, headphones, recording endpoint and output during playback. It checks that the monitor recovers and that a separate default speaker stays silent.

Under **Mixer → Tone → Auto setup**, start recording and stay quiet for two seconds. Tap your desk once to include its vibration if needed. Select **Continue to reading** and read the numbers at your usual distance. During capture, the engine bypasses low cut and compression and sets gain to 100%. The selected noise filter stays active if enabled. Listen to **Current** and **Recommended** on the same receiver recording, then choose **Apply settings** to save all three controls.

Under **Mixer → DeepFilterNet3**, choose **Auto adjust**. Stay quiet for the room sample. When the numbers appear, say a few words at your usual distance. Each take ends after the sound returns near room level for 1.5 seconds. Repeat at the next prompt. For the final reading it temporarily auditions the suggested limit, records the receiving endpoint, restores the saved limit and plays what the virtual microphone received. Choose **Apply** to keep the suggestion.

The suggestion aims for 9 dB of room noise reduction while keeping the first 150 ms of each phrase within 6 dB of the original in active 50 ms windows. The session holds the audition in a temporary WAV.

The headphone monitor listens to the receiving side of the selected virtual cable. If matching is ambiguous, set **Devices → Virtual microphone recording endpoint**.

Open **Mic test**, choose the same virtual microphone as your receiving app, and select your headphones. Click **Record** and start speaking when the numbers appear. You can stop speaking at any number or use your own words. Click the same button to play the recording. Choose **Retake** to replace it.

To test an older installation, run the newer mixer with `--mic-test`. This opens the recorder and shows the running engine version. The latest take is saved as `mic-test/recording.wav` in Orvia's user data directory. To compare across updates, copy that file before retaking.

1. Select a physical input and a virtual output. Record from both devices while moving gain from 100% to 0% and back. Only the virtual recording should change.
2. Switch between Off and the three filters. Check that the mixer keeps its history and that the headphones follow the processed output.
3. Unplug and reconnect the input, output and headphones in turn. The engine should recover the selected route without sending audio to a fallback speaker.

On Windows, Secure Boot can stay enabled with the signed virtual cables. **VAC Lite** is licensed for private home use unrelated to income generation. A dedicated Elgato Wave Link playback channel can also feed a recording mix. The optional [Windows lab driver](../driver/README.md) has separate signing requirements.

On macOS, drag Orvia from the DMG to Applications. Grant microphone access on first use and choose **BlackHole 2ch** as the virtual output in Orvia and as the input in the receiving app. On Ubuntu, choose **Orvia Output** in the mixer and **Orvia Microphone** in the receiver. The Linux integration test records a known tone through that route in an isolated PipeWire session. Open **Preferences → Audio engine → Open log file** to read connection errors in your text editor. Each line includes the timestamp, severity and event.
