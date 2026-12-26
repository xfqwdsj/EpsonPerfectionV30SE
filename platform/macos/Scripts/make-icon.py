#!/usr/bin/env python3
"""Generate the git-ignored V30 Scan AppIcon PNG slots using only the standard library."""
from __future__ import annotations

import math
import struct
import zlib
from pathlib import Path


def rounded_rect_sdf(x: float, y: float, cx: float, cy: float, hw: float, hh: float, r: float) -> float:
    qx = abs(x - cx) - hw + r
    qy = abs(y - cy) - hh + r
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r


def blend(dst: tuple[float, float, float, float], src: tuple[float, float, float, float], alpha: float) -> tuple[float, float, float, float]:
    a = max(0.0, min(1.0, alpha))
    return (
        dst[0] * (1.0 - a) + src[0] * a,
        dst[1] * (1.0 - a) + src[1] * a,
        dst[2] * (1.0 - a) + src[2] * a,
        dst[3] * (1.0 - a) + src[3] * a,
    )


def generate(size: int) -> bytes:
    rows = bytearray()
    for py in range(size):
        row = bytearray([0])
        for px in range(size):
            x = (px + 0.5) / size
            y = (py + 0.5) / size

            # Rounded dark slate tile with a soft diagonal gradient.
            tile = rounded_rect_sdf(x, y, 0.5, 0.5, 0.46, 0.46, 0.12)
            tile_alpha = max(0.0, min(1.0, 0.5 - tile * size))
            if tile_alpha <= 0.0:
                row.extend((0, 0, 0, 0))
                continue
            t = max(0.0, min(1.0, (x + y) * 0.5))
            color = (0.075 + 0.035 * t, 0.105 + 0.075 * t, 0.19 + 0.11 * t, 1.0)

            # Subtle inner highlight near the top edge.
            highlight = max(0.0, 1.0 - abs(tile + 0.012) / 0.012) * max(0.0, 1.0 - y * 1.5)
            color = blend(color, (0.50, 0.62, 0.88, 1.0), highlight * 0.18)

            # Scanner bed: a warm dark plate with an inset ring.
            bed = rounded_rect_sdf(x, y, 0.50, 0.49, 0.33, 0.25, 0.055)
            color = blend(color, (0.045, 0.06, 0.10, 1.0), max(0.0, min(1.0, 0.5 - bed * size)))
            ring = abs(bed) - 0.012
            color = blend(color, (0.35, 0.55, 0.95, 1.0), max(0.0, min(1.0, 0.5 - ring * size)) * 0.75)

            # A bright sheet resting on the glass, slightly inset.
            paper = rounded_rect_sdf(x, y, 0.50, 0.47, 0.245, 0.165, 0.018)
            paper_alpha = max(0.0, min(1.0, 0.5 - paper * size))
            paper_t = max(0.0, min(1.0, (y - 0.31) / 0.33))
            paper_color = (0.98 - 0.05 * paper_t, 0.97 - 0.06 * paper_t, 0.92 - 0.10 * paper_t, 1.0)
            color = blend(color, paper_color, paper_alpha)

            # Three quiet document lines, clipped to the paper.
            if paper < 0.0:
                for line_y, left, right, opacity in (
                    (0.405, 0.33, 0.57, 0.52),
                    (0.455, 0.33, 0.67, 0.36),
                    (0.505, 0.33, 0.61, 0.30),
                    (0.555, 0.33, 0.53, 0.24),
                ):
                    if abs(y - line_y) < 0.008 and left <= x <= right:
                        color = blend(color, (0.22, 0.27, 0.36, 1.0), opacity)

            # Orange scan beam and a soft glow across the page.
            beam_y = 0.535
            glow = math.exp(-((y - beam_y) / 0.022) ** 2) * 0.32
            color = blend(color, (1.0, 0.48, 0.16, 1.0), glow * paper_alpha)
            if abs(y - beam_y) < 0.006 and 0.28 <= x <= 0.72:
                color = blend(color, (1.0, 0.72, 0.36, 1.0), 0.95)

            # Four understated viewfinder corners around the bed.
            for sx, sy in ((0.24, 0.28), (0.76, 0.28), (0.24, 0.70), (0.76, 0.70)):
                dx = (x - sx) * (1 if sx < 0.5 else -1)
                dy = (y - sy) * (1 if sy < 0.5 else -1)
                corner = (dx > -0.004 and dy > -0.004 and (dx < 0.055 and dy < 0.012 or dy < 0.055 and dx < 0.012))
                if corner:
                    color = blend(color, (0.72, 0.82, 1.0, 1.0), 0.78)

            # Compose over transparency with premultiplied alpha for PNG.
            a = tile_alpha
            row.extend((
                int(max(0.0, min(1.0, color[0])) * a * 255 + 0.5),
                int(max(0.0, min(1.0, color[1])) * a * 255 + 0.5),
                int(max(0.0, min(1.0, color[2])) * a * 255 + 0.5),
                int(a * 255 + 0.5),
            ))
        rows.extend(row)

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(bytes(rows), 9)) + chunk(b'IEND', b'')


def main() -> None:
    output = Path(__file__).resolve().parents[1] / 'V30Scan/Resources/Assets.xcassets/AppIcon.appiconset'
    output.mkdir(parents=True, exist_ok=True)

    icon_files = {
        'icon_16.png': 16,
        'icon_16@2x.png': 32,
        'icon_32.png': 32,
        'icon_32@2x.png': 64,
        'icon_128.png': 128,
        'icon_128@2x.png': 256,
        'icon_256.png': 256,
        'icon_256@2x.png': 512,
        'icon_512.png': 512,
        'icon_512@2x.png': 1024,
    }

    rendered: dict[int, bytes] = {}
    for size in sorted(set(icon_files.values())):
        rendered[size] = generate(size)

    for filename, size in icon_files.items():
        (output / filename).write_bytes(rendered[size])

    stale_master = output / 'icon_1024.png'
    if stale_master.exists():
        stale_master.unlink()


if __name__ == '__main__':
    main()
