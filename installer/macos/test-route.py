"""Run only on a disposable GitHub-hosted Mac. No physical devices or system defaults."""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile
import time

HAL = Path("/Library/Audio/Plug-Ins/HAL")
DRIVERS = {
    "BlackHole2ch": "57b540f27a3e29c37e310e01bee0fdfab76733087e47f997ef9dccf851400dcf",
    "BlackHole16ch": "57254e2f76cd40db7f3f715238b1a2cb2bd08819d38abf4087f2944f71a3641a",
}


def run(*args, **kwargs):
    return subprocess.run(args, check=True, timeout=90, **kwargs)


@contextmanager
def loops(work):
    # Expand signed packages without running installer scripts or creating receipts.
    for name, expected in DRIVERS.items():
        pkg = work / f"{name}-0.7.1.pkg"
        run("curl", "-fsSL", "--proto", "=https", "--retry", "2",
            f"https://existential.audio/downloads/{pkg.name}", "-o", pkg)
        if hashlib.sha256(pkg.read_bytes()).hexdigest() != expected:
            raise ValueError(f"Bad digest for {pkg.name}")
        run("pkgutil", "--check-signature", pkg)
        run("pkgutil", "--expand-full", pkg, work / name)
    installed = []
    try:
        for name in DRIVERS:
            dest = HAL / (name + ".driver")
            src = work / name / "BlackHole.pkg/Payload" / dest.name
            run("codesign", "--verify", "--strict", src)
            # mkdir must fail on a pre-existing device, including a symlink.
            run("sudo", "-n", "mkdir", "-m", "755", dest)
            installed.append(dest)
            run("sudo", "-n", "ditto", src, dest)
            run("sudo", "-n", "chown", "-R", "root:wheel", dest)
        run("sudo", "-n", "killall", "coreaudiod")
        yield
    finally:
        if installed:
            for dest in installed:
                subprocess.run(["sudo", "-n", "rm", "-rf", "--", dest], check=False)
            run("sudo", "-n", "killall", "coreaudiod")
            if any(os.path.lexists(dest) for dest in installed):
                raise RuntimeError("Temporary audio device cleanup failed")
            print("Removed temporary BlackHole drivers")


class MeasurementFailed(RuntimeError):
    """The probe has finished its take and is waiting for the engine to exit."""


def read_probe(probe, observe=None):
    deadline = time.monotonic() + 55
    while time.monotonic() < deadline:
        if observe:
            observe()
        if select.select([probe.stdout], [], [], .5)[0]:
            line = probe.stdout.readline()
            if line:
                if line.startswith("failed "):
                    raise MeasurementFailed(f"Tone measurement failed with status {line.split()[1]}")
                return line.strip()
            raise RuntimeError(f"Tone measurement failed with status {probe.wait(timeout=5)}")
    raise TimeoutError("Tone measurement timed out")


