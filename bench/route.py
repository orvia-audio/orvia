"""Compare two installed Linux engines in a disposable PipeWire graph.

Requires an X display, session bus and the installed Orvia PipeWire config.
The two engine paths can point to separate release builds. Only virtual
sources and sinks are selected. No recording is retained.
"""
import argparse
from array import array
import contextlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import time


def wait(predicate, message):
    stop = time.monotonic() + 15
    while time.monotonic() < stop:
        if predicate():
            return
        time.sleep(.05)
    raise RuntimeError(message)


def stop(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
            raise


def sample(process):
    proc = Path(f"/proc/{process.pid}")
    fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
    seconds = (int(fields[11])+int(fields[12])) / os.sysconf("SC_CLK_TCK")
    memory = (proc / "smaps_rollup").read_text().splitlines()
    sizes = {k: int(v.split()[0]) for k, v in (line.split(":", 1) for line in memory[1:])}
    return seconds, sizes["Rss"], sizes["Pss"]


class Graph:
    def __init__(self, work, stack):
        self.work = work
        self.env = dict(os.environ, HOME=str(work), XDG_RUNTIME_DIR=str(work),
                        XDG_DATA_HOME=str(work), XDG_CONFIG_HOME=str(work / ".config"),
                        PIPEWIRE_RUNTIME_DIR=str(work), PIPEWIRE_REMOTE="pipewire-0",
                        PULSE_SERVER=f"unix:{work}/pulse/native")
        for key in ("PIPEWIRE_CORE", "PIPEWIRE_CONFIG_NAME", "PIPEWIRE_CONFIG_DIR", "PULSE_SINK", "PULSE_SOURCE"):
            self.env.pop(key, None)
        self.start(stack, "pipewire")
        wait(lambda: (work / "pipewire-0").is_socket(), "No PipeWire socket")
        self.start(stack, "wireplumber")
        self.start(stack, "pipewire-pulse")
        wait(lambda: (work / "pulse/native").is_socket(), "No Pulse socket")
        wait(lambda: "orvia_microphone" in self.run("pactl", "list", "short", "sources"),
             "Install the Orvia PipeWire configuration first")
        self.run("pactl", "load-module", "module-null-sink", "sink_name=test_input", "rate=48000", "channels=2")
        self.run("pactl", "load-module", "module-remap-source", "master=test_input.monitor",
                 "source_name=test_microphone", "channels=2")

    def run(self, *args):
        return subprocess.check_output(args, env=self.env, text=True, timeout=10)

    def start(self, stack, *args, **options):
        p = subprocess.Popen(args, env=self.env, **options)
        stack.callback(stop, p)
        return p

    def recorder(self, stack):
        # One clock and one recording. Left is the source presented to the
        # engine, right is the source presented to a receiving app.
        output = self.work / "stereo.raw"
        file = stack.enter_context(output.open("wb"))
        proc = self.start(stack, "pw-cat", "-r", "--target", "0", "--rate", "48000",
                          "--format", "f32", "--channels", "2", "--channel-map", "stereo",
                          "-P", '{ node.name = "route-tap" }', "-", stdout=file)
        wait(lambda: "route-tap:input_FR" in self.run("pw-link", "-i"), "No capture ports")
        for source, channel in (("test_microphone", "FL"), ("orvia_microphone", "FR")):
            self.run("pw-link", source + ":capture_FL", "route-tap:input_" + channel)
        return proc, output

    def trial(self, exe, mode, mixer):
        state = self.work / "orvia"
        state.mkdir(exist_ok=True)
        status = state / "status.json"
        status.unlink(missing_ok=True)
        settings = dict(input="pulseaudio:test_microphone", output="pulseaudio:orvia_output",
                        suppress_noise=mode != "off", noise_method="deepfilternet3" if mode == "off" else mode,
                        check_updates_automatically=False, gain_percent=100)
        (state / "settings.json").write_text(json.dumps(settings))
        lease = state / "observe-summary"
        lease.touch()
        with contextlib.ExitStack() as stack:
            engine = self.start(stack, exe)

            def ready():
                if engine.poll() is not None:
                    raise RuntimeError(f"Engine exited with status {engine.returncode}")
                return status.exists() and "Streaming" in json.loads(status.read_text())["message"]

            try:
                wait(ready, "Engine did not start streaming")
            except RuntimeError:
                if status.exists():
                    print(json.loads(status.read_text())["message"])
                raise
            lease.unlink()
            processes = {"engine": engine}
            if mixer:
                processes["mixer"] = self.start(stack, exe.with_name("orvia"))
                wait(lambda: (state / "observe-window-waveform").exists(), "No waveform observer")
                window = self.run("xdotool", "search", "--onlyvisible", "--name", "^Orvia$").splitlines()[0]
                self.run("xdotool", "windowsize", "--sync", window, "830", "610")
                self.run("xdotool", "windowactivate", "--sync", window)
            else:
                wait(lambda: not status.exists(), "Engine still reporting while hidden")
            recorder, out = self.recorder(stack)
            time.sleep(.6)
            with (self.work / ("pulses" if mode == "off" else "voice")).open("rb") as clip:
                player = self.start(stack, "pacat", "-d", "test_input", "--latency-msec=20", "--raw",
                                    "--format=float32le", "--channels=2", "--rate=48000", stdin=clip)
                time.sleep(2)
                begin = time.monotonic()
                cpu = {key: sample(p)[0] for key, p in processes.items()}
                time.sleep(10)
                if mixer:
                    if not (state / "observe-window-waveform").exists():
                        raise RuntimeError("Mixer stopped requesting waveform data")
                    report = json.loads(status.read_text())
                    if not report["signal"]["peaks"]:
                        raise RuntimeError("No waveform data")
                result = {}
                for key, p in processes.items():
                    if p.poll() is not None or player.poll() is not None:
                        raise RuntimeError(f"{key} or player stopped during measurement")
                    used, rss, pss = sample(p)
                    result[key] = dict(cpu_percent=100*(used-cpu[key])/(time.monotonic()-begin),
                                       rss_kib=rss, pss_kib=pss)
                if player.wait(timeout=10):
                    raise RuntimeError("Audio generator failed")
            time.sleep(.4)
            if recorder.poll() is not None:
                raise RuntimeError("Recorder failed")
            stop(recorder)
            if not mixer:
                # Ask for counters only after the measurement interval.
                lease.touch()
                wait(ready, "Lost route while measuring")
            report = json.loads(status.read_text())
            for key in ("missing_frames", "dropped_frames"):
                result[key] = report[key]
            if mixer:
                (state / "close-window").touch()
                if processes["mixer"].wait(timeout=10):
                    raise RuntimeError("Mixer failed")
            (state / f"stop-engine-{engine.pid}").touch()
            if engine.wait(timeout=10):
                raise RuntimeError("Engine failed")
            recording = array("f", out.read_bytes())
            if (len(recording) < 14*48000*2 or not all(map(math.isfinite, recording))
                    or max(map(abs, recording[1::2])) < .001):
                raise ValueError("Missing signal from the virtual microphone")
            if mode == "off":
                result["delay_ms"] = pulse_delays(recording)
        return result


def pulse_delays(recording):
    offsets = []
    for channel in range(2):
        events = []
        last = -48000
        for i, x in enumerate(recording[channel::2]):
            if abs(x) > .1:
                if i-last > 24000:
                    events.append(i)
                last = i
        if len(events) != 14:
            raise ValueError(f"Lost a reference pulse on channel {channel}, got {len(events)}")
        offsets.append(events)
    return [(b-a)/48 for a, b in zip(*offsets)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--mixer", action="store_true", help="also display the waveform in each sibling mixer")
    parser.add_argument("--rounds", type=int, default=4)
    parser.add_argument("--modes", nargs="+", default=["off", "deepfilternet3", "rnnoise", "webrtc"],
                        choices=["off", "deepfilternet3", "rnnoise", "webrtc"])
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    with tempfile.TemporaryDirectory() as temp, contextlib.ExitStack() as stack:
        work = Path(temp)
        source = Path(__file__).resolve().parents[1] / "docs/samples/keyboard-original.flac"
        subprocess.run(["ffmpeg", "-v", "error", "-i", source, "-ar", "48000",
                        "-ac", "2", "-f", "f32le", work / "voice"], check=True)
        pulse = array("f", (.25*math.sin(2*math.pi*440*i/48000) if 12000 <= i < 24000 else 0
                            for i in range(48000) for _ in range(2)))
        (work / "pulses").write_bytes(pulse.tobytes()*14)
        graph = Graph(work, stack)
        if args.mixer:
            graph.start(stack, "openbox", "--sm-disable")
            wait(lambda: "window id #" in graph.run("xprop", "-root", "_NET_SUPPORTING_WM_CHECK"),
                 "No window manager")
        all_rows = []
        for mode in args.modes:
            for i in range(args.rounds):
                order = ["reference", "candidate"]
                for name in (reversed(order) if i%2 else order):
                    result = graph.trial(getattr(args, name).resolve(strict=True), mode, args.mixer)
                    row = dict(build=name, mode=mode, round=i+1, **result)
                    all_rows.append(row)
                    ms = statistics.median(result["delay_ms"]) if mode == "off" else None
                    print(name, mode, i+1, result["engine"], result.get("mixer", ""), ms or "", flush=True)
                    if args.output:
                        args.output.write_text(json.dumps(all_rows, indent=2)+"\n")


if __name__ == "__main__":
    main()
