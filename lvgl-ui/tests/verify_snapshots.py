#!/usr/bin/env python3
"""Verify headless LVGL v9 PNG snapshots: existence, dimensions, luminance polarity, and variance."""
import struct
import sys
import zlib
from pathlib import Path

EXPECTED = {
    "sbitx_800x480_icom.png":           (800, 480, "dark"),
    "sbitx_1280x720_icom.png":          (1280, 720, "dark"),
    "qmx_1280x720_tab5_hidpi_icom.png": (1280, 720, "dark"),
    "qmx_1280x720_daylight.png":        (1280, 720, "light"),
    "qmx_1280x720_night.png":           (1280, 720, "red"),
    "qmx_1280x720_focus_overlay.png":   (1280, 720, "dark"),
    "qmx_1280x720_dashboard.png":       (1280, 720, "dark"),
}


def read_png_rgb(path: Path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"{path.name}: bad PNG header"
    pos = 8
    w = h = 0
    idat = bytearray()
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, bit_depth, color_type = struct.unpack(">IIBB", chunk[:10])
            assert bit_depth == 8 and color_type == 2, f"{path.name}: unexpected format"
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    stride = w * 3
    pixels = bytearray(w * h * 3)
    in_pos = 0
    for y in range(h):
        flt = raw[in_pos]
        in_pos += 1
        row = raw[in_pos:in_pos + stride]
        in_pos += stride
        cur_off = y * stride
        prev_off = (y - 1) * stride
        if flt == 0:
            pixels[cur_off:cur_off + stride] = row
        elif flt == 1:
            for x in range(stride):
                a = pixels[cur_off + x - 3] if x >= 3 else 0
                pixels[cur_off + x] = (row[x] + a) & 0xFF
        elif flt == 2:
            for x in range(stride):
                b = pixels[prev_off + x] if y > 0 else 0
                pixels[cur_off + x] = (row[x] + b) & 0xFF
        elif flt == 3:
            for x in range(stride):
                a = pixels[cur_off + x - 3] if x >= 3 else 0
                b = pixels[prev_off + x] if y > 0 else 0
                pixels[cur_off + x] = (row[x] + ((a + b) >> 1)) & 0xFF
        elif flt == 4:
            for x in range(stride):
                a = pixels[cur_off + x - 3] if x >= 3 else 0
                b = pixels[prev_off + x] if y > 0 else 0
                c = pixels[prev_off + x - 3] if (y > 0 and x >= 3) else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                pixels[cur_off + x] = (row[x] + pr) & 0xFF
        else:
            raise AssertionError(f"{path.name}: unsupported PNG filter {flt}")
    return w, h, pixels


def main():
    snap_dir = Path(sys.argv[1] if len(sys.argv) > 1 else "/tmp/lvgl-snapshots")
    for name, (ew, eh, tone) in EXPECTED.items():
        p = snap_dir / name
        assert p.exists(), f"Missing snapshot {p}"
        w, h, px = read_png_rgb(p)
        assert (w, h) == (ew, eh), f"{name}: got {w}x{h}, expected {ew}x{eh}"
        n_px = w * h
        step = max(1, n_px // 8000)
        rs = gs = bs = 0
        samples = 0
        unique = set()
        for i in range(0, n_px, step):
            r, g, b = px[i * 3], px[i * 3 + 1], px[i * 3 + 2]
            rs += r; gs += g; bs += b; samples += 1
            if len(unique) < 64:
                unique.add((r >> 3, g >> 3, b >> 3))
        mr, mg, mb = rs / samples, gs / samples, bs / samples
        lum = 0.299 * mr + 0.587 * mg + 0.114 * mb
        assert len(unique) >= 6, f"{name}: looks blank (only {len(unique)} quantized colors)"
        if tone == "light":
            assert lum > 150, f"{name}: Daylight should be bright (lum={lum:.1f})"
        elif tone == "red":
            assert mr > mb * 2.0 + 4.0, f"{name}: Night Ops should be red-dominant (R={mr:.1f}, B={mb:.1f})"
        else:
            assert lum < 100, f"{name}: dark theme should have low luminance (lum={lum:.1f})"
        print(f"  [PASS] {name} ({w}x{h}, lum={lum:.1f}, R={mr:.1f} G={mg:.1f} B={mb:.1f}, colors>={len(unique)})")
    print(f"LVGL snapshot verification: {len(EXPECTED)}/{len(EXPECTED)} passed")


if __name__ == "__main__":
    main()
