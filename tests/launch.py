"""Exercise the actual mixer/engine pair in an isolated profile without opening a microphone."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def wait_for(predicate, message):
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.1)
    raise RuntimeError(message)


def engine_released(state):
    # On macOS the engine writes its stop record before closing the menu
    # bar item. Until it releases the lock a new engine exits as a duplicate.
    import fcntl
    with (state / "engine.lock").open("r+b") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return False
    return True


def check_controls(engine, state, env):
    settings = state / "settings.json"
    log = state / "engine-log.json"
    readable = state / "engine-log.txt"
    status = state / "status.json"
    old = [{"timestamp": str(i), "event": "stopped"} for i in range(170)]
    old.append({"timestamp": "earlier", "event": {"streaming": "旧マイク\r\nUSB"}})
    log.write_text(json.dumps(old))
    settings.write_bytes(b'{"gain_percent":')
    stale = state / "observe"
    stale.touch()
    os.utime(stale, (time.time() - 30,) * 2)
    other = state / "stop-engine-0"
    other.touch()

    def events():
        return [row["event"] for row in json.loads(log.read_text(encoding="utf-8"))]

    def message():
        return json.loads(status.read_text(encoding="utf-8"))["message"] if status.exists() else ""

    process = subprocess.Popen([engine], env=env)
    try:
        wait_for(lambda: "Cannot read settings" in readable.read_text(encoding="utf-8"),
                 "The engine did not detect the truncated settings")
        assert not status.exists(), "An expired observer kept the engine reporting"
        assert settings.read_bytes() == b'{"gain_percent":'
        # Mutating an alias must also refresh the real lease's mtime.
        alias = state / "external-observer"
        os.link(stale, alias)
        alias.touch()
        wait_for(lambda: "Cannot read settings" in message(), "Missing external observer")
        prefs = {"noise_method": "spectral", "mixing": "left", "language": "japanese",
                 "input": "missing:input", "output": "missing:output", "unknown": 5}
        replacement = state / "next"
        content = json.dumps(prefs)
        replacement.write_text(content)
        replacement.replace(settings)
        wait_for(lambda: {"noise": "webrtc"} in events() and "disconnected" in message(),
                 "Could not recover in place with older settings")
        assert settings.read_text() == content and other.exists()
        second = state / "observe-test-summary"
        second.touch()
        stale.unlink()
        time.sleep(.7)
        assert "disconnected" in message(), "One observer removed another's lease"
        second.unlink()
        wait_for(lambda: not status.exists(), "Unobserved status did not retire")
        assert process.poll() is None
    finally:
        (state / f"stop-engine-{process.pid}").touch()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise
    assert process.returncode == 0 and other.exists()
    lines = readable.read_text(encoding="utf-8").splitlines()
    assert len(lines) == len(events()) == 160 and events()[-1] == "stopped"
    assert any("Streaming: 旧マイク USB" in row for row in lines)
    print("Lease ownership, migration, recovery and bounded log history passed")


def test(binary, home):
    env = dict(os.environ)
    if sys.platform == "win32":
        env["LOCALAPPDATA"] = str(home)
        state = home / "Orvia"
    elif sys.platform == "darwin":
        env["HOME"] = str(home)
        state = home / "Library" / "Application Support" / "Orvia"
    else:
        env["XDG_DATA_HOME"] = str(home)
        state = home / "orvia"
    state.mkdir(parents=True)
    config = {"check_updates_automatically": False}
    if sys.platform == "win32":
        # An absent, well-formed ID exercises the disconnected fast path.
        config.update(input="wasapi:{0.0.1.00000000}.{00000000-0000-0000-0000-000000000098}",
                      output="wasapi:{0.0.0.00000000}.{00000000-0000-0000-0000-000000000099}")
    settings = state / "settings.json"
    settings.write_text(json.dumps(config))
    status = state / "status.json"
    pid = state / ("engine.pid" if sys.platform == "win32" else "engine.lock")
    show = state / "show-window"
    (state / "observe").touch()
    mixer = subprocess.Popen([binary], env=env)
    try:
        wait_for(lambda: status.is_file() or mixer.poll() is not None, "No engine report")
        assert mixer.poll() is None, f"Mixer exited early ({mixer.returncode})"
        report = json.loads(status.read_text(encoding="utf-8"))
        print(report["version"], report["message"], flush=True)
        assert report["version"] and report["window_observers"]
        if sys.platform == "win32":
            assert report["message"] == "Selected virtual output is disconnected"
        else:
            assert "Choose a virtual output" in report["message"]
        engine_pid = int(pid.read_text())
        for duplicate in (binary, binary.with_name("orvia-engine" + binary.suffix)):
            subprocess.run([duplicate], env=env, check=True, timeout=8)
        wait_for(lambda: not show.exists(), "Original window did not consume the show request")
        assert mixer.poll() is None
        assert engine_pid == int(pid.read_text())
        if sys.platform == "linux":
            window = subprocess.check_output(["xdotool", "search", "--sync", "--onlyvisible",
                                              "--name", "^Orvia$"], timeout=10, text=True).splitlines()[0]
            subprocess.run(["xdotool", "windowsize", window, "830", "610", "windowfocus", window,
                            "mousemove", "--window", window, "70", "575", "click", "1", "sleep", ".4",
                            "mousemove", "--window", window, "750", "430", "click", "1"], check=True, timeout=6)
            def restarted():
                value = pid.read_text().strip()
                return (value.isdigit() and int(value) != engine_pid and status.exists()
                        and json.loads(status.read_text())["version"] == report["version"])
            wait_for(restarted, "Preferences did not restart the engine")
            wait_for(lambda: not Path(f"/proc/{engine_pid}").exists(),
                     "The mixer did not reap its old engine")
            print("Restarted the engine and reaped the original child")
        assert json.loads(settings.read_text()) == config
    finally:
        (state / "close-window").touch()
        try:
            mixer.wait(timeout=12)
        except subprocess.TimeoutExpired:
            mixer.kill()
            mixer.wait()
            raise
        finally:
            if pid.exists() and pid.read_text().strip().isdigit():
                (state / f"stop-engine-{int(pid.read_text())}").touch()
                wait_for(lambda: not status.exists(), "Engine did not stop")
        assert mixer.returncode == 0
    log = state / "engine-log.txt"
    wait_for(lambda: log.exists() and log.read_text(encoding="utf-8").rstrip().endswith("Engine stopped"),
             "Missing engine stop record")
    if sys.platform == "darwin":
        wait_for(lambda: engine_released(state), "Engine still owns the lock after shutdown")
    print("Launch, duplicate activation, settings preservation and shutdown passed")
    check_controls(binary.with_name("orvia-engine" + binary.suffix), state, env)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        test(Path(sys.argv[1]).resolve(strict=True), Path(tmp).resolve())
