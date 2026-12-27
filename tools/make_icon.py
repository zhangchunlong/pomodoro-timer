#!/usr/bin/env python3
"""Generate the Pomodoro Timer icon (ICO with 16/32/48 px PNG entries).

Uses only the Python standard library (zlib, struct, math).
Usage: python3 tools/make_icon.py src/app.ico
"""

import math
import struct
import sys
import zlib

SIZES = (16, 32, 48)
SUPERSAMPLE = 4

TOMATO = (0xE5, 0x39, 0x35)
HIGHLIGHT = (0xFF, 0x8A, 0x80)
LEAF = (0x43, 0xA0, 0x47)
STEM = (0x2E, 0x7D, 0x32)


def in_ellipse(x, y, cx, cy, rx, ry, angle_deg=0.0):
    """Return True if (x, y) lies inside a (possibly rotated) ellipse."""
    dx = x - cx
    dy = y - cy
    a = math.radians(angle_deg)
    ca, sa = math.cos(a), math.sin(a)
    u = dx * ca + dy * sa
    v = -dx * sa + dy * ca
    return (u / rx) ** 2 + (v / ry) ** 2 <= 1.0


def in_capsule(x, y, x0, y0, x1, y1, radius):
    """Return True if (x, y) lies within radius of segment (x0,y0)-(x1,y1)."""
    vx, vy = x1 - x0, y1 - y0
    wx, wy = x - x0, y - y0
    length_sq = vx * vx + vy * vy
    t = 0.0 if length_sq == 0.0 else max(0.0, min(1.0, (wx * vx + wy * vy) / length_sq))
    px, py = x0 + t * vx, y0 + t * vy
    return (x - px) ** 2 + (y - py) ** 2 <= radius * radius


def leaves(x, y):
    """Six calyx sepals radiating from the top of the tomato."""
    cx, cy = 0.50, 0.27
    for deg in (170, 10, 120, 60, 230, 310):
        a = math.radians(deg)
        lx = cx + 0.10 * math.cos(a)
        ly = cy + 0.10 * math.sin(a)
        if in_ellipse(x, y, lx, ly, 0.105, 0.045, deg):
            return True
    return False


def sample(x, y):
    """Return (r, g, b, a) for normalized image coordinates (0..1)."""
    # Tomato body.
    if (x - 0.50) ** 2 + (y - 0.57) ** 2 <= 0.37 ** 2:
        # Top-left highlight, clipped to the body.
        if in_ellipse(x, y, 0.37, 0.44, 0.115, 0.065, -40.0):
            return (*HIGHLIGHT, 255)
        if in_ellipse(x, y, 0.33, 0.58, 0.045, 0.030, -40.0):
            return (*HIGHLIGHT, 255)
        return (*TOMATO, 255)
    # Calyx leaves.
    if leaves(x, y):
        return (*LEAF, 255)
    # Stem, drawn slightly tilted and on top of the leaves.
    if in_capsule(x, y, 0.50, 0.28, 0.55, 0.06, 0.028):
        return (*STEM, 255)
    return (0, 0, 0, 0)


def render_rgba(size):
    """Render the icon at `size` pixels with 4x4 supersampling."""
    inv = 1.0 / (size * SUPERSAMPLE)
    pixels = bytearray()
    for py in range(size):
        for px in range(size):
            rs = gs = bs = alpha_sum = 0
            for sy in range(SUPERSAMPLE):
                for sx in range(SUPERSAMPLE):
                    x = (px * SUPERSAMPLE + sx + 0.5) * inv
                    y = (py * SUPERSAMPLE + sy + 0.5) * inv
                    r, g, b, a = sample(x, y)
                    if a:
                        rs += r * a
                        gs += g * a
                        bs += b * a
                        alpha_sum += a
            n = SUPERSAMPLE * SUPERSAMPLE
            if alpha_sum:
                pixels.extend(
                    (
                        round(rs / alpha_sum),
                        round(gs / alpha_sum),
                        round(bs / alpha_sum),
                        round(alpha_sum / n),
                    )
                )
            else:
                pixels.extend((0, 0, 0, 0))
    return bytes(pixels)


def png_chunk(tag, data):
    return (
        struct.pack(">I", len(data))
        + tag
        + data
        + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    )


def encode_png(size, rgba):
    """Encode straight RGBA pixels as a PNG byte string."""
    stride = size * 4
    raw = bytearray()
    for y in range(size):
        raw.append(0)  # Filter type 0 (None)
        raw.extend(rgba[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", ihdr)
        + png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + png_chunk(b"IEND", b"")
    )


def build_ico():
    """Build an ICO file containing PNG entries for every size in SIZES."""
    payloads = [encode_png(size, render_rgba(size)) for size in SIZES]
    header = struct.pack("<HHH", 0, 1, len(SIZES))
    offset = len(header) + 16 * len(SIZES)
    entries = []
    for size, payload in zip(SIZES, payloads):
        entries.append(
            struct.pack(
                "<BBBBHHII",
                size if size < 256 else 0,
                size if size < 256 else 0,
                0,
                0,
                1,
                32,
                len(payload),
                offset,
            )
        )
        offset += len(payload)
    return header + b"".join(entries) + b"".join(payloads)


def main(argv):
    if len(argv) != 2:
        print(f"usage: {argv[0]} OUTPUT.ico", file=sys.stderr)
        return 2
    with open(argv[1], "wb") as f:
        f.write(build_ico())
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
