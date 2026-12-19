#!/usr/bin/env python3
"""Golden-image compare: each test picture against its reference.

    python3 tools/scenes/compare.py <reference dir> <test dir> [<diff dir>]
        [--tolerance 8] [--min-psnr 40] [--max-off 0.5]

Pairs pictures by name after the renderer part: a reference
`four-opengl1-000500.tga` goes with a test `four-soft-000500.tga` (the
names bench_shots and the scene scripts write: <scene>-<renderer>[-<frame>]).
For each pair it prints PSNR, the share of pixels where any channel is off by
more than --tolerance (0-255), and the largest difference, and writes a diff
picture to <diff dir> (default <test dir>/diff): grey where the pictures
agree, red where they differ, brighter the more they do.

A pair passes when PSNR >= --min-psnr dB and the share off <= --max-off %.
Exit code 1 when any pair fails or a test picture has no reference.

Reads uncompressed and RLE TGA (what the game's `screenshot` writes) and
writes PNG. Standard library only, so it runs anywhere Python 3 does.
Reference pictures contain game art: keep them outside the repository.
"""
import argparse, math, os, re, struct, sys, zlib


def read_tga(path):
    with open(path, "rb") as f:
        data = f.read()
    idlen, cmaptype, itype = data[0], data[1], data[2]
    w, h = struct.unpack_from("<HH", data, 12)
    bpp, desc = data[16], data[17]
    if cmaptype != 0 or itype not in (2, 10) or bpp not in (24, 32):
        raise ValueError(f"{path}: unsupported TGA (type {itype}, {bpp} bpp)")
    px = bpp // 8
    pos = 18 + idlen
    n = w * h
    if itype == 2:
        raw = data[pos:pos + n * px]
    else:
        out = bytearray()
        while len(out) < n * px:
            c = data[pos]; pos += 1
            count = (c & 0x7F) + 1
            if c & 0x80:
                out += data[pos:pos + px] * count; pos += px
            else:
                out += data[pos:pos + count * px]; pos += count * px
        raw = bytes(out[:n * px])
    # to top-down RGB rows
    rgb = bytearray(n * 3)
    rgb[0::3] = raw[2::px]
    rgb[1::3] = raw[1::px]
    rgb[2::3] = raw[0::px]
    if not desc & 0x20:     # bottom-up
        rows = [rgb[y * w * 3:(y + 1) * w * 3] for y in range(h)]
        rgb = bytearray(b"".join(reversed(rows)))
    return w, h, bytes(rgb)


def write_png(path, w, h, rgb):
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    rows = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def compare(a, b, tolerance):
    """PSNR, share of pixels off by more than tolerance, max diff, diff picture"""
    n = len(a) // 3
    sq = 0
    off = 0
    maxd = 0
    diff = bytearray(len(a))
    for i in range(n):
        j = i * 3
        d0 = a[j] - b[j]; d1 = a[j + 1] - b[j + 1]; d2 = a[j + 2] - b[j + 2]
        sq += d0 * d0 + d1 * d1 + d2 * d2
        m = max(abs(d0), abs(d1), abs(d2))
        if m > maxd:
            maxd = m
        if m > tolerance:
            off += 1
            v = min(255, 96 + m * 4)
            diff[j] = v; diff[j + 1] = 0; diff[j + 2] = 0
        else:
            g = (a[j] * 77 + a[j + 1] * 150 + a[j + 2] * 29) >> 10   # dim grey of the reference
            diff[j] = diff[j + 1] = diff[j + 2] = g
    mse = sq / (n * 3)
    psnr = float("inf") if mse == 0 else 10 * math.log10(255 * 255 / mse)
    return psnr, 100.0 * off / n, maxd, bytes(diff)


NAME = re.compile(r"^(?P<scene>.+?)-(?P<ref>[a-z0-9_]+?)(?P<frame>-\d+)?\.tga$", re.I)


def key(fname):
    m = NAME.match(fname)
    return (m.group("scene"), m.group("frame") or "") if m else None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("reference")
    ap.add_argument("test")
    ap.add_argument("diff", nargs="?")
    ap.add_argument("--tolerance", type=int, default=8)
    ap.add_argument("--min-psnr", type=float, default=40.0)
    ap.add_argument("--max-off", type=float, default=0.5)
    args = ap.parse_args()
    diffdir = args.diff or os.path.join(args.test, "diff")
    os.makedirs(diffdir, exist_ok=True)

    refs = {}
    for f in os.listdir(args.reference):
        k = key(f)
        if k:
            refs[k] = os.path.join(args.reference, f)
    tests = sorted(f for f in os.listdir(args.test) if key(f))
    if not tests:
        print("no test pictures (*.tga) in", args.test)
        return 1

    failed = 0
    print(f"{'picture':40} {'PSNR dB':>8} {'off %':>7} {'max':>4}  result")
    for f in tests:
        k = key(f)
        ref = refs.get(k)
        if not ref:
            print(f"{f:40} {'':>8} {'':>7} {'':>4}  no reference")
            failed += 1
            continue
        wa, ha, a = read_tga(ref)
        wb, hb, b = read_tga(os.path.join(args.test, f))
        if (wa, ha) != (wb, hb):
            print(f"{f:40} size {wb}x{hb} vs reference {wa}x{ha}  FAIL")
            failed += 1
            continue
        psnr, off, maxd, diff = compare(a, b, args.tolerance)
        ok = psnr >= args.min_psnr and off <= args.max_off
        failed += not ok
        write_png(os.path.join(diffdir, os.path.splitext(f)[0] + "-diff.png"), wa, ha, diff)
        print(f"{f:40} {psnr:8.2f} {off:7.3f} {maxd:4d}  {'ok' if ok else 'FAIL'}")
    print(f"{len(tests) - failed} of {len(tests)} passed (tolerance {args.tolerance}, "
          f"PSNR >= {args.min_psnr} dB, off <= {args.max_off}%); diff pictures in {diffdir}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