def test(engine, work, tone):
    """Return False only for two interrupted controls before the engine starts."""
    # Keep the same native clients alive across the control and both gains.
    with subprocess.Popen([tone, "--session"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as probe:
        try:
            response = read_probe(probe)
            if response == "unstable control" and probe.wait(timeout=5) == 7:
                return False
            if response != "ready":
                raise RuntimeError("Unexpected response from the tone generator")
            try:
                check_gain(engine, work, probe)
            except MeasurementFailed:
                # check_gain stopped the engine in its finally block. Keep
                # both probe clients alive for a direct control on failure.
                print(0, file=probe.stdin, flush=True)
                probe.wait(timeout=20)
                raise
            print(0, file=probe.stdin, flush=True)
            if probe.wait(timeout=5) != 0:
                raise RuntimeError(f"Tone generator exited with status {probe.returncode}")
            return True
        finally:
            if probe.poll() is None:
                probe.kill()


def check_gain(engine, work, probe):
    state = work / "Library/Application Support/Orvia"
    state.mkdir(parents=True)
    settings = {"input": "coreaudio:BlackHole16ch_UID", "output": "coreaudio:BlackHole2ch_UID",
                "gain_percent": 100, "suppress_noise": False}
    (state / "settings.json").write_text(json.dumps(settings))
    lease = state / "observe-summary"
    status = state / "status.json"
    lease.touch()
    process = subprocess.Popen([engine], env=dict(os.environ, HOME=str(work), ORVIA_AUDIO_TRACE="1"))
    try:
        for _ in range(80):
            lease.touch()
            if process.poll() is not None:
                raise RuntimeError("The packaged engine exited early")
            if status.exists():
                report = json.loads(status.read_text())
                if report["message"].startswith("Streaming"):
                    started = report.get("stream_started")
                    if not started:
                        raise RuntimeError("The engine did not identify the active stream")
                    break
            time.sleep(.25)
        else:
            raise RuntimeError((state / "engine-log.txt").read_text())

        def measure():
            gain = settings["gain_percent"]
            lease.touch()
            previous = None

            def observe():
                nonlocal previous
                lease.touch()
                report = json.loads(status.read_text())
                if process.poll() is not None or not report["message"].startswith("Streaming"):
                    raise RuntimeError("Engine lost the route during the tone")
                # Reopening a route can reset both counters without changing
                # its name. Both gains must come from the same open stream.
                if report.get("stream_started") != started:
                    raise RuntimeError("Engine reopened the route during the gain test")
                counts = report["missing_frames"], report["dropped_frames"]
                if counts != previous:
                    print(f"Gain {gain}%, engine missing {counts[0]}, dropped {counts[1]}", flush=True)
                    if any(counts):
                        print("::warning::The engine reported a buffer interruption", flush=True)
                    previous = counts

            print(gain, file=probe.stdin, flush=True)
            level = float(read_probe(probe, observe))
            observe()
            return level

        normal = measure()
        settings["gain_percent"] = 50
        (state / "edit").write_text(json.dumps(settings))
        (state / "edit").replace(state / "settings.json")
        lease.touch()
        time.sleep(1)
        quiet = measure()
        if not .45 < quiet / normal < .55:
            raise AssertionError(f"Expected half amplitude, got {quiet / normal:.4f}")
        print(f"Recorded through the virtual microphone. Gain ratio {quiet / normal:.4f}")
    finally:
        (state / f"stop-engine-{process.pid}").touch()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise
        assert process.returncode == 0


def interrupted(*_):
    raise KeyboardInterrupt


def require_fresh_host():
    # Called only after driver cleanup. The replacement job has no further
    # handoff and must complete both gains on the same packaged build.
    if os.getenv("ORVIA_ALLOW_FRESH_HOST") != "1":
        raise RuntimeError("Two direct controls were interrupted before engine startup")
    with Path(os.environ["GITHUB_OUTPUT"]).open("a", encoding="utf-8") as output:
        print("fresh_host=true", file=output)
    print("::warning::Two direct controls were interrupted. A fresh Mac must measure this package.")


if __name__ == "__main__":
    if sys.platform != "darwin" or os.getenv("RUNNER_ENVIRONMENT") != "github-hosted":
        raise SystemExit("The driver test requires an ephemeral macOS runner")
    signal.signal(signal.SIGTERM, interrupted)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        # Artifacts lose their executable bits. Use the same universal
        # binaries on each host without invoking the compiler on a fresh VM.
        for name in ("test-tone", "tone"):
            run("install", "-m", "755", Path("target/mac-probes") / name, work / name)
        # The negative cases deliberately produce warnings for bad signals.
        run(work / "test-tone", stderr=subprocess.PIPE)
        tone = work / "tone"
        with loops(work):
            for _ in range(40):
                if subprocess.run([tone, "--check"], timeout=10).returncode == 0:
                    break
                time.sleep(.5)
            else:
                raise RuntimeError("Both virtual loops must be available")
            measured = test(Path(sys.argv[1]).resolve(strict=True), work, tone)
        if not measured:
            require_fresh_host()
