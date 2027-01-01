#!/usr/bin/env python3
"""Generate the FBX Preview icon assets with the Python standard library only.

Outputs (all deterministic, byte-for-byte reproducible):
  assets/fbx_preview.png    256x256 RGBA master
  assets/fbx_preview.ico    16..256 multi-size Windows icon (PNG entries)
  assets/fbx_preview.icns   16..256 macOS icon (PNG entries)
  src/IconData.h            the 128 px PNG as a C++ byte array

The icon is an isometric wireframe cube with shaded facets, a UV-style grid on
the right face and amber vertex handles - a nod to the viewer's polygon stats
and material inspection. Everything is drawn supersampled and box-downsampled
for antialiasing, so no image library is needed.

Usage:
  python tools/make_icon.py            # regenerate
  python tools/make_icon.py --check    # verify committed assets are in sync
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "assets"
SRC = ROOT / "src"

ICO_SIZES = (16, 24, 32, 48, 64, 128, 256)
ICNS_SIZES = (16, 32, 64, 128, 256)
ICNS_TYPES = {16: "icp4", 32: "icp5", 64: "icp6", 128: "ic07", 256: "ic08"}
MASTER_SIZE = 256
EMBED_SIZE = 128
SUPERSAMPLE = 3


def clamp(v: float, lo: float = 0.0, hi: float = 1.0) -> float:
    return lo if v < lo else hi if v > hi else v


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def mix(c0: tuple[int, int, int], c1: tuple[int, int, int], t: float) -> tuple[int, int, int]:
    return tuple(int(round(lerp(a, b, t))) for a, b in zip(c0, c1))  # type: ignore[return-value]


class Canvas:
    def __init__(self, size: int):
        self.s = size
        self.buf = bytearray(size * size * 4)

    def blend(self, x: int, y: int, color: tuple[int, int, int], alpha: float = 1.0) -> None:
        if x < 0 or y < 0 or x >= self.s or y >= self.s or alpha <= 0.0:
            return
        i = (y * self.s + x) * 4
        a = clamp(alpha)
        if a >= 1.0:
            self.buf[i] = color[0]
            self.buf[i + 1] = color[1]
            self.buf[i + 2] = color[2]
            self.buf[i + 3] = 255
            return
        old_a = self.buf[i + 3] / 255.0
        new_a = a + old_a * (1.0 - a)
        if new_a <= 0.0:
            return
        for k in range(3):
            old = self.buf[i + k]
            self.buf[i + k] = int(round((color[k] * a + old * old_a * (1.0 - a)) / new_a))
        self.buf[i + 3] = int(round(new_a * 255))

    def background(self) -> None:
        s = self.s
        radius = 0.22
        for y in range(s):
            v = (y + 0.5) / s
            for x in range(s):
                u = (x + 0.5) / s
                qx = abs(u - 0.5) - (0.5 - radius)
                qy = abs(v - 0.5) - (0.5 - radius)
                d = (max(qx, 0.0) ** 2 + max(qy, 0.0) ** 2) ** 0.5 + min(max(qx, qy), 0.0) - radius
                if d > 0.0:
                    continue
                color = mix((30, 49, 78), (9, 15, 27), v)
                glow = max(0.0, 1.0 - ((u - 0.30) ** 2 + (v - 0.20) ** 2) ** 0.5 / 0.85)
                color = mix(color, (48, 84, 132), glow * 0.35)
                if d > -2.2 / s:  # thin rim light
                    color = mix(color, (96, 152, 214), 0.65)
                self.blend(x, y, color)

    def polygon(self, points: list[tuple[float, float]], color, width: float = 0.0) -> None:
        """Fill a polygon given in normalized [0,1] coordinates.

        color is either an RGB tuple or a callable (u, v) -> RGB tuple.
        """
        s = self.s
        pts = [(u * s, v * s) for u, v in points]
        y0 = max(0, int(min(p[1] for p in pts)))
        y1 = min(s - 1, int(max(p[1] for p in pts)))
        edges = list(zip(pts, pts[1:] + pts[:1]))
        for y in range(y0, y1 + 1):
            fy = y + 0.5
            hits: list[float] = []
            for (ax, ay), (bx, by) in edges:
                if (ay <= fy < by) or (by <= fy < ay):
                    hits.append(ax + (fy - ay) * (bx - ax) / (by - ay))
            hits.sort()
            for i in range(0, len(hits) - 1, 2):
                xa, xb = hits[i], hits[i + 1]
                for x in range(max(0, int(xa)), min(s - 1, int(xb)) + 1):
                    u, v = (x + 0.5) / s, fy / s
                    c = color(u, v) if callable(color) else color
                    self.blend(x, y, c)
        if width:
            for a, b in edges:
                dx, dy = b[0] - a[0], b[1] - a[1]
                length = (dx * dx + dy * dy) ** 0.5 or 1.0
                nx, ny = -dy / length * width / 2.0, dx / length * width / 2.0
                self.polygon(
                    [((a[0] + nx) / s, (a[1] + ny) / s),
                     ((b[0] + nx) / s, (b[1] + ny) / s),
                     ((b[0] - nx) / s, (b[1] - ny) / s),
                     ((a[0] - nx) / s, (a[1] - ny) / s)],
                    color if not callable(color) else color(0.5, 0.5),
                )

    def line(self, a, b, color, width: float, alpha: float = 1.0) -> None:
        if alpha < 1.0:
            # Composite translucent strokes over a solid base by pre-blending
            # against the face's average colour; good enough for grid lines.
            base = (28, 82, 145)
            color = mix(base, color, alpha)
        dx, dy = (b[0] - a[0]) * self.s, (b[1] - a[1]) * self.s
        length = (dx * dx + dy * dy) ** 0.5 or 1.0
        nx, ny = -dy / length * width / 2.0, dx / length * width / 2.0
        p = lambda x, y: (x / self.s, y / self.s)
        ax, ay = a[0] * self.s, a[1] * self.s
        bx, by = b[0] * self.s, b[1] * self.s
        self.polygon([p(ax + nx, ay + ny), p(bx + nx, by + ny),
                      p(bx - nx, by - ny), p(ax - nx, ay - ny)], color)

    def disc(self, center, radius: float, color) -> None:
        s = self.s
        cx, cy, r = center[0] * s, center[1] * s, radius * s
        for y in range(max(0, int(cy - r)), min(s - 1, int(cy + r)) + 1):
            for x in range(max(0, int(cx - r)), min(s - 1, int(cx + r)) + 1):
                if (x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2 <= r * r:
                    self.blend(x, y, color)

    def downsample(self, size: int, factor: int) -> bytes:
        """Box-filter the supersampled canvas into `size` RGBA bytes."""
        s = self.s
        out = bytearray(size * size * 4)
        n = factor * factor
        for y in range(size):
            for x in range(size):
                acc = [0, 0, 0, 0]
                for sy in range(factor):
                    row = ((y * factor + sy) * s + x * factor) * 4
                    for sx in range(factor):
                        i = row + sx * 4
                        for k in range(4):
                            acc[k] += self.buf[i + k]
                o = (y * size + x) * 4
                for k in range(4):
                    out[o + k] = acc[k] // n
        return bytes(out)


def draw(size: int, factor: int) -> bytes:
    c = Canvas(size * factor)
    c.background()

    # Isometric cube: three edge directions from the centre vertex.
    center = (0.500, 0.510)
    a = (0.345, -0.180)   # centre -> upper right
    b = (-0.345, -0.180)  # centre -> upper left
    down = (0.000, 0.350) # centre -> bottom
    add = lambda p, d, t=1.0: (p[0] + d[0] * t, p[1] + d[1] * t)
    ur, ul, bot = add(center, a), add(center, b), add(center, down)
    top, lr, ll = add(ur, b), add(ur, down), add(ul, down)

    top_face = [top, ur, center, ul]
    right_face = [center, ur, lr, bot]
    left_face = [ul, center, bot, ll]

    def face_gradient(c0, c1):
        return lambda u, v: mix(c0, c1, clamp((u * 0.45 + v * 0.55)))

    c.polygon(left_face, face_gradient((30, 78, 135), (14, 40, 78)))
    c.polygon(right_face, face_gradient((46, 116, 190), (22, 62, 118)))
    c.polygon(top_face, face_gradient((130, 202, 255), (70, 140, 220)))

    if size >= 48:
        # UV/checker hint on the right facet, only on the larger renditions.
        grid = (150, 205, 255)
        for t in (1.0 / 3.0, 2.0 / 3.0):
            c.line(add(center, a, t), add(add(center, a, t), down), grid, size * factor * 0.006, 0.30)
            c.line(add(center, down, t), add(add(center, down, t), a), grid, size * factor * 0.006, 0.30)

    edge = (223, 243, 255)
    for p, q in zip([top, ur, lr, bot, ll, ul],
                    [ur, lr, bot, ll, ul, top]):
        c.line(p, q, edge, size * factor * 0.014)
    for p in (ur, bot, ul):
        c.line(center, p, edge, size * factor * 0.014)

    if size >= 32:
        for p in (top, ur, lr, bot, ll, ul, center):
            c.disc(p, 0.014, (255, 196, 92))
    return c.downsample(size, factor)


def png_bytes(rgba: bytes, size: int) -> bytes:
    raw = b"".join(b"\x00" + rgba[y * size * 4:(y + 1) * size * 4] for y in range(size))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9))
            + chunk(b"IEND", b""))


def ico_bytes(images: dict[int, bytes]) -> bytes:
    out = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    tail = b""
    for size, png in images.items():
        dim = 0 if size == 256 else size
        out += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(png), offset)
        tail += png
        offset += len(png)
    return out + tail


def icns_bytes(images: dict[int, bytes]) -> bytes:
    chunks = b""
    for size, png in images.items():
        chunks += ICNS_TYPES[size].encode("ascii") + struct.pack(">I", 8 + len(png)) + png
    return b"icns" + struct.pack(">I", 8 + len(chunks)) + chunks


def header_bytes(png: bytes) -> bytes:
    lines = [
        "#pragma once",
        "// Generated by tools/make_icon.py - do not edit by hand.",
        "// 128x128 RGBA PNG used by glfwSetWindowIcon() at startup.",
        "",
        "namespace fbxp {",
        "inline constexpr unsigned char kIconPng[] = {",
    ]
    for i in range(0, len(png), 16):
        lines.append("    " + "".join(f"0x{b:02x}," for b in png[i:i + 16]))
    lines += ["};", "inline constexpr unsigned int kIconPngSize = sizeof(kIconPng);", "} // namespace fbxp", ""]
    return "\n".join(lines).encode("utf-8")


def outputs() -> dict[Path, bytes]:
    sizes = sorted(set(ICO_SIZES) | set(ICNS_SIZES) | {MASTER_SIZE})
    images: dict[int, bytes] = {}
    for size in sizes:
        images[size] = png_bytes(draw(size, SUPERSAMPLE), size)
    return {
        ASSETS / "fbx_preview.png": images[MASTER_SIZE],
        ASSETS / "fbx_preview.ico": ico_bytes({s: images[s] for s in ICO_SIZES}),
        ASSETS / "fbx_preview.icns": icns_bytes({s: images[s] for s in ICNS_SIZES}),
        SRC / "IconData.h": header_bytes(images[EMBED_SIZE]),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true", help="verify generated assets are up to date")
    args = ap.parse_args()

    generated = outputs()
    if args.check:
        stale = [p.relative_to(ROOT).as_posix() for p, data in generated.items()
                 if not p.is_file() or p.read_bytes() != data]
        for name in stale:
            print(f"ERROR: {name} is missing or out of date (run python tools/make_icon.py)", file=sys.stderr)
        if stale:
            return 1
        print(f"OK: {len(generated)} icon assets are up to date")
        return 0

    ASSETS.mkdir(exist_ok=True)
    for path, data in generated.items():
        path.write_bytes(data)
        print(f"wrote {path.relative_to(ROOT).as_posix()} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
