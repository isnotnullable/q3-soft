# Benchmarks

One command runs every renderer (software, OpenGL 1, OpenGL 2) on the
benchmark demos and writes one results file for the machine, ready to commit.
Ported from quake2-modern's `tools/benchmark`.

## Frame by frame at 100 fps

Stock Quake 3's `timedemo` advances 50 ms of game time each frame (20
pictures a game second). The benchmark sets `cl_timedemoMsec 10`, so each
frame advances 10 ms: **100 pictures a game second**, and they are the same
100 moments in every renderer. Frame N of the software run is the same
picture as frame N of the OpenGL 1 run, so the runs compare frame by frame
(`charts.py` draws each frame's speed against OpenGL 1's on that frame), and
the same frames can be saved as golden images (`bench_shots`, see
[../scenes](../scenes/README.md)). `demo four` is about 2.5 minutes of
game time, so a run is roughly 15,000 frames.

## Running

Copy `benchmark.bat` and `benchmark.ps1` next to `ioquake3.exe` and run
`benchmark.bat` (double-click it, or `.\benchmark.bat` in PowerShell). To pick
demos, renderers or the resolution, run the script directly:

```powershell
powershell -ExecutionPolicy Bypass -File benchmark.ps1 -Demos four,stress -Renderers soft,opengl1 -Width 2560 -Height 1440
```

By default it runs `four` (the demo inside Quake 3's `pak0.pk3`), plus
`stress` when `baseq3\demos\stress.dm_68` is there, at 1920x1080 in a window,
with vsync, the frame cap and sound off. Renderers that aren't next to the
game are skipped. The game's home folder is pointed at a scratch folder
(`bench-home\`), so your `q3config.cfg`, profiles and screenshots are not
touched. If any run gives no result, the script names it and exits with 1.

The results go to `benchmarks\<date>-<cpu>-<gpu>.json` next to the game. That
file holds:

- the system: CPU model and instruction sets (SSE2 to AVX-512, so a CPU
  without AVX2 such as Bulldozer shows as such), logical cores, RAM, OS
  version;
- for each run: date, build, demo, renderer, GPU and driver strings,
  resolution, the settings that matter for speed (including
  `timedemo_msec`), frames, seconds, fps, median and 99th-percentile frame
  time, and every frame's time in ms, split into where it went: drawing the
  frame (`render_ms`), putting it on screen (`present_ms`, the buffer swap),
  and for the software renderer the part its threads drew together
  (`jobs_ms`).

It holds no user name, computer name, paths, serial numbers or addresses.

On other systems, any timedemo with `bench_out` set writes the same file:

```sh
./ioquake3 +set cl_renderer opengl1 +set cl_timedemoMsec 10 +set bench_out bench.json \
    +set bench_demo four +set bench_quit 1 +set timedemo 1 +demo four
```

A second baseline worth recording: `opengl1` on **Mesa llvmpipe** (Linux:
`LIBGL_ALWAYS_SOFTWARE=1`), the best general-purpose CPU OpenGL. Beating it is
the software renderer's first real target.

### Engine cvars

| Cvar | Default | What it does |
|---|---|---|
| `bench_out` | empty | Results file a timedemo adds its run to |
| `bench_demo` | empty | Demo name written into the run |
| `bench_quit` | 0 | 1: quit when the timedemo ends, or when it can't be played |
| `bench_shots` | empty | Timedemo frame numbers to screenshot, e.g. `"100 500 1200"` |
| `cl_timedemoMsec` | 50 | Game time each timedemo frame advances (stock 50; benchmarks 10) |
| `com_seed` | empty | Fixed random seed (command line only), for repeatable pictures |

## Charts

Put results files in the repository's `benchmarks/` folder and run, from the
repository root:

```powershell
python tools\benchmark\charts.py
```

It writes `docs/bench/fps-by-machine.svg` (each renderer's fps on each
machine), `docs/bench/index-<file>-<demo>.svg` (each frame's speed against
OpenGL 1's on the same frame, for software and OpenGL 2), and the table
between the `bench:begin` and `bench:end` markers in `SOFT_CHANGES.md`. It
needs only Python 3's standard library.

## Uploading results

`benchmark.ps1 -Upload` (or `benchmark.bat -Upload`) opens a pull request
that adds the results file to `benchmarks/`; it never pushes to `main`. It
needs a GitHub token, set up once:

1. On GitHub: Settings → Developer settings → Personal access tokens →
   Fine-grained tokens → Generate new token.
   - Repository access: *Only select repositories* → `q3-soft`.
   - Permissions: *Contents* read and write, *Pull requests* read and write.
   - Pick an expiry; nothing else is needed.
2. In PowerShell, store it in your user environment without it showing on
   screen or in the command history:

   ```powershell
   $t = Read-Host 'Paste the token' -AsSecureString
   [Environment]::SetEnvironmentVariable('Q3_BENCH_TOKEN',
       [Net.NetworkCredential]::new('', $t).Password, 'User')
   ```

   Open a new window afterwards so it is picked up. To remove it later:
   `[Environment]::SetEnvironmentVariable('Q3_BENCH_TOKEN', $null, 'User')`.

If the GitHub CLI (`gh`) is installed and signed in, the script uses it
instead and no token needs setting up.

The token is only read from that variable (or from `gh`). It is never put on
a command line, written to a file or into the results, and the script never
asks for a password.
