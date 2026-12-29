#!/bin/bash
set -euo pipefail
[[ "$(uname -s)" == Darwin && "${RUNNER_ENVIRONMENT:-}" == github-hosted ]]
python3 tools/prepare.py
tar -xzf target/diagnose/apple-ir.tar.gz -C target/diagnose
clang -O2 -std=c23 -Wall -Wextra -Werror installer/macos/tone.c -framework CoreAudio -framework CoreFoundation -o probe
python3 -u - <<'PY'
from installer.compile import compile_apple, read_manifest
from pathlib import Path
import platform, tempfile
arch = platform.machine()
ir = Path("target/diagnose/apple-ir") / arch / "orvia-engine"
def build(name):
    with tempfile.TemporaryDirectory() as tmp:
        compile_apple(ir, Path(tmp), arch, Path(name), False)
unit, = [p for p, _ in read_manifest(ir) if p.suffix == ".c" and "apple->priority=pthread_override" in p.read_text()]
full = unit.read_text()
call = "apple->priority=pthread_override_qos_class_start_np(pthread_self(),QOS_CLASS_USER_INTERACTIVE,0);"
assert full.count(call) == 1
build("active")
unit.write_text(full.replace(call, "apple->priority=NULL;"))
build("ordinary")
assert Path("ordinary").read_bytes() != Path("active").read_bytes()
PY
python3 -u - <<'PY'
import os, pathlib, runpy, signal, subprocess, sys, tempfile, time
if sys.platform != "darwin" or os.environ.get("RUNNER_ENVIRONMENT") != "github-hosted":
    raise SystemExit("Requires disposable macOS runner")
route = runpy.run_path("installer/macos/test-route.py")
signal.signal(signal.SIGTERM, route["interrupted"])
probe = pathlib.Path("probe").resolve()
errors = []
with tempfile.TemporaryDirectory() as tmp:
    work = pathlib.Path(tmp)
    with route["loops"](work):
        for _ in range(40):
            if subprocess.run([probe, "--check"], timeout=10).returncode == 0:
                break
            time.sleep(.5)
        else:
            raise RuntimeError("Test loops unavailable")
        for index, name in enumerate(["active", "ordinary", "ordinary", "active"]):
            print("PRIORITY TRIAL", index+1, name)
            try:
                route["test"](pathlib.Path(name).resolve(), work/str(index), probe)
            except RuntimeError as exc:
                if not str(exc).startswith("Tone measurement failed with status "):
                    raise
                print("PRIORITY FAILURE", index+1, name, exc)
                errors.append(name)
print("PRIORITY failed takes by trial", errors)
if "active" in errors:
    raise RuntimeError("A priority stream failed an independent measurement")
PY
