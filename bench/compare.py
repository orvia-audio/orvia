"""Measure DSP block time and compare PCM and meters without shifting either stream.

Each executable accepts an input file, an output file, a case, and optionally
'unmetered'. Input and output are interleaved stereo f32le at 48 kHz. The
optional .meters file has five f32le numbers per block. Stdout gives p50 and
p99 in nanoseconds after 100 warmup blocks. Both sides run in new processes.
"""
import argparse
from array import array
import hashlib
import json
import math
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile

SAMPLES = Path(__file__).resolve().parents[1] / "docs/samples"
BLOCK = 960
CASES = {
    "keyboard": "off off-tone dfn dfn-limit dfn-dry dfn-ramp rnnoise webrtc",
    "air-conditioner": "dfn rnnoise webrtc",
    "stereo": "off-tone off-average-tone dfn dfn-average dfn-limit dfn-ramp rnnoise rnnoise-average webrtc webrtc-average",
    "split": "dfn dfn-ramp rnnoise webrtc",
    "silence": "dfn rnnoise webrtc",
}


def pin(cpu):
    if cpu is None:
        return
    if sys.platform == "win32":
        import ctypes
        if not 0 <= cpu < 64:
            raise ValueError("Use a logical CPU within the current processor group")
        kernel = ctypes.windll.kernel32
        if not kernel.SetProcessAffinityMask(ctypes.c_void_p(-1), ctypes.c_size_t(1 << cpu)):
            raise ctypes.WinError()
    elif hasattr(os, "sched_setaffinity"):
        os.sched_setaffinity(0, {cpu})
    else:
        raise ValueError("CPU pinning unavailable on this platform")


def decode(name):
    return array("f", subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", SAMPLES / (name + ".flac"),
        "-ar", "48000", "-ac", "2", "-f", "f32le", "pipe:1",
    ]))


def make_inputs(work, inputs):
    def read(name):
        if inputs:
            return array("f", (inputs / (name + ".raw")).read_bytes())
        return decode(name + "-original")

    keyboard, air = read("keyboard"), read("air-conditioner")
    for samples in (keyboard, air):
        if len(samples) != 1400 * BLOCK or samples[0::2] != samples[1::2]:
            raise ValueError("Expected 14 seconds of identical left/right audio")
    stereo = keyboard[:]
    stereo[1::2] = air[1::2]
    split = keyboard[:]
    for start, end in [(205, 535), (1200, 1300)]:
        split[start*BLOCK:end*BLOCK] = stereo[start*BLOCK:end*BLOCK]
    for start, end, zero in [(601, 695, -0.0), (704, 760, 0.0)]:
        split[start*BLOCK:end*BLOCK] = array("f", [0, zero]) * ((end-start)*480)
    split[930*BLOCK:975*BLOCK:2] = array("f", [0]) * (45*480)
    hashes = {}
    for name, samples in zip(CASES, (keyboard, air, stereo, split, array("f", [0])*len(stereo))):
        data = samples.tobytes()
        hashes[name] = hashlib.sha256(data).hexdigest()
        (work / name).write_bytes(data)
    return hashes


# Windows x64 measurements of feeab542 with the checked-in, quantized
# inputs. The published listening examples are already delay-compensated.
# Keep the alignment fixed so a change in filter latency fails the check.
# Each tuple gives the delay in frames, then the noise reduction in dB
# from 1–2 seconds on keyboard and air conditioner respectively.
LISTENING = {
    "deepfilternet3": (1440, 30.46, 46.64),
    "rnnoise": (480, 38.88, 50.42),
    "webrtc": (330, 23.15, 17.68),
}


def verify(work, exe):
    result = []
    for i, name in enumerate(("keyboard", "air-conditioner")):
        source = work / name
        raw = array("f", source.read_bytes())[::2]
        before = sum(x*x for x in raw[48000:96000])
        for method, (delay, *reference) in LISTENING.items():
            mode = "dfn" if method == "deepfilternet3" else method
            out = work / "rendered"
            render(exe, source, mode, True, out)
            stereo = array("f", out.read_bytes())
            if stereo[::2] != stereo[1::2] or not all(-1 <= v <= 1 for v in stereo):
                raise ValueError(f"Invalid mono output from {name}/{method}")
            actual = stereo[2*delay::2]
            published = decode(name + "-" + method)[::2]
            if len(raw) != len(published):
                raise ValueError(f"Unexpected length of {name}/{method}")
            published = published[:len(actual)]
            noise = sum(x*x for x in actual[48000:96000])
            signal = sum(x*x for x in published)
            error = sum((a-b)**2 for a, b in zip(actual, published))
            reduction = 10*math.log10(before / max(noise, 1e-30))
            snr = 10*math.log10(signal / max(error, 1e-30))
            print(f"{name} {method}: {reduction:.2f} dB noise reduction, {snr:.2f} dB SNR vs. listening sample")
            if abs(reduction - reference[i]) > .1 or snr < 28:
                raise ValueError(f"Unexpected output at the original delay for {name}/{method}")
            result.append(dict(source=name, mode=method, delay_frames=delay, reduction_db=reduction,
                               listening_snr_db=snr))
    return result


