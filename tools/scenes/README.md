# Golden-image tests

Pictures rendered by `renderer_opengl1` are the reference; every other
renderer's picture of the same moment is compared against them pixel by
pixel. Ported from quake2-modern's `tools/scenes`, plus the golden-image
compare Quake 2 doesn't have.

**The reference pictures contain game art: keep them outside the
repository.** Make them once per machine from your own `baseq3`.

## Two kinds of pictures

- **Demo frames.** The demo (default `four`) plays as a timedemo advancing
  10 ms a frame, 100 frames a game second, and the frames listed in
  `bench_shots` are saved as `<demo>-<renderer>-<frame>.tga`. Frame N is the
  same game moment in every renderer.
- **Scenes.** Each `*.cfg` here (not starting with `_`) loads a map with
  `devmap`, waits with `waitready` until the player is in, puts the eye at a
  fixed spot with `setviewpos`, waits a fixed number of frames under
  `fixedtime 10`, takes a `screenshot` and quits. Start from
  `_template.cfg.txt`; find a spot in game with `/viewpos`. Planned scenes,
  one per shader feature: lightmapped wall, multi-stage blend (`q3dm1`
  lava), alpha test (grates), `tcMod` scroll/turb, `deformVertexes`
  (flags, autosprite), fog volume, sky with clouds, curved patch, MD3 model
  with light grid, weapon (depth hack), marks, rail and lightning beams,
  flares (`r_flares 1` scene of its own), dynamic lights.

Both use `com_seed 1` (the same random effects every run), `r_dynamiclight 1`
and `r_flares 0`, so both renderers catch the same moment.

## Running

Windows (PowerShell):

```powershell
powershell -ExecutionPolicy Bypass -File tools\scenes\run-golden.ps1 -Game C:\Games\q3-soft -Out C:\q3-golden
python tools\scenes\compare.py C:\q3-golden\opengl1 C:\q3-golden\soft
```

Linux, headless under Xvfb (OpenGL on Mesa llvmpipe):

```sh
tools/scenes/run-golden.sh <game dir> /tmp/q3-golden opengl1 soft
python3 tools/scenes/compare.py /tmp/q3-golden/opengl1 /tmp/q3-golden/soft
```

`compare.py` prints PSNR, the share of pixels where any channel is off by
more than `--tolerance` (default 8 of 255) and the largest difference for
each picture, writes a diff picture (grey where they agree, red where they
don't), and exits with 1 if any picture is below `--min-psnr` (40 dB) or
above `--max-off` (0.5%). Standard library only.

Commands the scenes use: `waitready` (q3-soft: holds the script until the
map is in), `wait N` (N frames), `setviewpos x y z yaw` and `viewpos` (stock
Quake 3, cheats on with `devmap`), `fixedtime` (cheat), `screenshot`.
