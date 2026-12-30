# Audio and runtime comparison

The comparison starts at [feeab542](https://github.com/orvia-audio/orvia/commit/feeab542fa125b28b8c32c6605b77ba10fd8d2cf). The port uses Blood 0.0.25. The processor comparison used [aefc72f](https://github.com/orvia-audio/orvia/commit/aefc72faa56b1be46d9858c90baba32a2cfc00da), which still reported 0.1.6. Streaming, macOS startup and non-Windows sizes use [b6a304e](https://github.com/orvia-audio/orvia/commit/b6a304eaa62e5b740c8d74a1a6a9639b0ba7fe00). Windows startup and sizes use [747b396](https://github.com/orvia-audio/orvia/commit/747b396a8c59dd4b532853d70bb6f4be1072c4b3), with the performance counter change. Both packages report 0.1.7-snapshot.1. The processor code is unchanged across these builds. The main package measurements predate the [late callback adjustments](#late-device-callbacks). We [repeated the Linux streaming measurements](#streaming-after-the-queue-changes) with the revised queue. Each comparison used release binaries, the same host, input and model data. Changes are relative to the base, before rounding.

We extracted the standard Windows [base](https://github.com/orvia-audio/orvia/actions/runs/45235760248) and [PR](https://github.com/orvia-audio/orvia/actions/runs/52303161421) MSI files. We used the Ubuntu [base](https://github.com/orvia-audio/orvia/actions/runs/45235760123) and [PR](https://github.com/orvia-audio/orvia/actions/runs/52294811272) packages on the same isolated graph. macOS timings use native Apple silicon builds. The [first round](https://github.com/orvia-audio/orvia/blob/b6a304eaa62e5b740c8d74a1a6a9639b0ba7fe00/docs/performance.md) used local builds of [794a3fe](https://github.com/orvia-audio/orvia/commit/794a3fe30d5a8cc0f78cb034bc9d3eb4a9b75255). We repeated the mixed-version upgrade test with the packaged builds. The [second Windows round](https://github.com/orvia-audio/orvia/blob/747b396a8c59dd4b532853d70bb6f4be1072c4b3/docs/performance.md) used the package before the Windows clock change. We measured Windows again after the change.

- On this hardware the noise filters stayed within 0.000004 of full scale compared with the base. Processing time varied by host and filter. WebRTC was faster on all three. Windows DeepFilterNet3 initially had a higher median and a longer tail. The [follow-up measurements](#follow-up-measurements) cover the subsequent optimization and macOS audio fixes.
- The virtual Linux route used less CPU and delivered test pulses about 15 ms earlier. Memory use rose with the waveform visible. Disconnected Windows and macOS engines reported status sooner. The Mac used more CPU while retrying. The direction varied across Windows runs.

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

### Consistency across paired rounds

For each pair, we compared the two p50 values from that round. The table shows the median of these percentage changes and how often the port was faster. The processing tables above compare the separate medians of the two builds. A few unusually fast or slow rounds can affect the two statistics differently.

| Stereo, meters off | Windows | macOS | Linux |
| --- | ---: | ---: | ---: |
| DeepFilterNet3 | +3.2% · 6/20 | −66.7% · 10/10 | +1.3% · 2/10 |
| RNNoise | −1.3% · 12/20 | −19.8% · 10/10 | −3.8% · 10/10 |
| WebRTC | −48.0% · 20/20 | −33.3% · 10/10 | −46.9% · 10/10 |

WebRTC reduced median block time in all 40 pairs. The smaller changes in RNNoise on Windows and DeepFilterNet3 on Linux were less consistent.

The paired Windows timings reflect normal desktop scheduling on one logical CPU. Measurements below one microsecond approach the clock resolution. Results varied more from round to round on Windows than on the Mac. For example, median per-round p99 changed from 503.1 to 812.75 µs on Windows with independent channels and DeepFilterNet3. The median of the 20 *paired* percentage changes was +15.3%, with the candidate faster in 9 rounds. Neither statistic guarantees real-time delivery. In an earlier development run both processors had individual p99 readings above 10 ms.

With meters on and independent channels, median processing time for DeepFilterNet3 changed by +3.3% on Windows and −66.7% on macOS. The same Linux configuration changed by −0.3%. The macOS metered bypass also cost more, rising from 1.15 to 1.35 µs with tone controls off and from 4.23 to 4.60 µs with them on. The highest individual p99 among these 20 workload combinations was 1.73 → 3.17 ms on Windows, 2.04 → 0.68 ms on macOS and 0.51 → 0.52 ms on Linux.

## Streaming through a virtual microphone

The installed Linux engine ran in Ubuntu 24.04.5 with PipeWire 1.0.5, on a Core i9-14900F under WSL2. The container had five CPUs and 6 GiB available. Both builds used the same isolated graph. Four pairs per configuration alternated execution order. The [40 runs](measurements/linux-route.csv) all delivered a finite signal to the receiver. Every engine reported zero missing and dropped frames. These are the application's counters, which cannot rule out a dropout elsewhere in the chain.

**Delay with suppression off fell from 69.65 to 54.17 ms** (−15.48 ms, −22.2%). The ranges were 68.27–75.58 and 52.42–55.00 ms respectively. A single 48 kHz capture recorded the test microphone on one channel and the virtual microphone on the other. The [route benchmark](../tools/bench_route.blood) compares matching onsets above 0.1 full scale for 14 bursts of 440 Hz per run. Each median pools 56 onsets. The port uses 5 ms PulseAudio requests and a 20 ms playback target. A different sound server, device or graph can change the delay.

### Background engine

The filters processed the keyboard recording. The off case used the pulse train. CPU measures process time during seconds 2–12 of a 14-second clip, where 100% means one logical CPU. Memory is in MiB at the end of the interval. PSS divides shared pages among processes, while RSS counts each resident page in full. Each column reports the median across four runs. PSS decreased even though RSS increased for every background mode.

| Filter | Base CPU | Blood CPU | Change | Base PSS | Blood PSS | Base RSS | Blood RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Off | 3.55% | 1.65% | -53.5% | 5.22 | 4.80 | 8.21 | 10.63 |
| DeepFilterNet3 | 5.60% | 3.70% | -33.9% | 10.98 | 10.21 | 14.01 | 16.07 |
| RNNoise | 4.20% | 2.10% | -50.0% | 5.86 | 4.96 | 8.92 | 10.79 |
| WebRTC | 4.15% | 1.90% | -54.2% | 5.80 | 4.94 | 8.82 | 10.86 |

### With the waveform visible

The same graph ran DeepFilterNet3 with the mixer open in an active 830 × 610 window. Each run checked for a waveform observer and nonempty peak data. The process totals exclude the sound server, test programs and display server. Combined values use the median of per-run sums. Combined CPU use fell by 16.0% and combined PSS grew by 1.59 MiB. The first round measured a 28.7% CPU decrease and a 21.33 MiB PSS increase. These runs used Xvfb, Openbox and software Vulkan rendering (Mesa 25.2.8 in the second round). The package builds and environment differed between rounds. The results are poor predictors of a hardware GPU's cost.

| Process | Base CPU | Blood CPU | Change | Base PSS | Blood PSS | Base RSS | Blood RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Engine | 5.95% | 4.00% | -32.8% | 10.93 | 9.74 | 14.11 | 16.12 |
| Mixer | 23.64% | 20.84% | -11.8% | 146.89 | 149.74 | 151.15 | 160.96 |
| Combined | 29.64% | 24.89% | -16.0% | 157.92 | 159.51 | 165.41 | 177.13 |

### Changing controls during playback

A separate [continuous test](measurements/control-changes.csv) supplied a 440 Hz sine wave at 0.12 full scale on the left and 880 Hz at 0.22 on the right. Each engine ran ten cycles of eight configurations, spending four seconds on each. The order was stereo bypass, half gain with monitoring, mono with monitoring, DeepFilterNet3, RNNoise, WebRTC, mute and 150% gain. The test alternated waveform and spectrum observers so that each configuration ran with both. It checked the active suppression method in the engine log and the actual monitoring state. Waveform checks required peaks and no spectrum. Spectrum checks required 72 bands. With suppression off, the strongest peak had to be within 2 Hz of 880 Hz unless muted. Mute required no peak and all 72 band levels at zero. The two builds ran sequentially.

At the last check the recording client had received 15,379,200 stereo frames from the base and 15,384,000 from the port. The difference is one 100 ms read. Each step waited four seconds of wall time and the reader ran during the checks, so the total was not fixed. Both engines reported zero missing and dropped frames at all 80 checks. At each check the most recent 100 ms had finite samples in range. Mono produced identical channels and mute produced silence. With suppression off the test checked channel amplitudes from RMS times √2 and measured both frequencies on each channel by projecting onto sine and cosine waves. It required less than 0.006 absolute amplitude error in stereo and less than 0.008 at the opposite frequency. Mono required 0.06 at 440 Hz and 0.11 at 880 Hz within 0.008.

During the suppression steps we compared the median of the ten final amplitude readings per channel (RMS × √2). The largest difference between builds was 0.00012 of full scale, on the right channel with RNNoise. Both DeepFilterNet3 builds silenced the steady tones. These particular signals test live switching. The speech comparisons above give a more representative measure of noise reduction.

The base held eight open file descriptors at every check. The port used 16 without monitoring and 24 with it. That count returned to 16 after each cycle. The port uses separate PulseAudio connections for each stream.

### Streaming after the queue changes

We repeated the [40 installed runs](measurements/linux-route-recheck.csv) with the same base and the [Linux package from bfc9f7c](https://github.com/orvia-audio/orvia/actions/runs/52310121108/job/161778356161). The DEB's SHA-256 was `9d923ae7b40619e322849569ce87e84c1b30a168e0f5dded4642918bdc060172`. We used a fresh container and the same graph, limits, inputs and alternating order. The delay row pools 56 pulses per build. The other rows use DeepFilterNet3 and the combined values include the visible waveform. Neither engine reported missing or dropped frames. The runs compare each build against the base in the same session. They cannot isolate the cost of the queue adjustment.

| Measure | Base | Blood | Change |
| --- | ---: | ---: | ---: |
| Delay with suppression off (ms) | 71.17 | 54.98 | -22.7% |
| Background engine CPU | 5.85% | 3.75% | -35.9% |
| Engine and mixer CPU | 29.84% | 25.59% | -14.2% |
| Combined PSS (MiB) | 158.31 | 159.50 | +0.8% |
| Combined RSS (MiB) | 165.71 | 177.02 | +6.8% |

## Starting the engine with missing devices

A new, isolated user directory selected two deliberately nonexistent devices on every launch. One pair warmed the caches. Ten more pairs alternated launch order. Readiness is the time from starting the engine to the first readable status report. UI startup and a working audio route have different latency. The tray may still initialize after the report. To keep that cost visible, the startup data separates the first two seconds after the report from the following ten with an active observer.

Memory is the final working set on Windows and resident size on macOS. CPU is total process CPU time divided by total wall time across the measured intervals, expressed as a share of one logical CPU. These counters are coarse (about 16 ms on the Windows machine and 10 ms for macOS `ps`). Small changes deserve caution.

| Host | Ready, ms | CPU time over first 2 s after report, ms | Next 10 s CPU | Resident, MiB |
| --- | ---: | ---: | ---: | ---: |
| [Windows](measurements/windows-start.csv) | 30.19 → 20.12 | 0 → 0 | 0.44% → 0.48% | 13.13 → 12.60 |
| [macOS](measurements/macos-start.csv) | 110.53 → 65.38 | 40 → 90 | 0.35% → 0.53% | 42.34 → 40.98 |

Each cell shows base → Blood. Times and memory are medians. Windows private memory changed from 2.06 to 4.48 MiB. Both engines reported disconnected devices sooner after the port. The running cost rose by about 0.18 percentage points of one logical CPU on the Mac. Windows was quicker to report in all ten pairs in both packaged runs. Windows retry CPU varied across runs, with changes of +0.21, −0.02 and +0.05 percentage points before rounding the table entries. The direction of that small change is uncertain. A zero median for initial CPU time means the process counter did not advance in most samples. The port skips a full Windows property scan when the OS confirms a cable is absent. If the endpoint is present or the query is inconclusive it still enumerates and classifies the endpoints.

## Executable size

On-disk MiB of the [release executables](measurements/executables.csv) including the built-in models. The hashes identify the raw binaries before any extra app signing. The two files form a pair. Totals exclude drivers, shared libraries, notices and installer compression. The macOS numbers are for Apple silicon.

| Host | Base engine | Blood engine | Base mixer | Blood mixer | Base total | Blood total | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 8.94 | 6.19 | 20.73 | 7.51 | 29.67 | 13.71 | -53.8% |
| macOS | 9.28 | 6.31 | 16.79 | 7.88 | 26.07 | 14.18 | -45.6% |
| Linux | 13.07 | 5.90 | 36.88 | 14.17 | 49.94 | 20.07 | -59.8% |

## Desktop compatibility

The original test suite ran 102 passing tests on Windows. Its display fixture was excluded from the unit run. The new suite groups related scenarios differently, so test counts alone cannot establish compatibility.

| Area | What was checked | Where |
| --- | --- | --- |
| Processor | All three noise filters, gain, low cut, compressor, mono, channel separation and filter history | Paired outputs on all three platforms and [DSP tests](../mix/compatibility_tests.blood) |
| Audio transport | Device callbacks from 1 to 32 channels, stale data, underruns, stalled playback, queue wrap and 1,920,000 concurrent frames in order | [Native test](../tests/transport.c) on all three platforms, with memory and undefined behavior checks on Linux and a thread sanitizer on macOS |
| Routing | Installed virtual microphone, 440 Hz input, separate receiver-side monitor signal, live controls, default source change, recovery after device removal and termination with a stopped sound server | [PipeWire integration](../tools/route.blood) |
| Recording | Standalone window, recording and playback, silent retake, cancellation, preserving the previous WAV and reading older files | [Linux application](../tools/route.blood) and [file checks](../mixer/file_tests.blood) |
| Setup | Two-phrase adjustment, audition of the proposed filter, restoration of the previous mix, tone previews on the receiver sample and applying the recommendation | Linux application and [guide tests](../mix/guide_tests.blood) |
| Existing profiles | Duplicate launch, separate observer files, damaged and older settings, bounded logs and orderly shutdown | [Launch test](../tools/launch.blood) on Windows, Apple silicon and Ubuntu |
| Interface | Live waveform and spectrum, pointer and keyboard changes, tray registration and panel restart, localized captions and state transitions | [Linux tray](../tools/panel.blood), PipeWire integration and [84 English and Japanese fixtures](../tests/ui/snapshots) |

The fixtures cover the original 78 states and six new captures for engine version and restart states. They use new baselines for the Blood renderer. Typography, icons and line rendering differ from the previous UI.

The [resampling check](../tools/route.blood) ran both versions with a 44.1 kHz mono generator and PipeWire graph. A receiver requested 48 kHz mono from the virtual microphone. Both versions identified the 440 Hz tone in the spectrum and reproduced a peak amplitude of 7,997 (rounded) from an input of 8,000 in signed 16-bit units. The sound server handled the rate conversion.

In a separate PipeWire test a 750 Hz tone played through the selected input while the headphones, microphone and both ends of the virtual cable were removed and restored in turn. The signal returned to the selected headphones, including when the microphone came back in mono. The test also attempted to select the default speaker as the virtual output. Every sample recorded on the speaker during the test was zero.

Running the 0.1.6 mixer with the 0.1.7-snapshot.1 engine and then reversing the combination preserved the waveform and correctly blocked automatic adjustment. Choosing **Preferences → Restart** loaded the matching engine and restored room capture. The settings file stayed byte-identical. Both Linux engines released their lock at shutdown. With the external observer still present, 0.1.6 left the last status file on disk. The new engine removed it. The mixer checks report freshness and the engine lock separately.

The [queue tests](../tests/transport.c) use a virtual clock to drive the capture and playback callbacks independently. The initial implementation could run out of audio at startup for a 2,048-frame microphone feeding 128-frame playback. It could also fill the queue in the opposite direction. The revised code starts within a buffer where necessary and accounts for the time since the last input burst. With oversized periods the queue may retain up to 200 ms of audio while both ends are active. The stalled-device deadline is still 100 ms. Each live output allocates 75 KiB more queue storage than in the first round.

The committed test covers 576 combinations of periods, phases and monitoring, plus six two-minute simulations with 100 ppm clock offsets. A separate Windows sweep used 25 periods from 64 through 4,096 frames at three phases for both paths. All 3,750 twelve-second simulations and 726 two-minute drift simulations passed. A simulated 15.625 ms Windows timer tick caused missing or dropped frames in 176 of 1,875 five-second cases. Repeating the same cases with the [performance counter conversion](../platform/audio.c) reduced this to zero. The original tick source advanced in 15 or 16 ms jumps on this Windows host. The Windows queue test now feeds consecutive millisecond steps through the actual counter conversion. The sweep tests simulated callbacks. It does not measure a physical cable.

### Late device callbacks

The [scheduling sweep](measurements/callback-delays.csv) compares the port at [6c4a2a2](https://github.com/orvia-audio/orvia/commit/6c4a2a223052f215ffbef13c4642b07a21a59d89) with the [revised queue](https://github.com/orvia-audio/orvia/commit/05a1ce2abb87efe9ecfdbadada0be8b3e216f363). It isolates callback timing from computation. A 4,096-frame input and output with a playback offset of 204 frames lost nine frames after a single 5 ms capture delay. A separate 1,920-frame pair discarded 193 frames on a 25 ms late playback callback, even while both endpoints were active. Both cases are now covered by [regression tests](../tests/transport.c).

- Playback can fit a short block within the existing ±0.3% clock adjustment. A larger shortage still reports missing frames. Large active periods now have three blocks of scheduling slack for aging queued audio. Both the 100 ms cutoff for an inactive device and the 200 ms maximum remain.
- The worker can hold an incomplete 480-frame block. When the original fill goal already exceeds 100 ms, the first capture burst ends in a partial block and the output requests at most 960 frames, the goal increases by one 10 ms block. Direct monitoring and ordinary short periods keep their original targets.
- Each side used 384, 480, 960, 1,024, 1,920, 2,048, 2,400, 2,880, 3,072, 3,360, 3,840 or 4,096 frames. Playback started at one through eight eighths of its period. The first callback on one side at or after one second was late by 5 through 40 ms in 5 ms increments, always less than its period. Subsequent callbacks stayed on the original schedule. Capture preceded playback on ties. The processor forwarded complete 480-frame blocks immediately. We counted missing and dropped frames through frame 110,000.
- The number of schedules with neither missing nor dropped frames rose from 9,837 to 10,277 out of 13,824, recovering 440 schedules. All 2,304 schedules at 5 ms passed. No previously clean schedule regressed. **3,547 schedules still lost audio**, including 8 of 1,920 at 10 ms. An injected delay can exhaust the available audio or exceed the stall deadline. The sweep deliberately stresses large device periods. Its failure fraction is not a measured device dropout rate.

### Packaged applications

Windows checks included enumeration of eight endpoints, 200 alternating probes of active and absent IDs, MSI extraction, and launch of its payload. No supported Windows virtual cable was connected.

[The Intel Mac package test](https://github.com/orvia-audio/orvia/actions/runs/52294811272/job/161727783867) temporarily loaded two BlackHole devices, injected a 440 Hz signal into the 16-channel device and recorded both the input and the 2-channel receiver. With the gain at 100% and 50%, accepted recordings measured 0.24994 and 0.12496 on both output channels, a ratio of 0.5000. In this run, each accepted recording passed all four two-second windows on each channel. The test verified removal of both drivers.

The hosted Mac did have glitches. The first 50% take registered 2,202 missing engine frames, with a 95 ms interval between two probe polls. A new full take passed. A [second Intel run at the same revision](https://github.com/orvia-audio/orvia/actions/runs/52294808059/job/161727654875) measured a 0.4997 ratio. At half gain, the source had four clean windows per channel and the receiver had three. The engine counter reached 2,481 missing frames and the probe observed a 100 ms polling interval. An [earlier run](https://github.com/orvia-audio/orvia/actions/runs/52293238137/job/161722501865) exhausted all three takes with gaps already present in the source. [The test rules](testing.md#macos) retain the failed measurements and require a complete passing take at each gain. The checks establish routing and gain behavior. They cannot isolate the cause of each gap or establish uninterrupted delivery on every host.

Two more jobs with 40 ms periods exhausted all three takes at [full gain](https://github.com/orvia-audio/orvia/actions/runs/52303161414/job/161755697043) and [half gain](https://github.com/orvia-audio/orvia/actions/runs/52303151302/job/161755592874). In the last full-gain take all four source windows were clean, but the receiver had a 40 ms gap. Other takes showed interruptions at the source. Probe polling intervals reached 115 ms. The [driver](https://github.com/ExistentialAudio/BlackHole/blob/v0.7.1/BlackHole/BlackHole.c#L4552-L4600) can reject a late write. We have no driver trace tying any individual gap to that condition.

We tried an 80 ms period on the hosted probe. In a queue simulation with an 80 ms processing pause and on-time device callbacks, 6 of 128 schedules at a 40 ms period and 84 of 128 at an 80 ms period avoided both missing and dropped frames. We used equal capture and playback periods, eight relative playback phases and sixteen offsets for a single pause one second into a three-second stream. This simulation informed the fixture choice. It does not reproduce the VM scheduler. The app leaves shared device periods unchanged, and the test keeps the same frequency, level, interruption and retry limits.

A later [80 ms probe](https://github.com/orvia-audio/orvia/actions/runs/52305738687/job/161764231985) recorded four clean source windows but a 160 ms receiver gap at half gain. Its longest polling interval was 51 ms during that take. The trial failed and both drivers were removed. We could reproduce much shorter losses with a virtual clock. We could not attribute the full 160 ms gap to a specific cause. Both temporary drivers were removed after each test.

The probe now requests 60 ms on the disposable devices where supported. This leaves 40 ms before the stall cutoff. In the single-delay sweep above, equal 60 ms periods passed 115 of 128 schedules compared with 90 of 128 at 80 ms. In the separate worker pause simulation, 60 ms passed 45 schedules compared with 6 at 40 ms. The application does not set the device period. The test retains its original frequency, level, interruption and retry criteria.

At 60 ms the [first Intel test](https://github.com/orvia-audio/orvia/actions/runs/52310121108/job/161779300766) and [its repeat](https://github.com/orvia-audio/orvia/actions/runs/52310121108/job/161782880077) passed at full gain and exhausted three takes each at half gain. In both runs the first two half-gain takes had source gaps. The last take had a clean source, but the receiver lost 160 ms and 120 ms respectively. The probe saw polling intervals as long as 129 ms. The engine reported dropped frames in both runs. Both removed the temporary drivers. The workflow now runs this same test on the uploaded Intel image on a fresh VM, separately from compilation and from the Apple silicon check.

[The hosted Apple silicon test](https://github.com/orvia-audio/orvia/actions/runs/52294811272/job/161732133862) ran the native suite, exercised the older synchronization fallback and launched the packaged app. The same ARM artifact matched its published ZIP digest. The DMG with SHA-256 `eb39a7b281945da3b894491bdb5e4313ccde655e9c3b1fbc59784b62316fcf23` was tested on a physical M1 Pro, including ad hoc signing, architecture, minimum OS, duplicate activation, profile migration and shutdown. The fallback passed on that Mac too. A physical macOS 13 installation is still untested. Virtual routes and offline PCM comparisons do not measure hardware microphone latency.

## Follow-up measurements

These results compare the revision with [main at 727a0a9](https://github.com/orvia-audio/orvia/commit/727a0a99ee970728ad040e6157c4a89794515119). The tables above describe the initial port.

### Windows DeepFilterNet3

The x86 path reuses a set of convolution weights across two neighboring frequency bins and evaluates four independent 16-column projections together. It preserves accumulation order and rounding. The existing CPU check selects the new kernels only with AVX2, FMA and F16C. Other CPUs retain the portable paths. Both Windows builds use Blood 0.0.25, generic CPU targeting and optimization level 3.

The [Windows Server 2022 run](https://github.com/orvia-audio/orvia/actions/runs/52454099653/job/162266998998) used an EPYC 7763, logical CPU 1 and Clang 20.1.8. The [benchmark step](https://github.com/orvia-audio/orvia/blob/f42c55b2081bb727de9a97616fe66a7526a10605/.github/workflows/windows.yml#L20-L109) checked the input hashes, compared the rendered audio and meter bytes, warmed up each build and alternated the two binaries for 36 pairs per condition. Each entry below is the median of 36 per-render percentiles in µs. Each render includes 1,400 blocks of 10 ms. The first 100 blocks count towards correctness only.

| Channels | Meters | Main p50 → revised | Change | Main p99 → revised | Change | Faster pairs p50 / p99 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Independent | Off | 249.40 → 233.90 | −6.2% | 279.75 → 259.60 | −7.2% | 36 / 31 |
| Independent | On | 250.00 → 234.40 | −6.2% | 277.55 → 259.50 | −6.5% | 36 / 25 |
| Mirrored | Off | 159.60 → 151.00 | −5.4% | 179.00 → 173.10 | −3.3% | 36 / 25 |
| Mirrored | On | 160.20 → 151.70 | −5.3% | 177.95 → 171.10 | −3.8% | 36 / 27 |

The [per-round data](measurements/windows-dfn3.csv) also cover the Windows 11 desktop above. Each condition ran in all six orders of the original release (R), main (M) and revised (C), six times each. For independent channels with meters off, p50 was 297.85 → 305.50 → 284.05 µs. That puts the revision 4.6% below the original release. The corresponding p99 was 1,411.70 → 2,249.20 → 1,698.80 µs. The revision beat the release in only 18 of 36 p99 comparisons. On mirrored audio with meters off, both percentiles rose relative to main on the busy desktop (213.15 → 219.55 and 1,403.40 → 2,029.25 µs). These wall times include descheduling. The independent runner shows a consistent reduction in typical block cost. Tail latency under contention remains variable.

A second desktop series (`loaded`) used the same balanced orders with a new random seed and collected `QueryProcessCycleTime` for each full process. Median cycles fell by 5.5–14.1% against main across the four conditions. This includes startup, processing and output. Under heavy contention, independent audio with meters on still went from 11.89 to 15.47 ms at p99. Both exceeded the 10 ms block duration. The cycle counts and the paired block times measure different quantities.

To test sensitivity to scheduling we ran 36 more rounds on logical CPU 4 (`scheduled`). We gave only the three measurement binaries the same Above Normal process priority and inserted a 550 ms pause before each launch. The shipping Windows priority is unchanged. Each cell gives the original release → main → revised in µs.

| Channels | Meters | p50 | p99 |
| --- | --- | ---: | ---: |
| Independent | Off | 433.05 → 460.50 → 410.10 | 731.10 → 821.20 → 706.95 |
| Independent | On | 443.35 → 464.85 → 410.75 | 861.65 → 784.45 → 709.50 |
| Mirrored | Off | 280.25 → 299.25 → 274.30 | 539.65 → 543.20 → 502.30 |
| Mirrored | On | 283.60 → 303.00 → 278.10 | 502.00 → 564.85 → 510.20 |

All four p50 and p99 values were lower than main in this series. Compared with the original release, p50 fell by 1.9–7.4%. For mirrored audio with meters on, p99 rose by 1.6%. Host load changed between series, so compare the three builds within each series.

We also [paced independent stereo input](measurements/windows-paced.csv) at one 480-frame block every 10 ms on the busy desktop. We kept normal priority with no CPU pinning. Each condition used 12 pairs of 14-second renders, six in each order. A high-resolution waitable timer waited for the next target on a fixed schedule. We recorded processing time, worker thread cycles, wake-up delay and time from target to completion. The first 100 blocks of each render were excluded from timing. Audio and meter bytes matched the unpaced reference throughout.

| Meters | Main p50 → revised (µs) | Main p99 → revised (µs) | p99 thread cycles | Completions over 10 ms from target |
| --- | ---: | ---: | ---: | ---: |
| Off | 691.20 → 652.30 | 1,651.10 → 1,665.05 | −1.5% | 41 → 41 |
| On | 697.70 → 648.40 | 1,609.35 → 1,710.45 | −1.8% | 28 → 12 |

Median processing time fell by 5.6–7.1%. The p99 wall time rose by 0.8–6.3% despite lower p99 thread cycles. Percentiles summarize the 12 per-render estimates. Completion counts include wake-up delay across 15,600 measured blocks per build and condition. The test uses no device or queue. A late completion alone does not establish an audible dropout.

All 28 [signal checks](#did-the-audio-change) matched main numerically on Windows and Apple silicon. The Windows PCM and meter files also matched main byte for byte. Against the original Windows processor the maximum absolute errors were 3.786e−6 for PCM and 3.022e−6 for meters. DeepFilterNet3 still introduces 1,440 frames of delay.

### macOS audio interruptions

The [earlier Intel job](https://github.com/orvia-audio/orvia/actions/runs/52341853275/job/162240607386) recorded a 120 ms gap. Its counters alone cannot locate it. In later runs we measured a tone at the source, the engine's capture and playback callbacks and the receiver. Each run also played and recorded directly on both temporary BlackHole devices with the engine stopped. The first probes used 2,880 frames (60 ms) while the engine's callbacks were 512 frames (10.67 ms). We then kept both clients at the 512-frame default.

| Observation before the final queue adjustment | What it establishes |
| --- | --- |
| [Apple silicon, 512 frames](https://github.com/orvia-audio/orvia/actions/runs/52456919701/job/162278793105) had a 13.33 ms source gap, a 2.67 ms receiver gap and a discontinuous sample clock in the direct control. | Interruptions occur on the runner with Orvia stopped. |
| Later in the same run, both reference channels stayed continuous. Observed worker writes were up to 53 ms apart. The engine lacked 361 frames and both its output and the receiver lost 7.52 ms. | The application also ran out of queued audio while its device callbacks continued. Worker scheduling can be a trigger. |
| [Intel, 512 frames](https://github.com/orvia-audio/orvia/actions/runs/52456919701/job/162278793162) had no missing or dropped frames and at most 0.02 ms of silence in the samples returned by the app. Its playback callbacks were up to 24 ms apart. The receiver lost one 10.67 ms period. | Continuity at the callback boundary cannot guarantee that the device delivers every period. |
| [Intel, earlier probe](https://github.com/orvia-audio/orvia/actions/runs/52455223672/job/162273129784) measured 203 ms between observations of worker progress and 119.21 ms of silence at both output and receiver, with the input intact. | Keeping the process active alone did not prevent starvation. A pause this long also exceeds the input freshness limit. |

A [paired scheduling check](https://github.com/orvia-audio/orvia/actions/runs/52457822479/job/162281656831) held the activity policy constant and toggled the worker's priority override. Neither policy guaranteed a clean take. During one failure the probe's independent 10 ms sleep lasted 248 ms, ending at host time 374,817 ms. The longest observed worker write interval was 246 ms, ending at 374,821 ms. Playback ran short. This supports a host scheduling delay as a trigger for application starvation. It does not establish that higher priority alone fixes the problem.

After adjusting the short-period queue, the packaged [Intel](https://github.com/orvia-audio/orvia/actions/runs/52458718940/job/162284310305) and [Apple silicon](https://github.com/orvia-audio/orvia/actions/runs/52458718940/job/162284310341) builds each passed both gains on the first take. All measured windows passed on both channels. Both gain ratios were 0.5000 with zero missing and dropped frames. The Intel callback trace also captured a 27.50 ms silence at both input and output during the half-gain warm-up. This was outside the scored windows and already present in the input.

Worker progress is sampled by device callbacks. The observed intervals include time waiting to be scheduled and do not measure CPU time spent processing a block. The traces cannot distinguish a specific driver failure from Core Audio or VM scheduling. We kept [independent checks](testing.md#isolating-audio-interruptions) on both Mac architectures. All four windows in both channels must now pass. The earlier rule accepted a [24.52 ms interruption](https://github.com/orvia-audio/orvia/actions/runs/52454099706/job/162269886122) confined to one window.

The same revision ran on two more Intel hosts. The [PR run](https://github.com/orvia-audio/orvia/actions/runs/52460589286/job/162294254964) passed both gains with zero missing and dropped frames, even with 65 ms between observed writes. The [branch run](https://github.com/orvia-audio/orvia/actions/runs/52460528790/job/162290715340) logged 17 source and 15 receiver sample-time jumps before starting Orvia. All three full-gain takes had source gaps. The probe's independent sleep reached 341 ms. The [control check](testing.md#isolating-audio-interruptions) now requires a clean recording before launching the engine.

At the next revision, [one Intel VM](https://github.com/orvia-audio/orvia/actions/runs/52464877741/job/162304944359) had five source clock jumps in each of two controls. The [replacement VM](https://github.com/orvia-audio/orvia/actions/runs/52464877741/job/162305782451) passed one control after a 10.67 ms interruption, then lost 10.67, 10.67 and 29.50 ms at the source across the three full-gain takes. Playback also ran short by 3,116 frames. That test failed. [The same revision on another Intel VM](https://github.com/orvia-audio/orvia/actions/runs/52464868703/job/162305038911) passed the control and both gains on the first take with no queue errors. A single clean control after an interruption was a poor predictor of the next two recordings. CI now checks for two consecutive clean controls after any initial interruption.

In a [later run](https://github.com/orvia-audio/orvia/actions/runs/52467864768/job/162315581595), both Intel controls lost source audio. The [second Intel host](https://github.com/orvia-audio/orvia/actions/runs/52467864768/job/162316104116) had 12 sample-time jumps on each loop during its first control and more gaps on the second. Neither host started the engine for the route test. [Apple silicon](https://github.com/orvia-audio/orvia/actions/runs/52467864768/job/162315581637) passed both gains with no queue errors. This led us to use [a separate host pool](testing.md#isolating-audio-interruptions) when an Intel host cannot supply the reference signal.

In a [translated Intel run](https://github.com/orvia-audio/orvia/actions/runs/52470603758/job/162324888509), both controls with Orvia stopped were clean. During the second full-gain take the source and sample clocks stayed continuous, but the receiver lost 44.62 ms and the engine's missing count grew by 2,492 frames. During that take the probe's 10 ms sleep reached 327 ms. The 128 ms maximum interval between observed worker writes occurred earlier, during the first take. [The same translated build](https://github.com/orvia-audio/orvia/actions/runs/52470599213/job/162323983767) passed on another host with a gain ratio of 0.4999 and no queue errors. We kept the failure and moved processing off the shared thread pool.

### Device-free replay

On a physical M1 Pro we used synthetic endpoints with the real engine, worker and gain processing. We alternated builds differing only in their queue code within each paired experiment. No microphone or audio driver was involved.

- With 512-frame callbacks we paused the worker after two seconds. Two playback offsets (2 and 7 ms) and two gains (100% and 50%) each ran twice. The requested 44 ms sleep lasted 44–54 ms. Playback lost 303–790 frames in seven of eight main runs and zero frames in all eight revised runs. Neither build lost playback in four controls without the pause. In the first series both builds discarded 160 leftover input frames after the synthetic source ended at 380 callbacks. Ending at 390 callbacks, an exact number of 480-frame blocks, eliminated that input count in both builds.
- At 2,880 frames, with playback offset by 25 ms and one capture delayed by 32 ms, main lost 624 frames at full gain and 622 at half gain. The revised queue lost zero in both cases. The respective amplitudes were 0.24994 and 0.12497. Neither build lost frames without the injected delay or with playback offset by 35 ms and delayed once by 36 ms.

The queue comparisons above preceded the switch to a dedicated worker. We then repeated the 512-frame experiment on that worker with waveform and spectrum observers. Ten runs across both offsets covered full gain, 44 ms pauses at both gains, DeepFilterNet3 with a 44 ms pause and switching suppression on and off. All had zero missing and dropped frames. With suppression off the longest near-silence after warm-up was 0.021 ms. DeepFilterNet3 suppressed the test tone, so we used only queue counters for the filtered periods.

On the M1 Pro, 50 cycles of enabling and releasing the deadline restored the standard scheduling policy. The worker's pthread QoS class still changed from 21 to 0. With the request forced to fail, 50 fallback cycles left the class unchanged. The thread that started the worker retained its QoS class in both cases. These checks verify isolation and cleanup. They do not quantify how often scheduling delays occur.

For reproducible timing we also advanced a virtual clock through the actual queue implementation. A clean schedule has zero missing and dropped frames.

- At 512 frames, [worker holds](measurements/mac-worker.csv) ranged from 5 to 150 ms in 5 ms steps. We held the worker at the first input at or after two seconds, with playback offsets every eight frames. The 2,048 controls varied capture lag from 0 to 7 ms and playback lag from 0 to 3 ms. All controls passed both builds. With a 50 ms hold, the revised queue passed all 64 schedules and main passed none. At 55 ms, 54 of 64 passed after the change. A second sweep at 60 seconds used offsets every 32 frames and one no-delay control per offset. Together, the sweeps improved from 2,587 to 2,961 of 4,464 clean schedules. No previously clean schedule regressed.
- The [late callback sweep](#late-device-callbacks) improved from 10,277 to 11,294 clean schedules out of 13,824. [By direction and delay](measurements/queue-delays.csv), this recovered 1,017 cases with no new failures. The other 2,530 still lost frames.
- With both periods fixed at 2,880 frames, we varied the playback offset from 0 to 59 ms. After 4.2 seconds we delayed one capture or playback callback by 1–59 ms, skipped one or two calls on either side, or held the worker for 5–180 ms in 5 ms steps. Including a no-delay control per phase, 5,349 → 6,660 of 9,540 schedules passed. No previously clean schedule failed. For single delays up to 40 ms, this was 4,770 → 5,280 of 5,280.

We also ran 192 two-minute schedules with the playback clock 100 ppm faster or slower. They covered eight offsets, processed and direct monitoring paths, and six input/output pairs (512/512, 480/512, 512/480, 441/512, 512/441 and 2,880/2,880 frames). All remained continuous without dropping frames.

The larger buffers cost 75 KiB per live queue. In the 512-frame sweep, mean time from clock start to first audio increased from 58.58 to 79.92 ms. This extra reserve applies only to short processed routes on macOS. With both periods at 2,880 frames, the mean across eight phases rose from 132.25 to 159.25 ms. A stalled endpoint still expires samples older than 100 ms. These simulations measure queue behavior. They cannot estimate a hardware dropout rate or microphone latency.

## Reproduce the checks

Follow the [platform setup](testing.md). The candidate-only check needs FFmpeg, the model files in this tree and the committed clips. It does not need the earlier application.

```sh
blood --frozen build measure.main --opt 3 -o target/measure
target/orvia-tools compare target/measure --verify --rounds 0
```

For timings, omit `--rounds 0` and supply the desired repeat count. For a paired test, add `--reference` pointing to a separate executable that implements the [measurement protocol](../bench/main.blood). The stock desktop and engine binaries do not implement that interface. The reference used a temporary example linked to the unmodified processor in the base checkout. The [executable hashes](measurements/measure.csv) identify both measurement builds on each host. Only the candidate adapter is included here. To construct the same reference, use the following contract.

1. Accept input path, output path, case and optional `unmetered`. Start one fresh processor per file. Read little-endian, interleaved stereo float32 at 48 kHz, in blocks of 480 frames. Use the default settings with separate channels, gain 100%, low cut off, compression 1 and suppression limit 100 dB.
2. Select the filter by the first part of the case. `off` disables suppression. `average` mixes channels to mono, `tone` enables 165% gain, 90 Hz low cut and ratio 3, and `limit` or `dry` sets the DeepFilterNet3 limit to 12 or 0 dB. In `ramp` switch every 100 blocks starting at block 0 between (175%, 130 Hz, 4, 12 dB) and (80%, off, 1, 100 dB).
3. Time just the base processor's `process_with_levels` or `process_unmetered` call on each block. Exclude control changes, initialization, input generation, file I/O and serialization. Save every output block, including warm-up. For metered runs append `.meters` to the output path for a second float32 file with output peak, before and after peaks, then before and after power per block.
4. Discard the first 100 block times. Sort the remaining 1,300 and print elements 650 and 1,287 using zero-based indexing, in nanoseconds. The [comparison tool](../tools/compare.blood) alternates execution order on each round. The output comparisons include warm-up blocks.

```sh
target/orvia-tools compare target/measure --reference "$BASE_MEASURE" --verify --rounds 10 --output results.json
```

Use `--rounds 20 --pin 4` on the Windows test machine. The Linux run used `--rounds 10 --pin 4`. The macOS run used `--inputs` with the two Windows-decoded raw files. The audio hashes in the result must match between hosts. On an isolated Ubuntu desktop with the packaged PipeWire configuration installed, use the two engine paths and keep each mixer beside its matching engine.

```sh
xvfb-run -a dbus-run-session -- target/orvia-tools bench-route "$BASE_ENGINE" /usr/bin/orvia-engine --rounds 4 --output hidden.json
xvfb-run -a dbus-run-session -- target/orvia-tools bench-route "$BASE_ENGINE" /usr/bin/orvia-engine --rounds 4 --mixer --modes deepfilternet3 --output visible.json
xvfb-run -a dbus-run-session -- target/orvia-tools bench-controls /usr/bin/orvia-engine --reference "$BASE_ENGINE" --cycles 10 --output controls.csv
```

The [control test](../tools/controls.blood) writes a new CSV and refuses to overwrite an existing file. Omit `--reference` to check the new engine alone. Allow about five and a half minutes per engine for ten cycles. The test uses an isolated graph. It checks the most recent 100 ms of synthetic audio at each step and writes only summary values to disk.

To repeat the version mismatch check, keep the two executable pairs in separate directories and use an isolated Linux profile and [test microphone](../tools/route.blood). Start one engine and wait for a streaming report. Open the mixer from the other directory. Check that starting automatic suppression setup creates no recording stream or audition file. Restart the engine from Preferences and check that the new PID reports the mixer's version and receives audio. Reopen the mixer and confirm that setup now opens a capture stream. Compare the settings bytes before and after the restart, then repeat with the directories reversed.

To measure a disconnected engine on Windows or macOS, run `target/orvia-tools bench-engine BASE_ENGINE CANDIDATE_ENGINE --output startup.json` with both executable paths. Use `target\orvia-tools.exe` from a Windows command prompt. The command warms both builds, alternates their order for ten pairs and prints a JSON record for each run. Use `--rounds` and `--seconds` to change the pair count and observation interval. It selects missing endpoints and reports working set and private bytes on Windows or RSS in KiB on macOS.
