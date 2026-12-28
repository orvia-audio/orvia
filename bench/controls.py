"""Check a running Linux engine through two virtual sources with changing controls."""
import argparse
from array import array
import contextlib
import csv
import json
import math
from pathlib import Path
import subprocess
import tempfile
import threading
import time

from route import Graph, sample, stop, wait

RATE = 48000
STEPS = (
    # Suppression method, gain, mono, monitoring.
    ("off", 100, False, False),
    ("off", 50, False, True),
    ("off", 100, True, True),
    ("deepfilternet3", 100, False, True),
    ("rnnoise", 100, False, False),
    ("webrtc", 100, True, True),
    ("off", 0, False, False),
    ("off", 150, False, False),
)
COLUMNS = ("build,cycle,step,mode,gain_percent,mono,monitor,observer,missing_frames,dropped_frames,"
           "rss_kib,pss_kib,open_fds,left_rms_x_sqrt2,right_rms_x_sqrt2,left_440,right_880,left_880,right_440")


def amplitude(channel, hz):
    step = 2 * math.pi * hz / RATE
    value = sum(x * complex(math.cos(i * step), math.sin(i * step)) for i, x in enumerate(channel))
    return 2 * abs(value) / len(channel)


def levels(block, mode, gain, mono):
    if not all(math.isfinite(x) and abs(x) <= 1.0001 for x in block):
        raise ValueError("Invalid receiver samples")
    left, right = block[::2], block[1::2]
    if mono and left != right:
        raise ValueError("The mono channels differ")
    rms = [math.sqrt(2 * sum(x*x for x in channel) / len(channel)) for channel in (left, right)]
    values = [*rms, amplitude(left, 440), amplitude(right, 880), amplitude(left, 880), amplitude(right, 440)]
    if mode == "off":
        if mono:
            if abs(values[2] - .06) >= .008 or abs(values[3] - .11) >= .008:
                raise ValueError(f"Unexpected mono amplitudes {values}")
        elif (abs(rms[0] - .12 * gain / 100) >= .006 or abs(rms[1] - .22 * gain / 100) >= .006
              or max(values[4:]) >= .008 or (gain == 0 and any(block))):
            raise ValueError(f"Unexpected stereo amplitudes at gain {gain} {values}")
    return [round(v, 7) for v in values]


def check_controls(state, status, mode, gain, monitor, plot):
    if ("Streaming" not in status["message"] or status["monitoring"] != monitor
            or status.get("monitor_error")):
        raise RuntimeError("Unexpected route or monitor state")
    entries = json.loads((state / "engine-log.json").read_text())
    changes = [e["event"]["noise"] for e in entries
               if isinstance(e["event"], dict) and "noise" in e["event"]]
    if not changes or (changes[-1] or "off") != mode:
        raise RuntimeError(f"Engine did not report switching to {mode}")
    spectrum = status.get("spectrum")
    if not plot:
        if spectrum is not None or not status["signal"]["peaks"]:
            raise RuntimeError("Expected a waveform without spectrum data")
    elif not spectrum or len(spectrum["bands"]) != 72:
        raise RuntimeError("Missing spectrum bands")
    elif mode == "off":
        peak = spectrum.get("peak_hz")
        if gain and (peak is None or abs(peak - 880) > 2):
            raise RuntimeError(f"Expected the stronger 880 Hz tone, measured {peak}")
        if not gain and (peak is not None or any(spectrum["bands"])):
            raise RuntimeError("Spectrum remained active after mute")


