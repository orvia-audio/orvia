"""Compare the rendered Blood panels on an isolated Ubuntu X11 display."""

import argparse
from contextlib import contextmanager
import hashlib
import io
import os
from pathlib import Path
import subprocess
import tempfile
import time

from PIL import Image, ImageChops, ImageGrab, ImageOps


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BASELINES = HERE / "snapshots"
OUTPUT = ROOT / "target/ui-snapshots"
ROUNDING = set((HERE / "rounding.sha256").read_text().splitlines())
SCENES = (
    "mixer", "mixer-full", "mixer-bypass", "mixer-spectrum", "mixer-spectrum-inspect",
    "mixer-spectrum-silent", "devices", "devices-picker", "preferences",
    "preferences-checking", "preferences-error", "preferences-current", "preferences-available",
    "preferences-mismatch", "preferences-restarting", "preferences-waiting",
    "mic", "mic-offline", "mic-error", "mic-standalone", "mic-recording", "mic-recorded",
    "mic-playing", "adjust-room", "adjust-measuring", "adjust-read", "adjust-recording",
    "adjust-analyzing", "adjust-opening", "adjust-preview", "adjust-restoring", "adjust-ready",
    "adjust-failed", "tone-setup", "tone-opening", "tone-room", "tone-measuring",
    "tone-read", "tone-analyzing", "tone-ready", "tone-playing", "tone-failed",
)


def install_fallback_fonts(directory):
    """Give every CI render the same Japanese faces, including full-width punctuation."""
    from fontTools.ttLib import TTFont

    fonts = directory / "fonts"
    fonts.mkdir()
    for weight in ("Regular", "Bold"):
        path = Path(f"/usr/share/fonts/opentype/noto/NotoSansCJK-{weight}.ttc")
        with TTFont(path, fontNumber=0) as font:
            if font["name"].getDebugName(6) != f"NotoSansCJKjp-{weight}":
                raise RuntimeError(f"Unexpected Japanese face in {path}")
            font.save(fonts / f"NotoSansCJKjp-{weight}.otf")


def test_binary():
    """Compile the independent fixture entry point without starting an engine."""
    binary = ROOT / "target" / "orvia-snapshot"
    binary.parent.mkdir(exist_ok=True)
    subprocess.run(["python3", "installer/compile.py", "linux-snapshots"],
                   cwd=ROOT, check=True)
    return binary


@contextmanager
def window_manager():
    """Let a window manager map and size the client before capturing it."""
    manager = subprocess.Popen(["openbox", "--sm-disable"])
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            prop = subprocess.check_output(["xprop", "-root", "_NET_SUPPORTING_WM_CHECK"], text=True)
            if "window id #" in prop:
                break
            if manager.poll() is not None:
                raise RuntimeError("Openbox exited before managing the display")
            time.sleep(0.1)
        else:
            raise RuntimeError("Openbox did not acquire the display")
        yield
    finally:
        manager.terminate()
        manager.wait(timeout=10)


