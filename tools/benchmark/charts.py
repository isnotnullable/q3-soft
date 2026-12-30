#!/usr/bin/env python3
"""Regenerate the benchmark charts and table from benchmarks/*.json.

Ported from quake2-modern's tools/benchmark/charts.py (GPL v2).

    python3 tools/benchmark/charts.py        (from the repository root)

Reads every results file that benchmark.bat (or a timedemo with bench_out set)
wrote, and writes:
  docs/bench/fps-by-machine.svg        fps of each renderer on each machine
  docs/bench/index-<file>-<demo>.svg   each frame's fps against OpenGL 1's
                                       on the same frame (software/GL1,
                                       GL2/GL1); runs advance 10 ms of game
                                       time a frame, so frame N is the same
                                       picture in every renderer
and replaces the table between <!-- bench:begin --> and <!-- bench:end -->
in SOFT_CHANGES.md.  Standard library only.
"""
import glob, json, os, re, sys
from xml.sax.saxutils import escape

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "docs", "bench")
DOC = os.path.join(ROOT, "SOFT_CHANGES.md")
BASE = "opengl1"     # the reference renderer every frame is indexed to

# renderer -> (label, colour): categorical slots 1-3 of the docs palette,
# fixed per renderer so a renderer keeps its colour on every chart
REFS = [("soft", "Software", "#257de0"), ("opengl1", "OpenGL 1", "#f47230"), ("opengl2", "OpenGL 2", "#00b894")]
TEXT, TEXT2, GRID, SURFACE = "#191919", "#666666", "#e6e6e6", "#ffffff"
FONT = "font-family='system-ui, -apple-system, Segoe UI, sans-serif'"


def load():
    files = []
    for path in sorted(glob.glob(os.path.join(ROOT, "benchmarks", "*.json"))):
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
        d["_name"] = os.path.splitext(os.path.basename(path))[0]
        files.append(d)
    return files


def gpu_of(d):
    for r in d["runs"]:
        if r["renderer"] in ("opengl1", "opengl2") and r.get("gpu"):
            return r["gpu"]
    return "no GPU run"


def latest(d, demo, ref):
    """the last run of a renderer on a demo in a file"""
    runs = [r for r in d["runs"] if r.get("demo") == demo and r["renderer"] == ref]
    return runs[-1] if runs else None


def build_id(version):
    """the build's git hash from the version string ("ioq3 1.36_g1a2b3c4 ..."), else its version"""
    m = re.search(r"_g([0-9a-f]{7,})", version)
    if m:
        return m.group(1)
    parts = version.split()
    return parts[1] if len(parts) > 1 else (parts[0] if parts else "?")


def demos(d):
    seen = []
    for r in d["runs"]:
        if r.get("demo") not in seen:
            seen.append(r.get("demo"))
    return seen


def svg_text(x, y, s, size=12, color=TEXT, anchor="start", weight="normal"):
    return (f"<text x='{x:.1f}' y='{y:.1f}' font-size='{size}' fill='{color}' "
            f"text-anchor='{anchor}' font-weight='{weight}' {FONT}>{escape(s)}</text>")


def fps_chart(rows, path):
    """grouped horizontal bars: one group per machine and demo"""
    bar, gap, group_gap, left, right = 14, 2, 18, 360, 80
    width = 900
    top = 56
    height = top + len(rows) * (3 * (bar + gap) + group_gap) + 20
    vmax = max([r[ref] for r in rows for ref, _, _ in REFS if r.get(ref)] + [1])
    scale = (width - left - right) / vmax
    out = [f"<svg xmlns='http://www.w3.org/2000/svg' width='{width}' height='{height}' viewBox='0 0 {width} {height}'>",
           f"<rect width='100%' height='100%' fill='{SURFACE}'/>",
           svg_text(16, 24, "timedemo fps by machine (higher is faster)", 15, TEXT, weight="600")]
    lx = 16
    for ref, label, color in REFS:      # legend: three series
        out.append(f"<rect x='{lx}' y='36' width='10' height='10' rx='2' fill='{color}'/>")
        out.append(svg_text(lx + 14, 45, label, 12, TEXT2))
        lx += 90
    y = top
    for r in rows:
        clip = lambda t, n: t if len(t) <= n else t[:n - 1] + "…"
        out.append(svg_text(16, y + 12, clip(r["machine"], 50), 12, TEXT))
        out.append(svg_text(16, y + 28, clip(r["detail"], 56), 11, TEXT2))
        for i, (ref, label, color) in enumerate(REFS):
            v = r.get(ref)
            by = y + i * (bar + gap)
            if v is None:
                out.append(svg_text(left + 4, by + bar - 3, f"{label}: no run", 11, TEXT2))
                continue
            w = max(v * scale, 2)
            out.append(f"<path d='M{left},{by} h{w-4:.1f} q4,0 4,4 v{bar-8} q0,4 -4,4 h-{w-4:.1f} z' fill='{color}'/>")
            out.append(svg_text(left + w + 6, by + bar - 3, f"{v:.0f}", 11, TEXT))
        y += 3 * (bar + gap) + group_gap
    out.append("</svg>")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")


