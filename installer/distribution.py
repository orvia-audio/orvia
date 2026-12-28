"""Read and validate the distribution version and assemble the bundled notices."""
import argparse
import hashlib
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]


def read(name):
    return (ROOT / name).read_text(encoding="utf-8").strip()


def version():
    release = re.search(r'^    version: "([^"]+)"$', read("mixer/package.blood"), re.M)[1]
    if not re.fullmatch(r"\d+\.\d+\.\d+(-snapshot\.[1-9]\d*)?", release):
        raise ValueError(f"Invalid distribution version: {release}")
    if (f'version: "{release}"' not in read("engine/package.blood")
            or f'const VERSION: str = "{release}"' not in read("platform/state.blood")):
        raise ValueError("Mixer, engine and status versions must agree")
    return release


def notices(lab):
    parts = [f"Orvia {version()}", read("LICENSE"), read("installer/DeepFilterNet-NOTICE.txt"),
             "Tabler Icons", read("assets/tabler/LICENSE")]
    for name, digest in [
        ("dfn3.bin", "6f6148765e2ded639370d7ee6b4e6a39989c7900986461ac0cd826459904cd4e"),
        ("weights.rnn", "e6de5fbfadf7ec91d1b24d6a6ccfd0290cb4d8bf555c5eab3ce41506f67a58b1"),
    ]:
        if hashlib.sha256((ROOT / "mix/model" / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f"Unexpected model: {name}")
    for name in ["DeepFilterNet", "RNNoise", "WebRTC", "Apache-2.0", "Blood",
                 "wgpu-native" if sys.platform == "linux" else "miniaudio"]:
        parts.extend([name + ".txt", read(f"licenses/{name}.txt")])
    if sys.platform == "win32":
        parts.append("Microsoft Visual C++ Runtime, Copyright Microsoft Corporation. "
                     "Distributed under the Visual Studio redistribution terms.")
    if lab:
        parts.extend(["Orvia Audio driver", read("driver/LICENSE")])
    return "\n\n".join(parts) + "\n"


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--notices", type=Path)
    cli.add_argument("--lab", action="store_true")
    args = cli.parse_args()
    if args.notices:
        args.notices.write_text(notices(args.lab), encoding="utf-8")
    print(version())
