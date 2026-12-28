"""Link Blood's release IR for macOS 13, including the Intel build on arm64."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

APPLE = Path(__file__).resolve().parent
NATIVE = "AppKit AudioToolbox CoreAudio CoreFoundation CoreServices"
UI = "Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers Carbon CoreVideo IOSurface"
WAITS = {
    b"wait_on_address",
    b"wait_on_address_with_timeout",
    b"wake_by_address_all",
    b"wake_by_address_any",
}


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def compile_ir(ir, arch, output, mixer, *, fallback=False):
    target = f"--target={arch}-apple-macosx13.0"
    manifest = (ir / "MANIFEST.txt").read_text().splitlines()
    if manifest[0] != "schema: b2.seed.ir.v1":
        raise ValueError("Review the new Blood IR format before packaging")
    files = []
    flags = []
    for line in manifest:
        if line.startswith(("cflags: ", "native-cflags: ")):
            args = shlex.split(line.split(": ", 1)[1])
            # Both the LLVM IR and the C/ObjC translation units need the same floor.
            args = [arg for arg in args if not arg.startswith("--target=")]
            if line.startswith("cflags: "):
                flags = args
            else:
                native = args
        elif line.startswith("native-src: "):
            name = line.split()[1]
            files.append((ir / name, native + ["-Werror=unguarded-availability-new"]))
        elif re.match(r"^[0-9]{4}-[^ ]+\.ll ", line):
            files.append((ir / line.split()[0], flags))
    if not flags or not files:
        raise ValueError("Incomplete Blood IR manifest")
    files.append((APPLE / "wait.c", ["-O3", "-std=c23"] + (["-DORVIA_TEST_WAIT"] if fallback else [])))

    def compile_file(job):
        index, (src, options) = job
        obj = ir / f"unit-{index}.o"
        if src.suffix == ".ll":
            # Only route the four runtime imports through the compatibility
            # layer. Leave the generated files and installed toolchain intact.
            data = src.read_bytes()
            used = set(re.findall(rb"@os_sync_(\w+)\(", data))
            if not used <= WAITS:
                raise ValueError(f"Unhandled OS synchronization imports: {used - WAITS}")
            for symbol in used:
                data = data.replace(b"@os_sync_" + symbol + b"(", b"@orvia_sync_" + symbol + b"(")
            run("clang", target, *options, "-c", "-x", "ir", "-", "-o", obj, input=data)
        else:
            run("clang", target, *options, "-c", src, "-o", obj)
        return obj

    jobs = int(os.environ.get("BLOOD_JOBS", "4"))
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_file, enumerate(files)))
    link = ["-Wl,-dead_strip", "-lm"]
    if mixer:
        link += ["-lcurl"]
    for name in (NATIVE + (" " + UI if mixer else "")).split():
        link.extend(["-framework", name])
    run("clang", target, *objects, *link, "-o", output)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("arch", choices=["arm64", "x86_64"])
    cli.add_argument("--test-fallback", action="store_true")
    opts = cli.parse_args()
    arch = opts.arch
    target = "macos-x64" if arch == "x86_64" else "aarch64-apple-darwin"
    dest = Path("target") / ("fallback" if opts.test_fallback else "release") / arch
    dest.mkdir(parents=True, exist_ok=True)
    for entry, binary in [("engine.main", "orvia-engine"), ("orvia.main", "orvia")]:
        with tempfile.TemporaryDirectory() as tmp:
            ir = Path(tmp) / "ir"
            run("blood", "--frozen", "build", entry, "--target", target, "--emit", "ir", "-o", ir)
            compile_ir(ir, arch, dest / binary, entry == "orvia.main", fallback=opts.test_fallback)


if __name__ == "__main__":
    main()