def rolling_median(xs, n=15):
    out = []
    for i in range(len(xs)):
        w = sorted(xs[max(0, i - n // 2): i + n // 2 + 1])
        out.append(w[len(w) // 2])
    return out


def index_chart(d, demo, path):
    """each frame's fps over OpenGL 1's on the same frame (ratio of frame times)"""
    gl = latest(d, demo, BASE)
    if not gl:
        return False
    series = []
    for ref, label, color in REFS:
        if ref == BASE:
            continue
        r = latest(d, demo, ref)
        if not r:
            continue
        n = min(len(r["frame_ms"]), len(gl["frame_ms"]))
        ratio = [gl["frame_ms"][i] / r["frame_ms"][i] if r["frame_ms"][i] > 0 else 0 for i in range(n)]
        series.append((label, color, rolling_median(ratio), r["fps"] / gl["fps"]))
    if not series:
        return False
    width, height, left, right, top, bottom = 900, 320, 56, 140, 48, 36
    n = max(len(s[2]) for s in series)
    vmax = max(1.2, max(max(s[2]) for s in series) * 1.05)
    px = lambda i: left + i * (width - left - right) / max(n - 1, 1)
    py = lambda v: top + (1 - v / vmax) * (height - top - bottom)
    out = [f"<svg xmlns='http://www.w3.org/2000/svg' width='{width}' height='{height}' viewBox='0 0 {width} {height}'>",
           f"<rect width='100%' height='100%' fill='{SURFACE}'/>",
           svg_text(16, 22, f"{demo}: each frame's speed against OpenGL 1's (1.0 = as fast as OpenGL 1)", 14, TEXT, weight="600"),
           svg_text(16, 38, f"{d['system']['cpu']} / {gpu_of(d)}; 100 frames per game second; median of 15 frames", 11, TEXT2)]
    step = 0.5 if vmax <= 3 else 1
    v = 0.0
    while v <= vmax:
        out.append(f"<line x1='{left}' x2='{width-right}' y1='{py(v):.1f}' y2='{py(v):.1f}' stroke='{GRID}' stroke-width='{1.5 if abs(v-1)<1e-6 else 1}'/>")
        out.append(svg_text(left - 6, py(v) + 4, f"{v:.1f}", 11, TEXT2, "end"))
        v += step
    for i in range(0, n, max(1, n // 6)):
        out.append(svg_text(px(i), height - bottom + 16, str(i), 11, TEXT2, "middle"))
    out.append(svg_text((left + width - right) / 2, height - 6, "frame", 11, TEXT2, "middle"))
    for label, color, ys, overall in series:
        pts = " ".join(f"{px(i):.1f},{py(y):.1f}" for i, y in enumerate(ys))
        out.append(f"<polyline points='{pts}' fill='none' stroke='{color}' stroke-width='2' stroke-linejoin='round'/>")
        out.append(svg_text(width - right + 8, py(ys[-1]) + 4, f"{label} {overall:.2f}x", 12, TEXT))
    out.append("</svg>")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    return True


def main():
    files = load()
    os.makedirs(OUT, exist_ok=True)
    rows, table, images = [], [], []
    table.append("| Machine | GPU | Demo | Resolution | Build | Software | OpenGL 1 | OpenGL 2 | Software / OpenGL 1 |")
    table.append("|---|---|---|---|---|---|---|---|---|")
    for d in files:
        for demo in demos(d):
            got = {ref: latest(d, demo, ref) for ref, _, _ in REFS}
            any_run = next(r for r in got.values() if r)
            row = {"machine": f"{d['system']['cpu']} ({d['system']['logical_cores']} threads)",
                   "detail": f"{gpu_of(d)}; {demo}; {any_run['width']}x{any_run['height']}"}
            for ref, _, _ in REFS:
                row[ref] = got[ref]["fps"] if got[ref] else None
            rows.append(row)
            cell = lambda r: (f"{r['fps']:.1f} (1% low {1000 / r['p99_ms']:.0f})" if r and r.get("p99_ms") else "–")
            ratio = (f"{got['soft']['fps'] / got[BASE]['fps']:.2f}x" if got["soft"] and got[BASE] else "–")
            table.append(f"| {d['system']['cpu']}, {d['system']['logical_cores']} threads | {gpu_of(d)} | {demo} | "
                         f"{any_run['width']}x{any_run['height']} | {build_id(any_run.get('build', ''))} | "
                         f"{cell(got['soft'])} | {cell(got['opengl1'])} | {cell(got['opengl2'])} | {ratio} |")
            name = f"index-{d['_name']}-{demo}.svg"
            if index_chart(d, demo, os.path.join(OUT, name)):
                images.append(f"![{d['system']['cpu']}, {demo}: each frame against OpenGL 1](docs/bench/{name})")
    if not rows:
        print("no results in benchmarks/")
        return
    fps_chart(rows, os.path.join(OUT, "fps-by-machine.svg"))

    block = ("<!-- bench:begin -->\n![timedemo fps by machine](docs/bench/fps-by-machine.svg)\n\n"
             + "\n".join(table) + "\n\n" + "\n\n".join(images) + "\n<!-- bench:end -->")
    with open(DOC, encoding="utf-8") as f:
        doc = f.read()
    if "<!-- bench:begin -->" not in doc:
        print("SOFT_CHANGES.md has no <!-- bench:begin --> marker; charts written only")
        return
    doc = re.sub(r"<!-- bench:begin -->.*?<!-- bench:end -->", lambda m: block, doc, flags=re.S)
    with open(DOC, "w", encoding="utf-8") as f:
        f.write(doc)
    print(f"{len(files)} file(s), {len(rows)} row(s): charts and table updated")


if __name__ == "__main__":
    main()
