"""Record a generated tone through the installed Orvia PipeWire microphone."""

import argparse
import array
import contextlib
import json
import math
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time
import wave


def wait_for(check, message, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if check():
            return
        time.sleep(0.1)
    raise RuntimeError(message)


cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument("--resample", action="store_true",
                 help="Check only the 44.1 kHz mono input through the 48 kHz receiver")
resample = cli.parse_args().resample
input_rate = 44100 if resample else 48000

with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as processes:
    env = {**os.environ, "XDG_RUNTIME_DIR": tmp, "XDG_DATA_HOME": tmp,
           "PULSE_SERVER": f"unix:{tmp}/pulse/native"}

    def run(*args):
        return subprocess.run(args, env=env, check=True, capture_output=True, text=True, timeout=15).stdout

    def start(*args, **kwargs):
        process = subprocess.Popen(args, env=env, **kwargs)

        def stop():
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)

        processes.callback(stop)
        return process

    # An unconfigured engine can report the selection prompt before a sound server exists.
    state = Path(tmp, "orvia")
    state.mkdir()
    (state / "observe").touch()
    engine = start("orvia-engine")
    status = state / "status.json"
    wait_for(lambda: status.exists() and json.loads(status.read_text())["message"]
             == "Choose a virtual output in microphone settings",
             "An unset output should wait for device selection")
    if resample:
        env["XDG_CONFIG_HOME"] = tmp
        config = Path(tmp, "pipewire/pipewire.conf.d")
        config.mkdir(parents=True)
        (config / "rate.conf").write_text(
            "context.properties = { default.clock.rate = 44100 default.clock.allowed-rates = [ 44100 ] }\n")
    start("pipewire")
    wait_for(lambda: Path(tmp, "pipewire-0").is_socket(), "PipeWire did not start")
    start("wireplumber")
    pulse_server = start("pipewire-pulse")
    wait_for(lambda: Path(tmp, "pulse/native").is_socket(), "Pulse socket unavailable")
    wait_for(lambda: "orvia_microphone" in run("pactl", "list", "short", "sources"),
             "The packaged source was not loaded")
    for kind, name, description in [("sinks", "orvia_output", "Orvia Output"),
                                    ("sources", "orvia_microphone", "Orvia Microphone")]:
        devices = json.loads(run("pactl", "--format=json", "list", kind))
        assert next(d["description"] for d in devices if d["name"] == name) == description
    run("pactl", "load-module", "module-null-sink", "sink_name=test_input", f"rate={input_rate}")

    def microphone(*options):
        return run("pactl", "load-module", "module-remap-source", "master=test_input.monitor",
                   "source_name=test_microphone", *options).strip()

    def headset():
        return run("pactl", "load-module", "module-null-sink", "sink_name=test_headphones", "rate=48000").strip()

    mic_module = microphone()
    headphones_module = headset()
    (state / "settings.json").write_text(json.dumps({
        "input": "pulseaudio:test_microphone", "output": "pulseaudio:orvia_output",
        "gain_percent": 100, "suppress_noise": False, "monitor": "pulseaudio:test_headphones",
        "check_updates_automatically": False,
    }))
    (state / "observe").touch()
    wait_for(lambda: status.exists() and "Streaming" in json.loads(status.read_text())["message"],
             "Orvia did not start streaming")
    samples = array.array("h", (int(8000 * math.sin(2 * math.pi * 440 * i / input_rate))
                                for i in range(input_rate * 2)))
    raw = Path(tmp, "recording.raw")
    with raw.open("wb") as output:
        recorder = start("parec", "-d", "orvia_microphone", "--latency-msec=20", "--raw", "--format=s16le",
                         "--channels=1", "--rate=48000", stdout=output)
        time.sleep(0.5)
        tone = Path(tmp, "tone.raw")
        tone.write_bytes(samples.tobytes())
        (state / "observe-spectrum").touch()
        (state / "observe").unlink(missing_ok=True)
        with tone.open("rb") as source:
            player = start("pacat", "-d", "test_input", "--latency-msec=20", "--raw", "--format=s16le",
                           "--channels=1", f"--rate={input_rate}", stdin=source)
            def measured_tone():
                report = json.loads(status.read_text())
                hz = (report.get("spectrum") or {}).get("peak_hz")
                return not report["signal"]["peaks"] and hz is not None and abs(hz - 440) <= 1
            wait_for(measured_tone, "Output spectrum did not identify the 440 Hz test tone", timeout=4)
            assert player.wait(timeout=5) == 0
        time.sleep(0.5)
        recorder.send_signal(signal.SIGINT)
        recorder.wait(timeout=5)
    captured = array.array("h", raw.read_bytes())
    # A 100 ms window contains exactly 44 periods. Require a coherent tone.
    size = 4800
    reference = [complex(math.cos(i * 2 * math.pi * 440 / 48000),
                    math.sin(i * 2 * math.pi * 440 / 48000)) for i in range(size)]
    amplitude = max((2 * abs(sum(x * w for x, w in zip(captured[n:n+size], reference))) / size
                     for n in range(0, len(captured) - size, size)), default=0)
    if not 3000 < amplitude < 11000:
        snapshot = json.loads(status.read_text()) if status.exists() else {}
        snapshot.pop("signal", None)
        raise AssertionError(f"440 Hz amplitude {amplitude:.0f} in {len(captured)} samples; engine {snapshot}")
    if resample:
        assert "44100" in run("pw-metadata", "-n", "settings", "0", "clock.rate")
        (state / f"stop-engine-{engine.pid}").touch()
        assert engine.wait(timeout=10) == 0
        print(f"44.1 kHz mono to 48 kHz receiver, 440 Hz amplitude {amplitude:.0f}.")
        raise SystemExit(0)
    # Equal spectrum frames need a heartbeat. Counter changes still publish immediately.
    spectrum_lease = state / "observe-spectrum"
    spectrum_lease.touch()
    def quiet_spectrum():
        if not status.exists():
            return False
        report = json.loads(status.read_text())
        spectrum = report.get("spectrum")
        return spectrum is not None and not any(spectrum["bands"])
    wait_for(quiet_spectrum, "The spectrum did not settle after the tone", timeout=4)
    previous_report = None
    previous_time = 0
    seen = 0
    deadline = time.monotonic() + 2.6
    spectrum_lease.touch()
    while time.monotonic() < deadline:
        report = json.loads(status.read_text())
        stamp = report.pop("observed")
        published = stamp["secs_since_epoch"] + stamp["nanos_since_epoch"] / 1e9
        if published != previous_time:
            if report == previous_report:
                assert published - previous_time >= 0.9, "Repeated an unchanged live report before its heartbeat"
            previous_report, previous_time = report, published
            seen += 1
        time.sleep(0.04)
    assert seen >= 2, "The live spectrum lost its health heartbeat"
    # Summary observers receive fresh route health without collecting waveform samples.
    (state / "observe-summary").touch()
    (state / "observe-spectrum").unlink(missing_ok=True)
    def summary_only():
        if not status.exists():
            return False
        report = json.loads(status.read_text())
        return ("Streaming" in report["message"] and not report["signal"]["peaks"]
                and report.get("spectrum") is None)
    wait_for(summary_only, "Summary observer kept collecting mixer diagnostics", timeout=4)
    # Stand in for the desktop text viewer inside this isolated X11 session.
    opener = Path(tmp, "xdg-open")
    opener.write_text('#!/bin/sh\nprintf "%s" "$1" > "$XDG_RUNTIME_DIR/opened-file"\n')
    opener.chmod(0o755)
    env["PATH"] = tmp + os.pathsep + env["PATH"]
    mixer = start("orvia")
    def window_visible():
        if (code := mixer.poll()) is not None:
            raise RuntimeError(f"The installed mixer exited before showing a window (status {code})")
        return subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "^Orvia$"],
                              env=env, capture_output=True).returncode == 0
    wait_for(window_visible, "The installed mixer window did not appear", timeout=45)
    window = run("xdotool", "search", "--onlyvisible", "--name", "^Orvia$").splitlines()[0]
    run("xdotool", "windowsize", window, "830", "610")
    def waveform_visible():
        return status.exists() and bool(json.loads(status.read_text())["signal"]["peaks"])

    wait_for(waveform_visible, "The mixer did not request waveform samples")
    run("xdotool", "windowunmap", "--sync", window)
    wait_for(lambda: not status.exists(), "The hidden mixer kept its observer active", timeout=10)
    run("xdotool", "windowmap", "--sync", window)
    wait_for(waveform_visible, "The restored mixer did not resume waveform observation", timeout=4)
    # Exercise the real input bindings as well as the settings file protocol.
    run("xdotool", "windowfocus", "--sync", window)
    settings_path = state / "settings.json"

    def click(x, y):
        run("xdotool", "mousemove", "--window", window, str(x), str(y), "click", "1")

    def expect_setting(key, expected):
        def changed():
            return json.loads(settings_path.read_text()).get(key) == expected
        try:
            wait_for(changed, f"Expected {key} = {expected}", timeout=5)
        except RuntimeError:
            print("Saved settings:", settings_path.read_text())
            raise

    click(386, 97)
    wait_for(lambda: status.exists() and json.loads(status.read_text()).get("spectrum"),
             "The spectrum tab did not request bands")
    click(277, 97)
    wait_for(waveform_visible, "The history tab did not resume waveform data")
    run("xdotool", "mousemove", "--window", window, "522", "501", "mousedown", "1",
        "sleep", "0.1", "mousemove", "--window", window, "622", "501",
        "sleep", "0.1", "mouseup", "1")
    expect_setting("gain_percent", 150)
    for key, percent in [("Left", 149), ("shift+Right", 159), ("Home", 0), ("End", 200)]:
        run("xdotool", "key", key)
        expect_setting("gain_percent", percent)
    click(522, 501)
    expect_setting("gain_percent", 100)
    for x, name in [(662, "rnnoise"), (755, "webrtc"), (537, "deepfilternet3")]:
        click(x, 296)
        expect_setting("suppress_noise", True)
        expect_setting("noise_method", name)
    click(447, 296)
    expect_setting("suppress_noise", False)
    click(752, 350)
    expect_setting("mixing", "average")
    click(675, 350)
    expect_setting("mixing", "stereo")
    click(65, 150)
    time.sleep(.3)
    click(294, 146)
    run("xdotool", "key", "--delay", "180", "Home", "Return")
    expect_setting("input", None)
    click(294, 146)
    run("xdotool", "key", "--delay", "180", "Down", "Escape")
    click(294, 146)
    run("xdotool", "key", "--delay", "180", "Down", "Return")
    expect_setting("input", "pulseaudio:test_microphone")
    click(294, 146)
    click(237, 480)  # Dismiss the list by clicking outside it.
    click(65, 98)
    wait_for(waveform_visible, "The device picker captured input after dismissal")
    print("Spectrum, gain drag and keys, filter selection, channels and devices passed", flush=True)
    opened = Path(tmp, "opened-file")

    def open_log_from_preferences():
        if opened.exists():
            return True
        run("xdotool", "mousemove", "--window", window, "70", "575", "click", "1",
            "sleep", "0.2", "mousemove", "--window", window, "620", "430", "click", "1")
        return False

    wait_for(open_log_from_preferences, "Preferences did not open the log file")
    log = state / "engine-log.txt"
    assert Path(opened.read_text()) == log
    assert any("INFO   Streaming:" in line for line in log.read_text().splitlines())
    (state / "close-window").touch()
    assert mixer.wait(timeout=10) == 0

    def pulse_devices(kind):
        return json.loads(run("pactl", "--format=json", "list", kind))

    def device_index(kind, name):
        return next(d["index"] for d in pulse_devices(kind) if d["name"] == name)

    source = device_index("sources", "orvia_microphone")
    headphones = device_index("sinks", "test_headphones")

    def recording():
        return any(s["source"] == source for s in pulse_devices("source-outputs"))

    def playing():
        return any(s["sink"] == headphones for s in pulse_devices("sink-inputs"))

    speech_path = Path(tmp, "utterance.wav")
    run("espeak-ng", "-v", "en-us", "-s", "148", "-w", str(speech_path), "One, two.")
    with wave.open(str(speech_path)) as sound:
        assert sound.getsampwidth() == 2 and sound.getnchannels() == 1
        speech_rate = sound.getframerate()
        utterance = array.array("h", sound.readframes(sound.getnframes()))

    def speak(sink):
        # Use a quiet utterance and keep the cable-only marker distinct.
        pcm = array.array("h", (s // 32 for s in utterance))
        subprocess.run(["pacat", "-d", sink, "--latency-msec=20", "--raw", "--format=s16le",
                        "--channels=1", f"--rate={speech_rate}"], env=env, input=pcm.tobytes(), check=True)
    test_panel = start("orvia", "--mic-test")
    window = run("xdotool", "search", "--sync", "--onlyvisible", "--name", "Orvia .*Mic test").splitlines()[0]
    run("xdotool", "windowfocus", "--sync", window)
    # X11 maps the window before the first engine report. Tab order only
    # includes Record after the window has received a live route.
    wait_for(lambda: (state / "observe-test-summary").exists() and summary_only(),
             "Mic test did not connect to the live engine")
    time.sleep(.5)  # Allow a UI poll and presentation after the report.
    # With an empty take, the primary button is the last control in the panel.
    run("xdotool", "key", "--delay", "250", "shift+Tab", "Return")
    wait_for(recording, "The primary button did not start recording")
    time.sleep(1)
    run("xdotool", "key", "Return")
    take = state / "mic-test" / "recording.wav"
    wait_for(take.is_file, "Stopping the recording did not save a take")
    first = take.read_bytes()
    run("xdotool", "key", "Return")
    wait_for(playing, "The next activation of the primary button did not play the take")
    wait_for(lambda: not playing(), "Playback did not finish")
    assert take.read_bytes() == first and not recording()

    # Retake is a separate control. It returns focus to the primary button.
    run("xdotool", "key", "--delay", "250", "Tab", "Return")
    wait_for(recording, "Retake did not start a new recording")
    time.sleep(11)
    assert recording() and take.read_bytes() == first, "Silence before speech must not end a take"
    draft, = (p for p in take.parent.iterdir() if p != take)
    bytes_per_second = int.from_bytes(first[28:32], "little")
    assert draft.stat().st_size >= 8 * bytes_per_second, "Waiting audio was not written incrementally"
    speak("orvia_output")
    wait_for(lambda: take.stat().st_size > len(first), "A short utterance did not finish after silence", timeout=15)
    second = take.read_bytes()
    assert len(second) >= 11 * bytes_per_second and not draft.exists()
    run("xdotool", "key", "Return")
    wait_for(playing, "The primary button did not play the automatically stopped retake")
    assert take.read_bytes() == second and not recording()
    test_panel.terminate()
    test_panel.wait(timeout=10)

    # The marker exists only on the cable. Hearing it distinguishes a receiver
    # capture from an internal mix tap, even when the physical input is silent.
    def set_controls(**values):
        path = state / "settings.json"
        settings = json.loads(path.read_text())
        stage = state / "test-settings.tmp"
        stage.write_text(json.dumps({**settings, **values}))
        stage.replace(path)

    def play_pcm(sink, pcm):
        subprocess.run(["pacat", "-d", sink, "--latency-msec=20", "--raw", "--format=s16le",
                        "--channels=1", "--rate=48000"], env=env, input=pcm.tobytes(), check=True, timeout=18)

    marker = array.array("h", (int(1300 * math.sin(2 * math.pi * 750 * i / 48000))
                               for i in range(48000)))

    def record_headphones(action):
        path = Path(tmp, "headphones.raw")
        with path.open("wb") as output:
            capture = start("parec", "-d", "test_headphones.monitor", "--latency-msec=20", "--raw",
                            "--format=s16le", "--channels=1", "--rate=48000", stdout=output)
            time.sleep(0.3)
            action()
            time.sleep(0.4)
            capture.terminate()
            capture.wait(timeout=5)
        pcm = array.array("h", path.read_bytes())
        # Measure RMS in the loudest 100 ms, excluding stream startup and silence.
        return max((math.sqrt(sum(x*x for x in pcm[i:i+4800]) / 4800)
                    for i in range(0, len(pcm)-4800, 4800)), default=0)

    set_controls(monitor_enabled=True)
    wait_for(playing, "Receiver monitor did not open headphones")
    unity = record_headphones(lambda: play_pcm("orvia_output", marker))
    assert unity > 150, unity
    set_controls(monitor_enabled=False, suppress_noise=True,
                 noise_method="deepfilternet3", deep_filter_limit_db=12, mixing="average",
                 check_updates_automatically=False)
    wait_for(lambda: not playing(), "Headphone monitor did not stop")

    mixer = start("orvia")
    wait_for(window_visible, "Mixer did not reopen", timeout=45)
    window = run("xdotool", "search", "--onlyvisible", "--name", "^Orvia$").splitlines()[0]
    run("xdotool", "windowfocus", "--sync", window)
    physical = device_index("sources", "test_microphone")

    def mic_count():
        return sum(s["source"] == physical for s in pulse_devices("source-outputs"))

    # Four sidebar controls, two chart tabs, four suppression choices, then Auto adjust.
    time.sleep(1)
    run("xdotool", "key", "--delay", "100", *["Tab"]*11, "Return")
    wait_for(lambda: mic_count() >= 2, "Auto adjust did not start room capture")
    wait_for(lambda: mic_count() == 1, "Room capture did not finish")
    for phrase_number in range(2):
        wait_for(lambda: mic_count() >= 2, "The next voice prompt did not open the microphone")
        time.sleep(0.9)  # Let the 300 ms room sample finish and the cue render.
        speak("test_input")
        wait_for(lambda: mic_count() == 1, "The microphone did not finish after silence", timeout=15)
    wait_for(recording, "The suggested mix was not recorded on the virtual microphone", timeout=45)
    trial = state / "suppression-audition.json"
    assert trial.is_file()
    assert json.loads((state / "settings.json").read_text())["deep_filter_limit_db"] == 12
    play_pcm("orvia_output", marker)
    def hear_preview():
        speak("test_input")
        wait_for(playing, "The virtual microphone take did not play automatically", timeout=45)
        wait_for(lambda: not playing(), "The preview did not finish", timeout=45)
    preview = record_headphones(hear_preview)
    assert 0.8 < preview/unity < 1.25, (preview, unity)
    assert not trial.exists() and take.read_bytes() == second
    assert json.loads((state / "settings.json").read_text())["deep_filter_limit_db"] == 12
    (state / "close-window").touch()
    assert mixer.wait(timeout=10) == 0
    # Tone setup listens to the cable with the current noise choice, including bypass.
    # Only that endpoint contains the 30 Hz rumble. The physical input supplies the reading.
    set_controls(suppress_noise=False, low_cut_hz=110, gain_percent=75, compressor_ratio=3)
    settings_path = state / "settings.json"
    original = json.loads(settings_path.read_text())
    mixer = start("orvia")
    wait_for(window_visible, "Mixer did not reopen for tone setup", timeout=45)
    window = run("xdotool", "search", "--onlyvisible", "--name", "^Orvia$").splitlines()[0]
    run("xdotool", "windowsize", window, "830", "610", "windowfocus", "--sync", window)

    time.sleep(1)
    click(746, 432)  # Auto setup in the tone card
    time.sleep(0.3)
    click(262, 141)  # Start recording
    wait_for(recording, "Tone setup did not capture the virtual microphone")
    assert json.loads(trial.read_text())["tone"] == {
        "gain_percent": 100, "low_cut_hz": 0, "compressor_ratio": 1,
    }
    rumble = array.array("h", (int(1600 * math.sin(2 * math.pi * 30 * i / 48000))
                               for i in range(48000)))
    play_pcm("orvia_output", rumble)
    click(274, 178)  # Continue to reading
    time.sleep(1.2)
    speak("test_input")
    wait_for(playing, "Tone setup did not play its recommendation", timeout=30)
    assert not trial.exists() and not recording()
    assert json.loads(settings_path.read_text()) == original
    wait_for(lambda: not playing(), "Tone preview did not finish", timeout=30)
    click(251, 292)  # Current
    wait_for(playing, "Could not play the original tone settings")
    click(263, 344)  # Apply settings
    wait_for(lambda: json.loads(settings_path.read_text()) != original, "Could not apply the tone settings")
    saved = json.loads(settings_path.read_text())
    assert 0 < saved["low_cut_hz"] < 110 and saved["gain_percent"] > 75, saved
    assert saved["compressor_ratio"] == 1
    assert all(saved[k] == v for k, v in original.items()
               if k not in ("low_cut_hz", "gain_percent", "compressor_ratio"))
    assert take.read_bytes() == second
    (state / "close-window").touch()
    assert mixer.wait(timeout=10) == 0

    # A selected endpoint can disappear while the default speaker is available.
    # Do not silently start playing the microphone to an unrelated device.
    run("pactl", "load-module", "module-null-sink", "sink_name=test_guard")
    run("pactl", "set-default-sink", "test_guard")
    guard = device_index("sinks", "test_guard")

    def expect_route(message="Streaming", monitoring=True, monitor_error=False):
        def matches():
            (state / "observe-summary").touch()
            assert all(s["sink"] != guard for s in pulse_devices("sink-inputs")), "Unexpected playback to speakers"
            if not status.exists():
                return False
            info = json.loads(status.read_text())
            return (message in info["message"] and info["monitoring"] == monitoring
                    and bool(info.get("monitor_error")) == monitor_error)
        try:
            wait_for(matches, f"Expected {message} with monitoring={monitoring} and monitor_error={monitor_error}")
        except RuntimeError:
            print((state / "engine-log.txt").read_text()[-1500:])
            raise

    set_controls(monitor_enabled=True, suppress_noise=False, gain_percent=100, low_cut_hz=0, compressor_ratio=1)
    expect_route()
    # Record the fallback speaker continuously to catch even brief reroutes.
    guard_path = Path(tmp, "guard.raw")
    with guard_path.open("wb") as output:
        watcher = start("parec", "-d", "test_guard.monitor", "--raw", "--format=float32le",
                        "--channels=2", "--rate=48000", "--latency-msec=20", stdout=output)
    with tempfile.TemporaryFile() as signal_file:
        signal_file.write(marker.tobytes() * 90)
        signal_file.seek(0)
        generator = start("pacat", "-d", "test_input", "--raw", "--format=s16le",
                          "--channels=1", "--rate=48000", "--latency-msec=20", stdin=signal_file)
    assert record_headphones(lambda: time.sleep(.5)) > 150
    run("pactl", "unload-module", headphones_module)
    expect_route(monitoring=False, monitor_error=True)
    headset()
    expect_route()
    run("pactl", "unload-module", mic_module)
    expect_route("Selected microphone is disconnected", monitoring=False)
    microphone("channels=1", "channel_map=mono")
    expect_route()
    set_controls(output="pulseaudio:test_guard")
    expect_route("Selected virtual output is disconnected", monitoring=False)
    set_controls(output="pulseaudio:orvia_output")
    expect_route()
    modules = run("pactl", "list", "short", "modules").splitlines()

    def loaded_module(arg):
        return next(line.split()[0] for line in modules if arg in line.split())

    run("pactl", "unload-module", loaded_module("source_name=orvia_microphone"))
    expect_route(monitoring=False, monitor_error=True)
    run("pactl", "unload-module", loaded_module("sink_name=orvia_output"))
    expect_route("Selected virtual output is disconnected", monitoring=False)
    run("pactl", "load-module", "module-null-sink", "sink_name=orvia_output", "rate=48000", "channels=2")
    expect_route(monitoring=False, monitor_error=True)
    run("pactl", "load-module", "module-remap-source", "master=orvia_output.monitor",
        "source_name=orvia_microphone", "channels=2")
    expect_route()
    assert record_headphones(lambda: time.sleep(.5)) > 150, "Silent monitor after recovery"
    assert generator.poll() is None and watcher.poll() is None
    for proc in (generator, watcher):
        proc.terminate()
        proc.wait(timeout=5)
    guard_samples = array.array("f", guard_path.read_bytes())
    assert len(guard_samples) >= 96000 and not any(guard_samples), "Expected silence on the fallback speaker"
    set_controls(monitor_enabled=False)
    expect_route(monitoring=False)
    print("Device removal, recovery and output selection passed", flush=True)

    # Follow default changes through a live server connection even when both inputs stay online.
    run("pactl", "load-module", "module-remap-source", "master=test_input.monitor",
        "source_name=test_alternate", "source_properties=device.description=OrviaAlternate")
    run("pactl", "set-default-source", "test_alternate")
    set_controls(input=None)

    def streaming_from(name):
        (state / "observe-summary").touch()
        return status.exists() and f"Streaming · {name} →" in json.loads(status.read_text())["message"]

    wait_for(lambda: streaming_from("OrviaAlternate"), "The engine did not open the default input")
    run("pactl", "set-default-source", "test_microphone")
    mic_name = next(d["description"] for d in pulse_devices("sources") if d["name"] == "test_microphone")
    wait_for(lambda: streaming_from(mic_name), "The engine did not follow the new default input")
    assert engine.poll() is None
    # Keep the established socket open while its server stops answering lookups and teardown.
    pulse_server.send_signal(signal.SIGSTOP)
    try:
        time.sleep(2.5)  # Allow the default-input lookup on the two-second supervisor cadence.
        (state / f"stop-engine-{engine.pid}").touch()
        assert engine.wait(timeout=15) == 0
    finally:
        pulse_server.send_signal(signal.SIGCONT)
    print(f"Recorded {len(captured)/48000:.2f} seconds, 440 Hz amplitude {amplitude:.0f}.")
