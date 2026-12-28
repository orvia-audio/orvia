"""Compile the two rings and gradient in assets/orvia.svg into native app icons."""
import ctypes
import math
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET
import zlib


def render(size):
    svg = ET.parse("assets/orvia.svg")
    group = svg.find("{*}g")
    rings = [float(circle.get("r")) for circle in group.findall("{*}circle")]
    width = float(svg.getroot().get("width"))
    half = float(group.get("stroke-width")) / 2
    gradient = svg.find(".//{*}linearGradient")
    x0, y0, x1, y1 = (float(gradient.get(k)) for k in ("x1", "y1", "x2", "y2"))
    start, end = [bytes.fromhex(stop.get("stop-color")[1:]) for stop in gradient]
    dx, dy = x1 - x0, y1 - y0
    scale = width / size
    raw = bytearray()
    for row in range(size):
        raw.append(0)  # PNG scanline, no filter
        y = (row + .5) * scale
        for col in range(size):
            x = (col + .5) * scale
            distance = math.hypot(x - width / 2, y - width / 2)
            edge = min(abs(distance - r) for r in rings) - half
            if edge >= .71 * scale:
                raw.extend(b"\0\0\0\0")
                continue
            alpha = 255
            if edge > -.71 * scale:
                # Supersample only partially covered pixels.
                covered = 0
                for i in range(8):
                    for j in range(8):
                        radius = math.hypot(x + (i - 3.5) * scale / 8 - width / 2,
                                            y + (j - 3.5) * scale / 8 - width / 2)
                        covered += any(abs(radius - r) < half for r in rings)
                alpha = round(255 * covered / 64)
            amount = max(0, min(1, ((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy)))
            raw.extend(round(a + (b - a) * amount) for a, b in zip(start, end))
            raw.append(alpha)

    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    header = struct.pack(">2I5B", size, size, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def embed(exe, resources):
    lib = ctypes.WinDLL("kernel32", use_last_error=True)
    ptr = ctypes.c_void_p
    lib.BeginUpdateResourceW.argtypes = (ctypes.c_wchar_p, ctypes.c_int)
    lib.BeginUpdateResourceW.restype = ptr
    lib.UpdateResourceW.argtypes = (ptr, ptr, ptr, ctypes.c_ushort, ptr, ctypes.c_uint32)
    lib.EndUpdateResourceW.argtypes = (ptr, ctypes.c_int)
    handle = lib.BeginUpdateResourceW(str(exe), False)
    if not handle:
        raise ctypes.WinError()
    try:
        for kind, key, data in resources:
            if not lib.UpdateResourceW(handle, kind, key, 0, data, len(data)):
                raise ctypes.WinError()
    except BaseException:
        lib.EndUpdateResourceW(handle, True)
        raise
    if not lib.EndUpdateResourceW(handle, False):
        raise ctypes.WinError()


def windows(icon, executables):
    sizes = (16, 20, 24, 32, 40, 48, 64, 128, 256)
    directory = group = struct.pack("<HHH", 0, 1, len(sizes))
    images = b""
    resources = []
    for key, size in enumerate(sizes, 1):
        image = render(size)
        entry = struct.pack("<4BHHI", size % 256, size % 256, 0, 0, 1, 32, len(image))
        directory += entry + struct.pack("<I", 6 + len(sizes) * 16 + len(images))
        group += entry + struct.pack("<H", key)
        images += image
        resources.append((3, key, image))  # RT_ICON
    icon.write_bytes(directory + images)
    resources.append((14, 1, group))  # RT_GROUP_ICON
    for exe in executables:
        embed(exe, resources)


if __name__ == "__main__":
    path = Path(sys.argv[1])
    if path.suffix == ".ico":
        windows(path, sys.argv[2:])
    else:
        path.write_bytes(render(1024))