def render(exe, source, mode, observe, out):
    # Reused paths must never make a missing render look successful.
    out.unlink(missing_ok=True)
    meters = out.with_name(out.name + ".meters")
    meters.unlink(missing_ok=True)
    args = [exe, source, out, mode]
    if not observe:
        args.append("unmetered")
    times = list(map(int, subprocess.check_output(args, text=True, timeout=90).split()))
    if len(times) != 2 or not 0 < times[0] <= times[1]:
        raise ValueError(f"Invalid timing from {exe} for {mode}")
    if out.stat().st_size != source.stat().st_size:
        raise ValueError(f"Wrong output length for {mode}")
    if observe and meters.stat().st_size != 1400*5*4:
        raise ValueError(f"Wrong number of meter readings for {mode}")
    return times


def difference(old, new):
    a, b = (array("f", path.read_bytes()) for path in (old, new))
    if not a or len(a) != len(b):
        raise ValueError("Mismatched output lengths")
    squared = sum((x-y)**2 for x, y in zip(a, b))
    if not math.isfinite(squared):
        raise ValueError("Non-finite output")
    if squared == 0:
        return {"max": 0, "rms": 0, "snr_db": None}
    peak = max(abs(x-y) for x, y in zip(a, b))
    energy = sum(x*x for x in a)
    return {"max": peak, "rms": math.sqrt(squared/len(a)),
            "snr_db": 10*math.log10(energy/squared) if energy else None}


def compare(work, builds):
    result = []
    for source, modes in CASES.items():
        for mode in modes.split():
            for i, exe in enumerate(builds):
                out = work / str(i)
                render(exe, work / source, mode, True, out)
                if source in ("split", "stereo"):
                    render(exe, work / source, mode, False, work / "unmetered")
                    if out.read_bytes() != (work / "unmetered").read_bytes():
                        raise ValueError(f"Meters changed {source}/{mode} on {exe}")
            pcm = difference(work / "0", work / "1")
            meters = difference(work / "0.meters", work / "1.meters")
            result.append(dict(source=source, mode=mode, pcm=pcm, meters=meters))
            print(f"{source:16} {mode:18} peak {pcm['max']:.4g}  RMS {pcm['rms']:.4g}  meters {meters['max']:.4g}", flush=True)
    return result


def verify_pairs(pairs):
    # Limits apply to the 14 s fixtures alone. The independent synthetic tests
    # include larger transients and have their own per-filter tolerances.
    for row in pairs:
        name, mode = row["source"], row["mode"]
        exact = name == "silence" or mode.startswith("off") or mode == "dfn-dry"
        for key in ("pcm", "meters"):
            delta = row[key]
            if delta["max"] > (0 if exact else 1e-5) or (
                delta["max"] and (delta["snr_db"] is None or delta["snr_db"] < 100)
            ):
                raise ValueError(f"{name}/{mode} {key} outside reference tolerance: {delta}")


def measure(work, builds, rounds):
    result = []
    for source in ("keyboard", "stereo"):
        for mode in ("off", "off-tone", "dfn", "rnnoise", "webrtc"):
            for observe in (False, True):
                runs = [[] for _ in builds]
                for r in range(rounds):
                    order = range(len(builds))
                    for i in (order if r % 2 == 0 else reversed(order)):
                        runs[i].append(render(builds[i], work / source, mode, observe, work / "timed"))
                summary = [[median(col) for col in zip(*row)] for row in runs]
                result.append(dict(source=source, mode=mode, metered=observe, runs_ns=runs, medians_ns=summary))
                times = "  ".join(f"{m/1000:.2f}/{p/1000:.2f} us" for m, p in summary)
                print(f"{source:8} {mode:10} {'metered' if observe else 'hidden ':7}  {times}", flush=True)
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("measure", type=Path)
    p.add_argument("--reference", type=Path)
    p.add_argument("--inputs", type=Path, help="Use decoded keyboard.raw and air-conditioner.raw")
    p.add_argument("--pin", type=int, help="Pin to one Windows or Linux logical CPU")
    p.add_argument("--verify", action="store_true", help="Check sample delays, noise reduction and any paired output")
    p.add_argument("--rounds", default=8, type=int, help="Timing runs per build, or zero for comparison only")
    p.add_argument("--output", type=Path, help="Save all paired timings and error measurements as JSON")
    args = p.parse_args()
    if args.rounds < 0 or not (args.reference or args.verify or args.rounds):
        p.error("Provide a reference, verify the samples, or request timing runs")
    if sys.byteorder != "little" or array("f").itemsize != 4:
        p.error("This test needs a little-endian host with 32-bit floats")
    pin(args.pin)
    builds = [exe.resolve(strict=True) for exe in (args.reference, args.measure) if exe]
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        data = {"inputs_sha256": make_inputs(work, args.inputs), "cpu": args.pin,
                "builds_sha256": [hashlib.sha256(path.read_bytes()).hexdigest() for path in builds]}
        if args.verify:
            data["listening"] = verify(work, builds[-1])
        if args.reference:
            data["comparisons"] = compare(work, builds)
            if args.verify:
                verify_pairs(data["comparisons"])
        if args.rounds:
            data["timings"] = measure(work, builds, args.rounds)
    if args.output:
        args.output.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
