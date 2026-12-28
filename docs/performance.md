# Audio and runtime comparison

The comparison starts at [feeab542](https://github.com/orvia-audio/orvia/commit/feeab542fa125b28b8c32c6605b77ba10fd8d2cf). The port uses Blood 0.0.25. The processor comparison used [aefc72f](https://github.com/orvia-audio/orvia/commit/aefc72faa56b1be46d9858c90baba32a2cfc00da), which still reported 0.1.6. The startup, streaming, upgrade and executable size checks used [794a3fe](https://github.com/orvia-audio/orvia/commit/794a3fe30d5a8cc0f78cb034bc9d3eb4a9b75255), packaged as 0.1.7-snapshot.1. The processor code is identical in the two builds. Each pair used release builds on the same host with the same input and model data. Changes are relative to the base, before rounding.

- On this hardware the noise filters stayed within 0.000004 of full scale compared with the base. Processing time varied by host and filter. WebRTC was faster on all three. Windows DeepFilterNet3 had a higher median and a longer tail.
- The virtual Linux route used less CPU and delivered test pulses about 15 ms earlier. Memory use rose with the waveform visible. Disconnected Windows and macOS engines reported status sooner but used more CPU while retrying.

## Did the audio change?

All 28 cases per platform passed. Eight cases on each host produced identical numerical samples. The largest difference in any sample was below 0.000004 of full scale. The three noise suppressors use floating-point operations that can round differently across targets.

| Host | Cases | Exact PCM | Largest PCM error | Lowest PCM SNR (dB) | Largest meter error | Lowest meter SNR (dB) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 28 | 8 | 3.786e-6 | 115.88 | 3.022e-6 | 119.65 |
| macOS | 28 | 8 | 2.852e-6 | 118.26 | 2.417e-6 | 121.74 |
| Linux | 28 | 8 | 3.800e-6 | 115.92 | 3.024e-6 | 119.72 |

[All output errors](measurements/signals.csv) include every sample and five meter values per block, without time alignment or normalization. SNR here compares base signal energy with squared error. An empty SNR means zero error. The largest PCM error on each machine occurred with RNNoise during the split-channel case.

- Each case covers 14 seconds of 48 kHz stereo audio. The five [input hashes](measurements/inputs.csv) cover the keyboard and air conditioner recordings, separate recordings in each channel, a sequence switching between mirrored and independent channels with dropouts, and silence.
- The matrix includes mono averaging, low cut, compression, dry and limited suppression, and changing parameters during playback. For stereo and split inputs, each build also had to write the same PCM bytes with meters off and on.
- Paired checks require zero numerical difference for suppression off, the dry DeepFilterNet3 path and silence. Other comparisons require a maximum absolute error of at most 0.00001 and at least 100 dB SNR when the error is nonzero. Output length, meter count and finite values are checked.
- Independent [synthetic checkpoints](../mix/compatibility_tests.blood) and [stream tests](../mix/stream_tests.blood) cover transitions, quiet passages, clipping, input sanitization and history. The transport test exercises queues independently of the filters.

### Listening samples

The [second check](measurements/listening.csv) reprocesses the decoded original FLAC files on Windows and Linux. It compares against the delay-compensated [listening samples](samples/README.md) using fixed offsets. Noise reduction compares energy from 1 to 2 seconds. These numbers use the published input files, which have already been quantized. The tables above compare the two processors directly.

| Filter | Offset at 48 kHz | Keyboard reduction | Air conditioner reduction |
| --- | ---: | ---: | ---: |
| DeepFilterNet3 | 1,440 frames (30 ms) | 30.46 dB | 46.64 dB |
| RNNoise | 480 frames (10 ms) | 38.88 dB | 50.42 dB |
| WebRTC | 330 frames (6.875 ms) | 23.15 dB | 17.68 dB |

Both hosts matched the base reductions within 0.01 dB. The automatic checks allow 0.1 dB and require at least 28 dB SNR relative to the corresponding published example. These offsets exclude device buffering.

## Processing time

Microseconds per 10 ms block, with two different input channels and meters off. Lower is faster. Each cell is the median of the per-process p50 or p99. The [individual timings](measurements/blocks.csv) also cover mirrored inputs and active meters. These figures measure computation inside the processor. A sound server's buffering and the filter delay are separate costs.

| Platform | Machine | Rounds per build and case |
| --- | --- | ---: |
| Windows 11 x64 26H2 | Core i9-14900F, logical CPU 4, Clang 21.1.8 | 20 |
| macOS 27.3.1 arm64 | M1 Pro, unpinned, Apple Clang 21.0.0 | 10 |
| Ubuntu 24.04.5 x64 in WSL2 | Core i9-14900F, logical CPU 4 in the VM, Clang 20.1.2 | 10 |

### Windows

| Processing | Base p50 | Blood p50 | Change | Base p99 | Blood p99 | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Off | 0.300 | 0.200 | -33.3% | 0.400 | 0.300 | -25.0% |
| Off + tone | 3.700 | 3.400 | -8.1% | 4.450 | 3.800 | -14.6% |
| DeepFilterNet3 | 229.050 | 242.850 | +6.0% | 503.100 | 812.750 | +61.5% |
| RNNoise | 63.750 | 60.900 | -4.5% | 95.050 | 99.600 | +4.8% |
| WebRTC | 37.500 | 19.950 | -46.8% | 55.000 | 29.050 | -47.2% |

### macOS

| Processing | Base p50 | Blood p50 | Change | Base p99 | Blood p99 | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Off | 0.209 | 0.125 | -40.2% | 0.250 | 0.167 | -33.2% |
| Off + tone | 3.333 | 3.292 | -1.2% | 3.459 | 3.438 | -0.6% |
| DeepFilterNet3 | 1906.812 | 634.313 | -66.7% | 1976.979 | 663.813 | -66.4% |
| RNNoise | 81.625 | 65.500 | -19.8% | 92.979 | 76.792 | -17.4% |
| WebRTC | 36.250 | 24.167 | -33.3% | 39.501 | 25.917 | -34.4% |

### Linux

| Processing | Base p50 | Blood p50 | Change | Base p99 | Blood p99 | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Off | 0.222 | 0.145 | -34.8% | 0.252 | 0.161 | -36.0% |
| Off + tone | 2.735 | 2.770 | +1.3% | 3.155 | 3.220 | +2.0% |
| DeepFilterNet3 | 171.916 | 172.782 | +0.5% | 305.329 | 345.939 | +13.3% |
| RNNoise | 56.185 | 54.377 | -3.2% | 96.141 | 108.934 | +13.3% |
| WebRTC | 31.158 | 16.209 | -48.0% | 60.249 | 37.009 | -38.6% |

The paired Windows timings reflect normal desktop scheduling on one logical CPU. Measurements below one microsecond approach the clock resolution. Results varied more from round to round on Windows than on the Mac. For example, median per-round p99 changed from 503.1 to 812.75 µs on Windows with independent channels and DeepFilterNet3. The median of the 20 *paired* percentage changes was +15.3%, with the candidate faster in 9 rounds. Neither statistic guarantees real-time delivery. In an earlier development run both processors had individual p99 readings above 10 ms.

With meters on and independent channels, median processing time for DeepFilterNet3 changed by +3.3% on Windows and −66.7% on macOS. The same Linux configuration changed by −0.3%. The macOS metered bypass also cost more, rising from 1.15 to 1.35 µs with tone controls off and from 4.23 to 4.60 µs with them on. The highest individual p99 among these 20 workload combinations was 1.73 → 3.17 ms on Windows, 2.04 → 0.68 ms on macOS and 0.51 → 0.52 ms on Linux.

## Streaming through a virtual microphone

The installed Linux engine ran in Ubuntu 24.04.5 with PipeWire 1.0.5, on a Core i9-14900F under WSL2. The container had five CPUs and 6 GiB available. Both builds used the same isolated graph. Four pairs per configuration alternated execution order. The [40 runs](measurements/linux-route.csv) all delivered a finite signal to the receiver. Every engine reported zero missing and dropped frames. These are the application's counters, which cannot rule out a dropout elsewhere in the chain.

**Delay with suppression off fell from 69.63 to 54.98 ms** (−14.65 ms, −21.0%). The ranges were 63.60–75.58 and 52.42–57.54 ms respectively. A single 48 kHz capture recorded the test microphone on one channel and the virtual microphone on the other. The [route benchmark](../bench/route.py) compares matching onsets above 0.1 full scale for 14 bursts of 440 Hz per run. Each median pools 56 onsets. The port uses 5 ms PulseAudio requests and a 20 ms playback target. A different sound server, device or graph can change the delay.

### Background engine

The filters processed the keyboard recording. The off case used the pulse train. CPU measures process time during seconds 2–12 of a 14-second clip, where 100% means one logical CPU. Memory is in MiB at the end of the interval. PSS divides shared pages among processes, while RSS counts each resident page in full. Each column reports the median across four runs. PSS decreased even though RSS increased for every background mode.

| Filter | Base CPU | Blood CPU | Change | Base PSS | Blood PSS | Base RSS | Blood RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Off | 6.45% | 3.85% | -40.3% | 5.15 | 4.75 | 8.18 | 10.54 |
| DeepFilterNet3 | 9.20% | 6.30% | -31.5% | 11.15 | 10.16 | 14.25 | 16.03 |
| RNNoise | 9.00% | 5.40% | -40.0% | 5.86 | 4.83 | 9.05 | 10.60 |
| WebRTC | 6.75% | 3.55% | -47.4% | 5.83 | 4.85 | 8.89 | 10.75 |

### With the waveform visible

The same graph ran DeepFilterNet3 with the mixer open in an active 830 × 610 window. Each run checked for a waveform observer and nonempty peak data. The process totals exclude the sound server, test programs and display server. Combined values use the median of per-run sums. The port used less CPU, but the combined PSS grew by 21.33 MiB. Xvfb, Openbox and software Vulkan rendering make these poor predictors of a hardware GPU's cost.

| Process | Base CPU | Blood CPU | Change | Base PSS | Blood PSS | Base RSS | Blood RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Engine | 11.95% | 9.04% | -24.3% | 11.11 | 9.72 | 14.30 | 16.12 |
| Mixer | 34.68% | 24.18% | -30.3% | 129.04 | 151.78 | 151.56 | 181.31 |
| Combined | 46.62% | 33.22% | -28.7% | 140.14 | 161.48 | 165.88 | 197.35 |

### Changing controls during playback

A separate [continuous test](measurements/control-changes.csv) supplied a 440 Hz sine wave at 0.12 full scale on the left and 880 Hz at 0.22 on the right. Each engine ran ten cycles of eight configurations, spending four seconds on each. The order was stereo bypass, half gain with monitoring, mono with monitoring, DeepFilterNet3, RNNoise, WebRTC, mute and 150% gain. Waveform and spectrum observers alternated. This was a functionality check with the two builds run sequentially.

Each engine delivered 15,379,200 stereo frames to a recording client and reported zero missing and dropped frames at all 80 checks. At each check the most recent 100 ms had finite samples in range. Mono produced identical channels and mute produced silence. With suppression off the test checked channel amplitudes from RMS times √2 and measured both frequencies on each channel by projecting onto sine and cosine waves. It allowed 0.006 absolute amplitude error in stereo and at most 0.008 at the opposite frequency. Mono required 0.06 at 440 Hz and 0.11 at 880 Hz within 0.008.

The base held eight open file descriptors at every check. The port used 16 without monitoring and 24 with it. That count returned to 16 after each cycle. The port uses separate PulseAudio connections for each stream.

## Starting the engine with missing devices

A new, isolated user directory selected two deliberately nonexistent devices on every launch. One pair warmed the caches. Ten more pairs alternated launch order. Readiness is the time from starting the engine to the first readable status report. UI startup and a working audio route have different latency. The tray may still initialize after the report. To keep that cost visible, the startup data separates the first two seconds after the report from the following ten with an active observer.

Memory is the final working set on Windows and resident size on macOS. CPU is total process CPU time divided by total wall time across the measured intervals, expressed as a share of one logical CPU. These counters are coarse (about 16 ms on the Windows machine and 10 ms for macOS `ps`). Small changes deserve caution.

| Host | Ready, ms | CPU time over first 2 s after report, ms | Next 10 s CPU | Resident, MiB |
| --- | ---: | ---: | ---: | ---: |
| [Windows](measurements/windows-start.csv) | 53.72 → 32.00 | 15.63 → 7.81 | 0.51% → 0.72% | 13.14 → 12.59 |
| [macOS](measurements/macos-start.csv) | 128.78 → 80.62 | 40 → 80 | 0.53% → 0.75% | 42.33 → 40.84 |

Each cell shows base → Blood. Times and memory are medians. Windows private memory changed from 2.07 to 4.48 MiB. Both engines reported disconnected devices sooner after the port. The running cost rose by about 0.2 percentage points of one logical CPU on each host. The port skips a full Windows property scan when the OS confirms a cable is absent. If the endpoint is present or the query is inconclusive it still enumerates and classifies the endpoints.

## Executable size

On-disk MiB of the [release executables](measurements/executables.csv) including the built-in models. The hashes identify the raw binaries before any extra app signing. The two files form a pair. Totals exclude drivers, shared libraries, notices and installer compression. The macOS numbers are for Apple silicon.

| Host | Base engine | Blood engine | Base mixer | Blood mixer | Base total | Blood total | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 8.95 | 6.20 | 20.75 | 7.51 | 29.70 | 13.70 | -53.9% |
| macOS | 9.28 | 6.31 | 16.79 | 7.88 | 26.07 | 14.18 | -45.6% |
| Linux | 13.05 | 5.90 | 36.88 | 14.17 | 49.93 | 20.06 | -59.8% |

## Desktop compatibility

The original test suite ran 102 passing tests on Windows. Its display fixture was excluded from the unit run. The new suite groups related scenarios differently, so test counts alone cannot establish compatibility.

| Area | What was checked | Where |
| --- | --- | --- |
| Processor | All three noise filters, gain, low cut, compressor, mono, channel separation and filter history | Paired outputs on all three platforms and [DSP tests](../mix/compatibility_tests.blood) |
| Audio transport | Device callbacks from 1 to 32 channels, stale data, underruns, stalled playback, queue wrap and 1,920,000 concurrent frames in order | [Native test](../tests/transport.c) on all three platforms, with memory and undefined behavior checks on Linux and a thread sanitizer on macOS |
| Routing | Installed virtual microphone, 440 Hz input, separate receiver-side monitor signal, live controls, default source change, recovery after device removal and termination with a stopped sound server | [PipeWire integration](../installer/linux/test-route.py) |
| Recording | Standalone window, recording and playback, silent retake, cancellation, preserving the previous WAV and reading older files | [Linux application](../installer/linux/test-route.py) and [file checks](../mixer/file_tests.blood) |
| Setup | Two-phrase adjustment, audition of the proposed filter, restoration of the previous mix, tone previews on the receiver sample and applying the recommendation | Linux application and [guide tests](../mix/guide_tests.blood) |
| Existing profiles | Duplicate launch, separate observer files, damaged and older settings, bounded logs and orderly shutdown | [Launch test](../tests/launch.py) on Windows, Apple silicon and Ubuntu |
| Interface | Live waveform and spectrum, pointer and keyboard changes, tray registration and panel restart, localized captions and state transitions | [Linux tray](../installer/linux/test-tray.py), PipeWire integration and [84 English and Japanese fixtures](../tests/ui/snapshots) |

The fixtures cover the original 78 states and six new captures for engine version and restart states. They use new baselines for the Blood renderer. Typography, icons and line rendering differ from the previous UI.

The [resampling check](../installer/linux/test-route.py) ran both versions with a 44.1 kHz mono generator and PipeWire graph. A receiver requested 48 kHz mono from the virtual microphone. Both versions identified the 440 Hz tone in the spectrum and reproduced a peak amplitude of 7,997 (rounded) from an input of 8,000 in signed 16-bit units. The sound server handled the rate conversion.

In a separate PipeWire test a 750 Hz tone played through the selected input while the headphones, microphone and both ends of the virtual cable were removed and restored in turn. The signal returned to the selected headphones, including when the microphone came back in mono. The test also attempted to select the default speaker as the virtual output. Every sample recorded on the speaker during the test was zero.

Running the 0.1.6 mixer with the 0.1.7-snapshot.1 engine and then reversing the combination preserved the waveform and correctly blocked automatic adjustment. Choosing **Preferences → Restart** loaded the matching engine and restored room capture. The settings file stayed byte-identical. This was a separate exercise of the actual Linux binaries.

Windows checks included enumeration of eight endpoints, 200 alternating probes of active and absent IDs, MSI extraction, and launch of its payload. No supported Windows virtual cable was connected.

[The Intel Mac package test](https://github.com/orvia-audio/orvia/actions/runs/52279839161/job/161678017709) installed two temporary BlackHole devices, injected a 440 Hz signal into the 16-channel device and recorded the 2-channel receiver. Changing gain from 100% to 50% changed the measured amplitude from 0.24991 to 0.12497. The test reported a ratio of 0.5000 and removed both drivers. It used no physical input.

The hosted Apple silicon job in that run could not acquire a runner. The ARM archive from that run matched its published SHA-256 digest. The disk image with SHA-256 `1ce194977525b0607a9d7baf0718b6e9eca6602c440e24d80ab770cac595a20d` was tested separately on an M1 Pro. Both executables passed architecture, minimum OS and ad hoc signing checks. The packaged launch, duplicate activation, profile migration and shutdown tests passed. A local build forcing the macOS 13 synchronization fallback passed on that Mac as well. A physical macOS 13 installation is still untested. Virtual routes and offline PCM comparisons do not measure hardware microphone latency.

## Reproduce the checks

Follow the [platform setup](testing.md). The candidate-only check needs FFmpeg, the model files in this tree and the committed clips. It does not need the earlier application.

```sh
blood --frozen build measure.main --opt 3 -o target/measure
python3 bench/compare.py target/measure --verify --rounds 0
```

For timings, omit `--rounds 0` and supply the desired repeat count. For a paired test, add `--reference` pointing to a separate executable that implements the [measurement protocol](../bench/main.blood). The stock desktop and engine binaries do not implement that interface. The reference used a temporary example linked to the unmodified processor in the base checkout. The [executable hashes](measurements/measure.csv) identify both measurement builds on each host. Only the candidate adapter is included here. To construct the same reference, use the following contract.

1. Accept input path, output path, case and optional `unmetered`. Start one fresh processor per file. Read little-endian, interleaved stereo float32 at 48 kHz, in blocks of 480 frames. Use the default settings with separate channels, gain 100%, low cut off, compression 1 and suppression limit 100 dB.
2. Select the filter by the first part of the case. `off` disables suppression. `average` mixes channels to mono, `tone` enables 165% gain, 90 Hz low cut and ratio 3, and `limit` or `dry` sets the DeepFilterNet3 limit to 12 or 0 dB. In `ramp` switch every 100 blocks starting at block 0 between (175%, 130 Hz, 4, 12 dB) and (80%, off, 1, 100 dB).
3. Time just the base processor's `process_with_levels` or `process_unmetered` call on each block. Exclude control changes, initialization, input generation, file I/O and serialization. Save every output block, including warm-up. For metered runs append `.meters` to the output path for a second float32 file with output peak, before and after peaks, then before and after power per block.
4. Discard the first 100 block times. Sort the remaining 1,300 and print elements 650 and 1,287 using zero-based indexing, in nanoseconds. The [comparison script](../bench/compare.py) alternates execution order on each round. The output comparisons include warm-up blocks.

```sh
python3 bench/compare.py target/measure --reference "$BASE_MEASURE" --verify --rounds 10 --output results.json
```

Use `--rounds 20 --pin 4` on the Windows test machine. The Linux run used `--rounds 10 --pin 4`. The macOS run used `--inputs` with the two Windows-decoded raw files. The audio hashes in the result must match between hosts. On an isolated Ubuntu desktop with the packaged PipeWire configuration installed, use the two engine paths and keep each mixer beside its matching engine.

```sh
xvfb-run -a dbus-run-session -- python3 bench/route.py "$BASE_ENGINE" /usr/bin/orvia-engine --rounds 4 --output hidden.json
xvfb-run -a dbus-run-session -- python3 bench/route.py "$BASE_ENGINE" /usr/bin/orvia-engine --rounds 4 --mixer --modes deepfilternet3 --output visible.json
```

For the disconnected-engine results, use PowerShell 7.4+ with `./bench/engine.ps1 -Reference $BaseEngine -Candidate $CandidateEngine` on Windows, or `python3 bench/engine-macos.py "$BASE_ENGINE" "$CANDIDATE_ENGINE" --output startup.json` on macOS. These runs never need an active microphone. The Windows script reads working set and private bytes from the process. The macOS script reads RSS in KiB.
