"""Prepare pinned native dependencies and optionally a local Blood toolchain."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VERSION = "0.0.25"
TOOLCHAINS = {
    "win32": ("windows-x86_64.zip", "5a1b0c39c73243f5371d05e60f9f9880255f1d8e3b5069a86c4c77f4bf81b914"),
    "linux": ("linux-x86_64.tar.gz", "0c5e90877eda2a174500dbe02f37b35b0c5e771a7e60919b3eb42cb517fd7e84"),
    "darwin": ("macos-arm64.tar.gz", "d480f13c805a11a829297fd5dcc9cb0cef71fbcbbacae87725dd3edaabdbe566"),
}
MINIAUDIO = (
    "https://raw.githubusercontent.com/mackron/miniaudio/"
    "877ea4a7c2601c7b0f2a44e83dfac42e6470fea6/miniaudio.h",
    "6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e",
)
WGPU = (
    "https://github.com/gfx-rs/wgpu-native/releases/download/"
    "v29.0.1.1/wgpu-linux-x86_64-release.zip",
    "95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a",
)


def download(url, payload):
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=90) as response, payload.open("wb") as out:
                shutil.copyfileobj(response, out)
            return
        except urllib.error.HTTPError as error:
            error.close()
            if attempt == 2 or error.code not in (408, 500, 502, 503, 504):
                raise
        except urllib.error.URLError as error:
            if attempt == 2 or not isinstance(error.reason, (TimeoutError, ConnectionError)):
                raise
        except (TimeoutError, ConnectionError):
            if attempt == 2:
                raise
        delay = 2 ** (attempt + 1)
        print(f"Temporary download failure. Retrying in {delay} s", file=sys.stderr)
        time.sleep(delay)


def fetch(artifact, destination):
    url, expected = artifact

    def digest(path):
        h = hashlib.sha256()
        with path.open("rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        return h.hexdigest()

    if destination.is_file() and digest(destination) == expected:
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        payload = Path(tmp, "payload")
        download(url, payload)
        if digest(payload) != expected:
            raise SystemExit(f"Digest mismatch for {url}")
        payload.replace(destination)


def apple_audio_header(destination):
    # Even a zero period requests a write to the shared Core Audio device
    # in this version. Keep miniaudio's subsequent read of the real period.
    original = ROOT / "target/native/miniaudio.h"
    fetch(MINIAUDIO, original)
    data = original.read_bytes()
    setter = (b"((ma_AudioObjectSetPropertyData_proc)pContext->coreaudio.AudioObjectSetPropertyData)"
              b"(deviceObjectID, &propAddress, 0, NULL, sizeof(chosenBufferSizeInFrames), &chosenBufferSizeInFrames);")
    if data.count(setter) != 1:
        raise SystemExit("Review the shared Core Audio buffer size in the new miniaudio header")
    data = data.replace(setter, b"/* Orvia: preserve the device's current buffer size. */")
    data = b"#define ORVIA_PRESERVE_COREAUDIO_PERIOD 1\n" + data
    if destination.is_file() and destination.read_bytes() == data:
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        header = Path(tmp, "miniaudio.h")
        header.write_bytes(data)
        header.replace(destination)


def toolchain():
    suffix, expected = TOOLCHAINS[sys.platform]
    name = f"blood-{VERSION}-{suffix}"
    url = f"https://github.com/anomalyco/blood/releases/download/v{VERSION}/{name}"
    archive = ROOT / "target" / name
    fetch((url, expected), archive)
    install = ROOT / "target/blood"
    install.mkdir(parents=True, exist_ok=True)
    subprocess.run(["tar", "-xf", archive, "-C", install], check=True)
    binary = install / ("bin/blood.exe" if sys.platform == "win32" else "blood")
    subprocess.run([binary, "--version"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wgpu", action="store_true", help="Stage Linux x86-64 headers and library in target/wgpu")
    parser.add_argument("--miniaudio", action="store_true", help="Stage the Apple audio header for cross-compilation")
    parser.add_argument("--compiler", action="store_true", help="Unpack the host compiler under target/blood")
    args = parser.parse_args()
    if args.compiler:
        toolchain()
    if args.miniaudio or sys.platform == "darwin":
        apple_audio_header(ROOT / "platform/vendor/miniaudio.h")
    elif sys.platform == "win32":
        fetch(MINIAUDIO, ROOT / "platform/vendor/miniaudio.h")
    if args.wgpu:
        archive = ROOT / "target/wgpu-linux-x86_64-release.zip"
        fetch(WGPU, archive)
        with zipfile.ZipFile(archive) as package:
            for entry in ("include/webgpu/webgpu.h", "include/webgpu/wgpu.h"):
                package.extract(entry, ROOT / "target/wgpu")
            # Keep the import directory distinct from previous shared builds.
            package.extract("lib/libwgpu_native.a", ROOT / "target/wgpu/static")


if __name__ == "__main__":
    main()
