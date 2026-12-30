# q3-soft: what changed

This tree is [ioquake3](https://github.com/ioquake/ioq3) with one goal: a
**CPU-only renderer** (`renderer_soft`, chosen with `cl_renderer soft`) that
draws Quake 3 the way `renderer_opengl1` does, at playable rates on a modern
many-core CPU, with no GPU or 3D driver at all.

This is the project's one living document: the scope rule, what's done, in
progress and planned, every change by topic, and a per-commit changelog.
Every pull request updates it in the same change, and checks README.md, this
file and every other .md file for stale text. [README.md](README.md) covers
what this is, game data and the licence (ioquake3's own README is kept as
[docs/ioquake3-README.md](docs/ioquake3-README.md));
[THIRD_PARTY.md](THIRD_PARTY.md) lists every external piece.

## Contents

1. [Scope rule](#scope-rule)
2. [Status](#status)
3. [Plan](#plan)
4. [Building](#building)
5. [Benchmarks](#benchmarks)
6. [Golden-image tests](#golden-image-tests)
7. [Software renderer](#software-renderer)
8. [New cvars and commands](#new-cvars-and-commands)
9. [Conventions](#conventions)
10. [Changelog](#changelog)

## Scope rule

**The reference picture is OpenGL 1's.** The software renderer draws the same
shaders, blending, lightmaps, fog and true colour as `renderer_opengl1`; it is
never "improved" or given a different look by default. A new look (point
sampling, for example) is an option, off by default.

- No gameplay changes. Engine changes are limited to what the renderer and
  its test harness need.
- No game data in this repository: no `pak*.pk3`, maps, models, textures or
  reference screenshots. Tests and benchmarks read the player's own `baseq3`
  from a path on their machine, and golden images live outside the
  repository.
- No third-party binaries beyond what ioquake3 itself ships.

## Status

As of 2026-12-30.

### Done

- **Phase 1, repository and harness**
  ([PR #1](https://github.com/isnotnullable/q3-soft/pull/1)):
  - fork set-up, this document, the GPL v2 `LICENSE`, and q3-soft's own README
  - CI on Linux x64, Windows x64 (MSVC, MinGW) and macOS ARM64
  - the benchmark kit with 100-fps frame-by-frame timedemos, and the
    golden-image runner and compare
- **Phase 2, non-GL window**
  ([PR #2](https://github.com/isnotnullable/q3-soft/pull/2)): `renderer_soft`
  opens a window with no GL context, presents a 32-bit frame, and draws
  through a software GL 1.1 subset under `renderer_opengl1`'s unchanged code.
  Menus and the console work.
- **Phase 3, reference rasterizer, the part that can be checked without game
  data** ([PR #2](https://github.com/isnotnullable/q3-soft/pull/2)):
  - gamma and overbright as GL1 does them
  - mip level per 2x2 quad, and trilinear filtering
  - an 8-bit stencil buffer (`cg_shadows 2`)
  - lines, points and polygon mode line (`r_showtris`)
  - fixes from the first code review
  - `swgl_test`, which checks 11 scenes against Mesa llvmpipe in CI; all
    pass
- Launch batch files for Windows (`tools/launch`).

### In progress

- **Phase 3, checked on real game data.** No Quake 3 data is in this
  repository or on the build machines. The world, models, sky, fog, flares
  and marks already go through the software path, but they haven't been
  compared with GL1 on real maps. The next step is a golden-image run and a
  benchmark on M's own copy (see the Plan).

### Open pull requests

- None.

## Plan

Each phase ends with golden-image comparisons and a benchmark run recorded
here.

1. ~~**Repository and harness.**~~ Done (PR #1). ioquake3 fork, CMake
   builds and CI, this document, the conventions, the benchmark kit and the
   golden-image runner, working with GL1.
2. ~~**Non-GL window and present.**~~ Done (PR #2). `cl_renderer soft` opens
   a window without GL, and menus and the console work.
3. **Single-threaded reference rasterizer** in plain C. Goal: it matches GL1
   in every scene within the golden tolerance.
   - Done (PR #2):
     - perspective-correct texcoords and colour
     - depth test and write, every blend mode, alpha test, cull, depth range
       and bias, clamp and repeat
     - nearest, bilinear and trilinear filtering with mips per 2x2 quad
     - stencil, lines, and gamma and overbright as GL1 does them
     - `swgl_test`, which checks all of these against a real GL in CI
   - Left:
     1. **Golden images on real data.** Run `tools/scenes/run-golden.ps1` on
        M's machine with their own `baseq3`, using the demo frames of
        `demo four` plus the shader-feature scenes (`viewpos` coordinates to
        be picked there), then fix what differs. Expected suspects: fog,
        flares (depth read-back), sky, `r_dynamiclight` passes, video
        textures.
     2. **First benchmark on real data:** software against GL1 and GL1 on
        llvmpipe, recorded here with `charts.py`. Being slow is expected
        here (one thread, plain C); this run is the baseline for phase 4.
4. **Threaded tiles.** quake2-modern's thread pool; parallel setup and
   binning; per-tile raster replayed in submission order; parallel present.
   Goal: near-linear scaling to 8 cores.
5. **Fused shader stages.** One per-pixel loop per shader where legal, fog
   and dynamic lights folded in.
6. **SIMD.** SSE2 baseline, AVX2 by CPUID, NEON; the C path kept as the
   reference with pixel-exact tests.
7. **Profiling round** on the owner's machines (Threadripper 2990WX, Ryzen 7,
   Bulldozer) against GL1 and GL1 on Mesa llvmpipe, with per-frame indexed
   charts.
8. **Options and polish:** point sampling, `r_vertexlight`, resolution
   scale, screenshots and video capture, a mod compatibility list.

Target: 1080p at 60 fps or better in `demo four` on an 8-core Zen 2/3
desktop with bilinear filtering, and always faster than GL1 on llvmpipe on
the same machine.

Working decisions (confirm or change): fork of ioquake3; Windows x64 first
with Linux x64 and macOS ARM64 in CI; blob shadows (`cg_shadows 1`) as the
default, with stencil volume shadows (`cg_shadows 2`) also working since
Phase 3; strict GL1 parity, with point sampling as a later option.

## Building

Same as ioquake3 (CMake). On Windows, in PowerShell from the repository root:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
```

On Linux and macOS:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The game, renderers and game modules land in `build/Release`. To launch it
with a chosen renderer on Windows, copy the batch files from
[tools/launch](tools/launch/README.md) (`q3-soft.bat`, `q3-opengl1.bat`,
`q3-opengl2.bat`) next to `ioquake3.exe`. Copy your own
`baseq3\pak0.pk3` to `pak8.pk3` into `build\Release\baseq3\` (or set
`fs_basepath` to your Quake 3 folder) to play or test.

CI (`.github/workflows/build.yml`) builds Linux x64, Windows x64 (MSVC and
MinGW) and macOS ARM64 on every push and pull request, and on Linux runs
`swgl_test` against Mesa llvmpipe (see [Software renderer](#software-renderer)).

## Benchmarks

`tools/benchmark` (from quake2-modern): `benchmark.bat` / `benchmark.ps1` run
each renderer through `demo four` (and a stress demo when present) and
write one JSON file per machine, with **every frame's time**. Runs advance
10 ms of game time a frame (`cl_timedemoMsec 10`), 100 frames a game second,
so frame N is the same picture in every renderer and `charts.py` indexes each
frame's speed to OpenGL 1's on the same frame. See
[tools/benchmark/README.md](tools/benchmark/README.md).

Results (written by `charts.py`):

<!-- bench:begin -->
No results yet.
<!-- bench:end -->

## Golden-image tests

`tools/scenes`: `run-golden.ps1` / `run-golden.sh` render chosen frames of a
demo (`bench_shots`) and scripted scenes in each renderer, and `compare.py`
compares them with OpenGL 1's pictures (PSNR, share of pixels off by more
than a tolerance, diff pictures). Reference pictures stay outside the
repository. See [tools/scenes/README.md](tools/scenes/README.md).

## Software renderer

Design (from the handoff brief): keep `renderer_opengl1`'s front end (BSP,
PVS, shader parsing, `deformVertexes`, `rgbGen`, `alphaGen`, `tcGen`, `tcMod`,
curves, models, sky, marks, flares, all already on the CPU) and replace its
GL back end with a small software GL 1.x subset: a z-buffered triangle
rasterizer that takes the `tess` arrays and the stage state (`GLS_*` bits).
Later phases bin triangles into screen tiles and rasterize tiles on every
core, in submission order.

**Phase 2 (branch `phase2-window`): the window and 2D work.** `renderer_soft`
is built from `renderer_opengl1`'s own sources plus two new files, so the
front end and back end are id's code unchanged:

- `code/sdl/sdl_swimp.c` takes the place of `sdl_glimp.c`: an SDL window with
  no GL context, and each frame copied into the window's own surface
  (`SDL_UpdateWindowSurface`). No OpenGL library is linked or loaded (macOS:
  the OpenGL framework is left out of the link).
- `code/renderersoft/sw_gl.c` is the GL 1.1 subset that renderer calls,
  in plain C on one thread: matrices, vertex arrays and immediate mode,
  clipping (frustum and user clip plane 0), viewport and depth range,
  polygon offset, culling, scissor, perspective-correct texcoords and
  colours, texture environments, nearest and bilinear filtering with
  per-pixel mip selection, repeat and clamp, alpha test, every blend factor,
  depth test and write, colour masks, and `glReadPixels` for screenshots.
  `renderer_opengl1` is told there is one texture unit, so collapsed stages
  are drawn in two passes, which gives the same picture.

Not yet in Phase 2: stencil (blob shadows only), and lines and points
(`r_showtris` drew nothing); both came in Phase 3, below. The world, models, sky and fog already go through this path,
as a reference that is correct before it is fast.

**Phase 3 (branch `phase3-reference`), in progress:**

- **Gamma and overbright as GL1 does them.** GL1 sets a hardware gamma ramp
  for `r_gamma` and, in fullscreen only, for overbright lighting
  (`R_SetColorMappings`), and applies the same table to its screenshots.
  `renderer_soft` reports gamma support the same way and applies the ramp
  while copying each frame to the window, so the picture matches GL1's in
  windowed and fullscreen modes (`r_ignorehwgamma 1` turns it off, as in
  GL1).
- **Mip level per 2x2 pixel quad**, from the texture coordinate differences
  across the quad, like a GPU; and **trilinear** filtering
  (`GL_LINEAR_MIPMAP_LINEAR`), blending the two levels around the computed
  level.
- **8-bit stencil buffer** (branch `phase3-stencil`): every stencil function
  with reference and value mask, the write mask, `KEEP`/`ZERO`/`REPLACE`/
  `INCR`/`DECR`/`INVERT` (saturating), stencil clears under the scissor, and
  GL's fragment order (alpha, stencil, depth; the fail and depth-fail ops run
  on discarded fragments, and with colour writes off). `renderer_soft` now
  reports 8 stencil bits (0 with `r_stencilbits 0`), so `cg_shadows 2` volume
  shadows and `r_measureOverdraw` (stencil read-back) work as in GL1.
- **Lines and points of width 1** (branch `phase3-stencil`): `GL_LINES`,
  `GL_LINE_STRIP`, `GL_LINE_LOOP` and `GL_POINTS`, clipped to the frustum and
  user plane, drawn by a diamond-exit-style rule with depth, colour and
  texture interpolated, and `glPolygonMode GL_LINE` (outlines without the
  inner diagonals of quads), so `r_showtris` and `r_shownormals` draw.
  `glLineWidth` other than 1 is ignored.
- **Conformance test, `swgl_test`** (`-DBUILD_SWGL_TEST=ON`): draws 11 scenes
  from generated textures and geometry (no game data) with exactly the same
  GL calls, once through the software subset and once through a real OpenGL,
  and `tools/scenes/compare.py` compares them. CI runs it on Mesa llvmpipe on
  every push. Current results against llvmpipe at 320x240:

  | Scene | What it covers | PSNR | Pixels off > 8/255 |
  |---|---|---|---|
  | floor | perspective, mipmaps (`LINEAR_MIPMAP_NEAREST`), repeat | 64.7 dB | 0% |
  | trilinear | `LINEAR_MIPMAP_LINEAR` | 56.7 dB | 0% |
  | blend | the 12 blend modes Quake 3 shaders use | 51.6 dB | 0.04% |
  | alphatest | `GT0`, `LT128`, `GE128` | exact | 0% |
  | multipass | texture, lightmap with depth `EQUAL` and `DST_COLOR ZERO`, additive pass | 64.7 dB | 0% |
  | polyoffset | decal with GL1's polygon offset on a slanted wall | 64.6 dB | 0% |
  | cullcliprange | front/back culling, user clip plane, depth range hack, scissor | 69.0 dB | 0% |
  | wrapfilter | nearest/linear magnification, repeat/clamp, vertex colours | 64.0 dB | 0% |
  | stencil | shadow volumes: `INCR`/`DECR` with front/back culling, colour and depth writes off, then `NOTEQUAL 0` darkening | 53.8 dB | 0.009% |
  | stencilops | `REPLACE`, `INVERT`, `INCR`/`DECR` saturation, `ZERO` on fail, depth-fail op, write and value masks, scissored stencil clear, all 8 functions | 54.3 dB | 0% |
  | lines | line list, strip, loop and points over textured geometry with depth test, through the near plane and off screen; polygon mode line | 48.8 dB | 0.007% |

  Per-pixel mip selection (the first try) failed the floor scene at 43 dB
  with 0.7% of pixels off along mip boundaries; per-quad selection fixed it.

First check, with a stub game folder of our own (no Quake 3 data), 640x480,
against `renderer_opengl1` on Mesa llvmpipe: the menu screen matches at
46.7 dB PSNR with 0.012% of pixels off by more than 8/255; the console
screen differs only in console text that isn't the same in the two runs
(each run's log names its renderer) and the blinking cursor.

## Fixes from the first code review

A read-only review of phases 1 to 3 found, and this branch fixes:

- `bench_quit 1` quit as soon as the demo started (`demo` disconnects
  first); now a benchmark is armed only after that, and quits when the demo
  ends or fails.
- `com_seed` was read before the command line was parsed, so it never took
  effect; it is now applied right after.
- The rasterizer could reverse a triangle's attribute gradients when two
  vertices had nearly the same depth (a leftover orientation check; the
  gradients were already right for either winding): wrong depth and
  texturing on single triangles. The check is gone.
- `haveClampToEdge` wasn't set, so GL1's code pulled sky texture
  coordinates in by half a texel, unlike real GL1.
- `waitready` could hold the console forever if a map didn't load; it now
  gives up after about 300 frames disconnected.
- `run-golden.sh` broke on paths with spaces; `charts.py` showed the build
  year instead of its git hash.
- Smaller GL details: deleting the bound texture unbinds it, and a depth
  clear honours the depth mask.

## New cvars and commands

| Name | Default | What it does |
|---|---|---|
| `bench_out` | empty | Benchmark results file a timedemo adds its run to |
| `bench_demo` | empty | Demo name written into the run |
| `bench_quit` | 0 | Quit when the benchmark timedemo ends or can't be played |
| `bench_shots` | empty | Timedemo frame numbers to screenshot (golden images) |
| `cl_timedemoMsec` | 50 | Game time each timedemo frame advances; 10 gives 100 frames a game second |
| `com_seed` | empty | Fixed random seed, set on the command line |
| `waitready` | command | Holds a script until the map is in and the game is drawing |
| `cl_renderer soft` | | Chooses the software renderer (`renderer_soft`) |

`r_bench_present_ms` and `r_bench_jobs_ms` are set by the renderers for the
benchmark's per-frame split; they aren't settings.

## Conventions

- **Privacy:** no personal name or email in commits, files or metadata.
  Commits use `368814922+isnotnullable@users.noreply.github.com`. The owner
  is referred to only as **M** in docs, commits and pull requests.
- **Authors:** the owner's own changes are `isnotnullable`; AI-made commits
  are `isnotnullable (<model> <version>)`, for example
  `isnotnullable (Opus 5.5)`.
- **Timestamps:** commits are made in UTC (`TZ=UTC`) and carry a trailer
  `Timestamp: YYYY-MM-DDTHH:MM:SS.mmmZ`.
- **Merges:** pull requests are merged locally with `git merge --no-ff` under
  `TZ=UTC` with the author tag above, not with GitHub's merge button.
- **This document** is updated with README.md in the same commit or pull
  request as every change; before opening or merging a pull request, every
  `.md` file is checked for stale status, numbers and claims.
- **Benchmarks** are published with the machine (CPU, GPU) and the build
  hash.
- Commands for the owner are given in PowerShell.

## Changelog

Newest first: short hash, date (UTC), author, one line. Commits before the
fork are ioquake3's own history.

- 2026-12-30 isnotnullable (Opus 5.5): CI: a macOS ARM64 job that gets no runner no longer fails the whole run
- 2026-12-30 isnotnullable (Opus 5.5): README.md is q3-soft's own; ioquake3's README moved to docs/ioquake3-README.md
- 2026-12-24 isnotnullable (Opus 5.5): Fixes from the code review (bench_quit, com_seed, gradient flip, sky clamp, waitready, scripts) and launch batch files
- 2026-12-24 isnotnullable (Opus 5.5): 8-bit stencil buffer (cg_shadows 2, r_measureOverdraw), lines, points and polygon mode line, three new swgl_test scenes
- 2026-12-24 isnotnullable (Opus 5.5): Phase 3: gamma and overbright like GL1, per-quad mips, trilinear, swgl_test conformance test in CI
- 2026-12-24 isnotnullable (Opus 5.5): LICENSE file with the GPL v2 text, so GitHub shows the project's licence (the MIT LICENSE from the first commit was removed: GPL v2 code can't be relicensed)
- 2026-12-19 isnotnullable (Opus 5.5): Phase 2: renderer_soft, a window with no GL and a software GL 1.1 subset under renderer_opengl1
- `fbdae434` 2026-12-19 isnotnullable (Opus 5.5): Phase 1 harness: living doc, THIRD_PARTY.md, CI, benchmark kit with 100 fps frame-by-frame timedemos, golden-image runner and compare
- `52088b9e` ioquake3 upstream: General tidy-up to Huff_Decompress (fixes #894), the fork point
