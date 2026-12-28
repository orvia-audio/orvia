"""Link the desktop with the portability fixes for macOS 13 and Linux Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

INSTALLER = Path(__file__).resolve().parent
APPLE = INSTALLER / "macos"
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


def read_manifest(ir):
    """Use the pinned compiler's flags for each group of compilation units."""
    lines = (ir / "MANIFEST.txt").read_text().splitlines()
    if lines[0] != "schema: b2.seed.ir.v1":
        raise ValueError("Review the new Blood IR format before packaging")
    files = []
    flags = native = None
    for line in lines:
        if line.startswith("cflags: "):
            flags = shlex.split(line.split(": ", 1)[1])
        elif line.startswith("native-cflags: "):
            native = shlex.split(line.split(": ", 1)[1])
        elif line.startswith("native-src: "):
            files.append((ir / line.split()[1], native))
        elif re.match(r"^[0-9]{4}-[^ ]+\.ll ", line):
            files.append((ir / line.split()[0], flags))
    if not files or not flags or any(not opts for _, opts in files):
        raise ValueError("Incomplete Blood IR manifest")
    return files


def compile_units(files, compile_file):
    jobs = int(os.environ.get("BLOOD_JOBS", "4"))
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        return list(pool.map(compile_file, enumerate(files)))


def compile_apple(ir, work, arch, output, mixer, *, fallback=False):
    target = f"--target={arch}-apple-macosx13.0"
    files = read_manifest(ir)
    files.append((APPLE / "wait.c", ["-O3", "-std=c23"] + (["-DORVIA_TEST_WAIT"] if fallback else [])))

    def compile_file(job):
        index, (src, flags) = job
        options = [arg for arg in flags if not arg.startswith("--target=")]
        obj = work / f"unit-{index}.o"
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
            run("clang", target, *options, "-Werror=unguarded-availability-new", "-c", src, "-o", obj)
        return obj

    objects = compile_units(files, compile_file)
    link = ["-Wl,-dead_strip", "-lm"]
    if mixer:
        link += ["-lcurl"]
    for name in (NATIVE + (" " + UI if mixer else "")).split():
        link.extend(["-framework", name])
    run("clang", target, *objects, *link, "-o", output)


def compile_linux(ir, output):
    # Vulkan devices without half conversions reject unpack2x16float at shader
    # validation, leaving a blank mixer. Change only the copy in this build.
    shader, = ir.glob("native/*/linux/shaders.wgsl.inc")
    data = shader.read_bytes()
    if hashlib.sha256(data).hexdigest() != "c7571752db275292160e40c65b508c84b88c2f672f300d7beba2a9753e760c2b":
        raise ValueError("Review the half conversion in the new UI shader")
    helper = (INSTALLER / "linux/unpack.wgsl").read_bytes()
    shader.write_bytes(data.replace(b"unpack2x16float(", b"orvia_half_pair(") + b"\n" + helper)

    cc = os.environ.get("BLOOD_CC", "clang-20")

    def compile_file(job):
        index, (src, options) = job
        obj = ir / f"unit-{index}.o"
        if src.parent == shader.parent:
            options = [*options, "-I", src.parent, "-I", src.parent / "third_party", "-I", src.parent.parent / "mac"]
        run(cc, *options, "-c", src, "-o", obj)
        return obj

    objects = compile_units(read_manifest(ir), compile_file)
    run(cc, "-fuse-ld=lld-20", "-Wl,--gc-sections", "-Wl,-z,noexecstack", "-Wl,-z,relro,-z,now",
        "-s", *objects, "-lpulse", "-lcurl", "-lwayland-client", "-lxkbcommon", "-lxcb", "-lxcb-randr",
        "-lwgpu_native", "-lharfbuzz", "-lfontconfig", "-lfreetype", "-pthread", "-lm",
        "-ldl", "-o", output)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("arch", choices=["arm64", "x86_64", "linux", "linux-snapshots"])
    cli.add_argument("--test-fallback", action="store_true")
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--emit-ir", action="store_true", help="Stage Apple IR for the Intel Mac build")
    mode.add_argument("--from-ir", action="store_true", help="Link already staged Apple IR")
    opts = cli.parse_args()
    arch = opts.arch
    if arch.startswith("linux"):
        if opts.test_fallback or opts.emit_ir or opts.from_ir:
            cli.error("IR staging and fallback testing require a macOS target")
        snapshots = arch == "linux-snapshots"
        entry = "orvia.snapshots.main" if snapshots else "orvia.main"
        output = Path("target/orvia-snapshot" if snapshots else "target/release/orvia")
        output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory() as tmp:
            ir = Path(tmp) / "ir"
            run("blood", "--frozen", "build", entry, "--emit", "ir", "-o", ir)
            compile_linux(ir, output)
        return
    if opts.test_fallback and opts.emit_ir:
        cli.error("The fallback is selected at link time")
    target = "x86_64-apple-darwin" if arch == "x86_64" else "aarch64-apple-darwin"
    dest = Path("target") / ("fallback" if opts.test_fallback else "release") / arch
    dest.mkdir(parents=True, exist_ok=True)
    for entry, binary in [("engine.main", "orvia-engine"), ("orvia.main", "orvia")]:
        with tempfile.TemporaryDirectory() as tmp:
            parent = Path("target/apple-ir") / arch if opts.emit_ir or opts.from_ir else Path(tmp)
            parent.mkdir(parents=True, exist_ok=True)
            ir = parent / binary
            if not opts.from_ir:
                run("blood", "--frozen", "build", entry, "--target", target, "--emit", "ir", "-o", ir)
            if opts.emit_ir:
                continue
            if (ir / "MANIFEST.txt").read_text().splitlines()[1:3] != [f"entry: {entry}", f"target: {target}"]:
                raise ValueError(f"Wrong entry or target in {ir}")
            compile_apple(ir, Path(tmp), arch, dest / binary, entry == "orvia.main", fallback=opts.test_fallback)


if __name__ == "__main__":
    main()