def capture(executable, directory, scene, language, *, cpu="avx"):
    # Use the same software Vulkan driver and vector width on all runners.
    driver, = Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json")
    env = dict(os.environ, ORVIA_SNAPSHOT_SCENE=scene, ORVIA_SNAPSHOT_LANGUAGE=language,
               FONTCONFIG_FILE=str(HERE / "fonts.conf"),
               VK_DRIVER_FILES=str(driver), GALLIUM_OVERRIDE_CPU_CAPS=cpu, LP_NATIVE_VECTOR_WIDTH="128",
               XDG_DATA_HOME=str(directory), XDG_RUNTIME_DIR=str(directory), XDG_SESSION_TYPE="x11", LANG="C.UTF-8",
               LC_ALL="C.UTF-8")
    env.pop("WAYLAND_DISPLAY", None)
    process = subprocess.Popen([executable], cwd=directory, env=env)
    try:
        image = None
        previous = None
        stable_since = None
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise RuntimeError(f"{scene}: window exited with status {process.returncode}")
            windows = subprocess.run(["xdotool", "search", "--onlyvisible", "--name",
                                      "^Orvia snapshot$"], capture_output=True, text=True)
            if windows.stdout.strip():
                wid = windows.stdout.splitlines()[-1]
                pixels = subprocess.check_output(["import", "-window", wid, "png:-"], timeout=10)
                with Image.open(io.BytesIO(pixels)) as frame:
                    image = frame.convert("RGB")
                if image.size != (830, 900 if scene == "mixer-full" else 610):
                    raise RuntimeError(f"{scene}: unexpected window size {image.size}")
                # Wait for the initial paint, asynchronous icons and the popup anchor layout.
                if image.getcolors(64) is None:
                    if previous is not None and not ImageChops.difference(previous, image).getbbox():
                        if time.monotonic() - stable_since >= 0.6:
                            return image
                    else:
                        previous = image
                        stable_since = time.monotonic()
            time.sleep(0.1)
        # Preserve the display and window tree if the runner cannot capture a settled frame.
        save(ImageGrab.grab(xdisplay=env["DISPLAY"]), OUTPUT / "diagnostics" / f"{scene}.png")
        subprocess.run(["xwininfo", "-root", "-tree"], check=False)
        detail = "no visible window" if image is None else f"last frame extrema: {image.getextrema()}"
        raise RuntimeError(f"{scene}: window did not settle ({detail})")
    finally:
        process.terminate()
        process.wait(timeout=10)


def save(image, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    image.save(destination)


def compare(image, relative):
    baseline = BASELINES / relative
    if not baseline.exists():
        print(f"Missing baseline: {relative}", flush=True)
        return False
    with Image.open(baseline) as previous:
        expected = previous.convert("RGB")
    if expected.size == image.size:
        delta = ImageChops.difference(expected, image)
        if not delta.getbbox():
            return True
        # Two hosts with the same Mesa version consistently round a few
        # blended edges differently. Require the exact reviewed pair of RGB
        # buffers. A single new value in either image invalidates the match.
        if max(high for _, high in delta.getextrema()) == 1:
            digest = hashlib.sha256(expected.tobytes() + image.tobytes()).hexdigest()
            pair = f"{digest} {relative.as_posix()}"
            if pair in ROUNDING:
                return True
            print(f"Unrecognized rounding: {pair}", flush=True)
        mask = ImageChops.lighter(ImageChops.lighter(delta.getchannel(0), delta.getchannel(1)),
                                 delta.getchannel(2)).point(lambda value: 255 if value else 0)
        overlay = ImageOps.grayscale(image).convert("RGB")
        overlay.paste((255, 0, 105), mask=mask)
        save(overlay, OUTPUT / "diff" / relative)
    save(expected, OUTPUT / "expected" / relative)
    print(f"Changed: {relative}", flush=True)
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--update", action="store_true", help="replace baselines after UI review")
    args = parser.parse_args()
    executable = test_binary()
    failures = []
    cases = {Path(lang, scene + ".png") for lang in ("ja", "en") for scene in SCENES}
    obsolete = {p.relative_to(BASELINES) for p in BASELINES.rglob("*.png")} - cases
    if obsolete:
        raise SystemExit(f"Remove obsolete baselines: {sorted(str(p) for p in obsolete)}")
    with tempfile.TemporaryDirectory() as tmp, window_manager():
        directory = Path(tmp)
        install_fallback_fonts(directory)
        subprocess.run(["xdotool", "mousemove", "0", "0"], check=True)
        # Without half conversion support the original shader fails to compile.
        # A blank or single-colour frame fails the settled-frame check.
        capture(executable, directory, "mixer", "en", cpu="sse2")
        for relative in sorted(cases):
            image = capture(executable, directory, relative.stem, relative.parent.name)
            save(image, OUTPUT / "actual" / relative)
            if args.update:
                save(image, BASELINES / relative)
            elif not compare(image, relative):
                failures.append(relative)
    if failures:
        raise SystemExit(f"{len(failures)} of {len(cases)} snapshots differ")
    print(f"{len(cases)} snapshots {'updated' if args.update else 'matched'}")


if __name__ == "__main__":
    main()