@contextlib.contextmanager
def tones(graph):
    # Each 100 ms buffer contains an integral number of periods in both lanes.
    data = array("f", (level * math.sin(2*math.pi*hz*i/RATE) for i in range(RATE // 10)
                       for hz, level in [(440, .12), (880, .22)])).tobytes()
    fmt = ("--raw", "--latency-msec=20", "--rate=48000", "--channels=2", "--format=float32le")
    with contextlib.ExitStack() as stack:
        source = graph.start(stack, "pacat", "-d", "test_input", *fmt, stdin=subprocess.PIPE)
        receiver = graph.start(stack, "parec", "-d", "orvia_microphone", *fmt, stdout=subprocess.PIPE)
        current = (0, None)

        def play():
            try:
                while True:
                    source.stdin.write(data)
            except BrokenPipeError:
                pass

        def record():
            nonlocal current
            while len(chunk := receiver.stdout.read(len(data))) == len(data):
                current = (current[0] + RATE // 10, array("f", chunk))

        threads = [threading.Thread(target=f, daemon=True) for f in (play, record)]
        for thread in threads:
            thread.start()
        try:
            wait(lambda: current[1] and max(current[1]) > .1, "No receiver audio")
            yield lambda: current
        finally:
            stop(source)
            stop(receiver)
            for thread in threads:
                thread.join(timeout=5)
                if thread.is_alive():
                    raise TimeoutError("Audio client did not stop")


def run(engine, label, cycles, rows):
    with tempfile.TemporaryDirectory() as root, contextlib.ExitStack() as stack:
        graph = Graph(Path(root), stack)
        graph.run("pactl", "load-module", "module-null-sink", "sink_name=test_headphones",
                  "rate=48000", "channels=2")
        state = Path(root, "orvia")
        state.mkdir()
        waveform, spectrum = state / "observe", state / "observe-spectrum"

        def configure(mode, gain, mono, monitor):
            settings = dict(input="pulseaudio:test_microphone", output="pulseaudio:orvia_output",
                            receiver="pulseaudio:orvia_microphone", monitor="pulseaudio:test_headphones",
                            check_updates_automatically=False, suppress_noise=mode != "off",
                            noise_method=mode if mode != "off" else "deepfilternet3",
                            gain_percent=gain, mixing="average" if mono else "stereo", monitor_enabled=monitor)
            (state / "edit").write_text(json.dumps(settings))
            (state / "edit").replace(state / "settings.json")

        configure(*STEPS[0])
        waveform.touch()
        process = graph.start(stack, engine.resolve(strict=True))
        status = state / "status.json"

        def report():
            if process.poll() is not None:
                raise RuntimeError("Engine exited early")
            return json.loads(status.read_text())

        try:
            wait(lambda: status.exists() and "Streaming" in report()["message"], "Engine did not connect")
            with tones(graph) as read:
                for cycle in range(cycles):
                    for step, config in enumerate(STEPS):
                        mode, gain, mono, monitor = config
                        configure(*config)
                        plot = (cycle + step) % 2 == 1
                        (spectrum if plot else waveform).touch()
                        (waveform if plot else spectrum).unlink(missing_ok=True)
                        start, _ = read()
                        time.sleep(4)
                        count, block = read()
                        if count - start < 3 * RATE:
                            raise RuntimeError("Too few receiver frames")
                        data = report()
                        check_controls(state, data, mode, gain, monitor, plot)
                        _, rss, pss = sample(process)
                        handles = len(list(Path(f"/proc/{process.pid}/fd").iterdir()))
                        rows.writerow([label, cycle + 1, step + 1, mode, gain, int(mono), int(monitor),
                                       "spectrum" if plot else "waveform", data["missing_frames"],
                                       data["dropped_frames"], rss, pss, handles, *levels(block, mode, gain, mono)])
                        if data["missing_frames"] or data["dropped_frames"]:
                            raise RuntimeError(f"Interrupted audio at cycle {cycle + 1}, step {step + 1}")
                    print(label, "cycle", cycle + 1, "frames", count, flush=True)
        finally:
            (state / f"stop-engine-{process.pid}").touch()
            if process.wait(timeout=10):
                raise RuntimeError("Engine failed to shut down")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("engine", type=Path)
    cli.add_argument("--reference", type=Path)
    cli.add_argument("--cycles", type=int, default=10)
    cli.add_argument("--output", type=Path, required=True)
    args = cli.parse_args()
    if args.cycles < 1:
        cli.error("--cycles must be positive")
    with args.output.open("x", newline="", encoding="utf-8") as output:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(COLUMNS.split(","))
        if args.reference:
            run(args.reference, "reference", args.cycles, writer)
        run(args.engine, "candidate", args.cycles, writer)


if __name__ == "__main__":
    main()
