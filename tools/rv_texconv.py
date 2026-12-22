#!/usr/bin/env python3
"""
Clean-room Re-Volt BMP (24-bit BGR) -> PS2 .r2t (PSMT8 8-bit CLUT + 256xRGBA32) converter.
- Pure Python (uses Pillow if available for fast median-cut quantization, falls back to 3-3-2/6-7-6 palette).
- Maps Re-Volt color-key RGB (0, 0, 0) to palette index 0 with GS alpha = 0.
- Uses GS alpha range [0..128] (0x80 = opaque) and applies PS2 GS CSM1 CLUT swizzling
  (swaps entries 8..15 with 16..23 in each 32-entry block) so gsKit_texture_upload
  transfers the CLUT directly to GS VRAM with zero runtime swizzle cost.
"""

import argparse
import struct
import sys
from pathlib import Path

R2T_MAGIC = 0x31543252  # "R2T1"


def csm1_swizzle_index(i: int) -> int:
    """PS2 GS CSM1 CLUT entry permutation for 256-entry (PSMT8) palettes."""
    return (i & 0xE7) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)


def read_bmp24(path: Path):
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        raise ValueError(f"Not a BMP file: {path}")
    pix_off = struct.unpack_from("<I", data, 10)[0]
    w, h_signed = struct.unpack_from("<ii", data, 18)
    bpp, comp = struct.unpack_from("<HI", data, 28)
    if bpp != 24 or comp != 0:
        raise ValueError(f"Unsupported BMP (bpp={bpp}, comp={comp}): {path}")
    top_down = h_signed < 0
    h = -h_signed if top_down else h_signed
    stride = (w * 3 + 3) & ~3
    rgb = bytearray(w * h * 3)
    for y in range(h):
        sy = y if top_down else (h - 1 - y)
        row_start = pix_off + sy * stride
        dst_start = y * w * 3
        for x in range(w):
            b = data[row_start + x * 3 + 0]
            g = data[row_start + x * 3 + 1]
            r = data[row_start + x * 3 + 2]
            rgb[dst_start + x * 3 + 0] = r
            rgb[dst_start + x * 3 + 1] = g
            rgb[dst_start + x * 3 + 2] = b
    return w, h, bytes(rgb)


def quantize_to_psmt8(w: int, h: int, rgb: bytes, use_colorkey: bool = True):
    """Quantize RGB24 to 255 opaque colors (+ index 0 transparent color-key if enabled)."""
    n = w * h
    has_ck = False
    is_ck = bytearray(n)
    if use_colorkey:
        for i in range(n):
            if rgb[i * 3] == 0 and rgb[i * 3 + 1] == 0 and rgb[i * 3 + 2] == 0:
                is_ck[i] = 1
                has_ck = True

    clut_linear = [(0, 0, 0, 0)] * 256  # (r, g, b, a_gs)
    indices = bytearray(n)

    try:
        from PIL import Image  # type: ignore

        img = Image.frombytes("RGB", (w, h), rgb)
        max_colors = 255 if use_colorkey else 256
        qimg = img.quantize(colors=max_colors, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        raw_pal = qimg.getpalette()[: max_colors * 3]
        raw_idx = qimg.tobytes()
        offset = 1 if use_colorkey else 0
        for ci in range(min(max_colors, len(raw_pal) // 3)):
            r = raw_pal[ci * 3 + 0]
            g = raw_pal[ci * 3 + 1]
            b = raw_pal[ci * 3 + 2]
            clut_linear[ci + offset] = (r, g, b, 0x80)
        for i in range(n):
            indices[i] = 0 if (use_colorkey and is_ck[i]) else (raw_idx[i] + offset)
    except Exception:
        # Pure-Python fallback: uniform 6x7x6 RGB cube (252 colors) in indices 1..252
        idx_map = 1
        for ri in range(6):
            r = (ri * 255) // 5
            for gi in range(7):
                g = (gi * 255) // 6
                for bi in range(6):
                    b = (bi * 255) // 5
                    clut_linear[idx_map] = (r, g, b, 0x80)
                    idx_map += 1
        for i in range(n):
            if is_ck[i]:
                indices[i] = 0
            else:
                r = rgb[i * 3 + 0]
                g = rgb[i * 3 + 1]
                b = rgb[i * 3 + 2]
                ri = (r * 5 + 127) // 255
                gi = (g * 6 + 127) // 255
                bi = (b * 5 + 127) // 255
                indices[i] = 1 + ri * 42 + gi * 6 + bi

    # Apply PS2 GS CSM1 CLUT swizzling
    clut_swizzled = [0] * 256
    for i in range(256):
        r, g, b, a = clut_linear[i]
        sw = csm1_swizzle_index(i)
        clut_swizzled[sw] = r | (g << 8) | (b << 16) | (a << 24)

    return has_ck, clut_swizzled, bytes(indices)


def convert_bmp_to_r2t(src_bmp: Path, dst_r2t: Path, max_dim: int = 256, use_colorkey: bool = True) -> tuple[int, int]:
    w, h, rgb = read_bmp24(src_bmp)
    if (w > max_dim or h > max_dim) and max_dim > 0:
        try:
            from PIL import Image  # type: ignore

            img = Image.frombytes("RGB", (w, h), rgb).resize((max_dim, max_dim), Image.Resampling.BILINEAR)
            w, h = max_dim, max_dim
            rgb = img.tobytes()
        except Exception:
            pass

    has_ck, clut_swizzled, indices = quantize_to_psmt8(w, h, rgb, use_colorkey=use_colorkey)
    flags = (1 if has_ck else 0) | 2  # bit 1 = CSM1 swizzled
    header = struct.pack("<IHHB7x", R2T_MAGIC, w, h, flags)
    clut_bytes = struct.pack("<256I", *clut_swizzled)
    dst_r2t.parent.mkdir(parents=True, exist_ok=True)
    dst_r2t.write_bytes(header + clut_bytes + indices)
    return w, h


def main() -> int:
    ap = argparse.ArgumentParser(description="Convert Re-Volt 24-bit BMP to PS2 PSMT8 .r2t")
    ap.add_argument("src", help="Input .bmp file")
    ap.add_argument("dst", help="Output .r2t file")
    ap.add_argument("--max-dim", type=int, default=256, help="Max width/height (default 256)")
    args = ap.parse_args()
    w, h = convert_bmp_to_r2t(Path(args.src), Path(args.dst), args.max_dim)
    print(f"[R2T] {args.src} -> {args.dst} ({w}x{h} PSMT8)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
