"""Compare macOS engine startup with missing devices and a status observer."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def sample(process):
    # Darwin ps gives mm:ss.cc of user and system CPU, RSS in KiB.
    value = subprocess.check_output(["ps", "-p", str(process.pid), "-o", "time=,rss="],
                                    text=True, timeout=5)
    cpu, resident = value.split()
    minutes, seconds = cpu.split(":")
    return int(minutes)*60 + float(seconds), int(resident)


def trial(engine, duration):
    with tempfile.TemporaryDirectory() as home:
        state = Path(home) / "Library/Application Support/Orvia"
        state.mkdir(parents=True)
        (state / "settings.json").write_text(json.dumps({
            "input": "coreaudio:orvia-test-missing-input",
            "output": "coreaudio:orvia-test-missing-output",
            "check_updates_automatically": False,
        }))
        status = state / "status.json"
        lease = state / "observe"
        lease.touch()
        start = time.monotonic()
        process = subprocess.Popen([engine], env=dict(os.environ, HOME=home))
        try:
            while not status.exists():
                if time.monotonic()-start > 15 or process.poll() is not None:
                    raise RuntimeError("No status report")
                time.sleep(.001)
            report = status.read_bytes()
            ready = time.monotonic()-start
            message = json.loads(report)["message"]
            if "disconnected" not in message:
                raise RuntimeError(f"Unexpected state {message}")
            # Time the tray initialization separately from the steady state.
            at_report, _ = sample(process)
            started = time.monotonic()
            time.sleep(2)
            initial, _ = sample(process)
            begin = time.monotonic()
            for _ in range(duration*2):
                lease.touch()
                time.sleep(.5)
            final, rss = sample(process)
            elapsed = time.monotonic()-begin
            if json.loads(status.read_bytes())["message"] != message or not final >= initial >= at_report:
                raise RuntimeError("Engine changed state")
            return dict(ready_ms=round(1000*ready, 3), rss_kib=rss,
                        settling_cpu_ms=round(1000*(initial-at_report)), settling_ms=round(1000*(begin-started), 3),
                        cpu_ms=round(1000*(final-initial)), interval_ms=round(1000*elapsed, 3))
        finally:
            (state / f"stop-engine-{process.pid}").touch()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
                raise
            if process.returncode:
                raise RuntimeError(f"Engine exited with status {process.returncode}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("reference", type=Path)
    p.add_argument("candidate", type=Path)
    p.add_argument("--rounds", type=int, default=10)
    p.add_argument("--seconds", type=int, default=10)
    p.add_argument("--output", type=Path)
    args = p.parse_args()
    if sys.platform != "darwin" or args.rounds < 1 or args.seconds < 1:
        p.error("Use macOS with a positive round count and duration")
    results = []
    for i in range(args.rounds+1):
        order = ["reference", "candidate"]
        for name in (order if i % 2 else reversed(order)):
            exe = getattr(args, name).resolve(strict=True)
            row = trial(exe, args.seconds if i else 1)
            if i:
                results.append(dict(build=name, round=i, **row))
                print(name, i, row, flush=True)
    if args.output:
        args.output.write_text(json.dumps(results, indent=2)+"\n")


if __name__ == "__main__":
    main()
