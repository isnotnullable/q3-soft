# q3-soft

A fork of [ioquake3](https://github.com/ioquake/ioq3) that adds a **CPU-only
software renderer** for Quake III Arena: `renderer_soft`, chosen with
`cl_renderer soft`. It aims to draw the game exactly the way ioquake3's
OpenGL 1 renderer does (same shaders, blending, lightmaps, fog, true colour)
at playable rates on a modern many-core CPU, with no GPU or 3D driver at all.
Useful in VMs, on remote desktops, on CI machines and as a deterministic
reference picture for testing other renderers.

**Status:** early. The benchmark and golden-image harness work with the
OpenGL 1 renderer. The software renderer opens its own window with no GPU
and draws menus and the console; the 3D view goes through the same plain C
reference path and is being checked against OpenGL 1 next. What's done, in
progress and planned, and every change, is in
[SOFT_CHANGES.md](SOFT_CHANGES.md), the project's one living document.

- **Game data:** none is included. You need your own copy of Quake III Arena
  (`baseq3/pak0.pk3` and the point-release paks); tests and benchmarks read
  it from a path on your machine.
- **Building:** CMake, as for ioquake3; see
  [SOFT_CHANGES.md: Building](SOFT_CHANGES.md#building).
- **Benchmarks:** [tools/benchmark](tools/benchmark/README.md), frame by frame
  at 100 frames a game second against OpenGL 1.
- **Golden-image tests:** [tools/scenes](tools/scenes/README.md).
- **Licence:** GPL v2, like ioquake3 and id's Quake III Arena source release
  ([LICENSE](LICENSE), the same text as ioquake3's
  [COPYING.txt](COPYING.txt)); every external piece is listed in
  [THIRD_PARTY.md](THIRD_PARTY.md).

## Running

Build it (above) and copy your own Quake 3 data into
`build/Release/baseq3/`. Then start the game:
- **On Windows:** use one of the batch files in
  [tools/launch](tools/launch/README.md). `q3-soft.bat` starts the software
  renderer, and `q3-opengl1.bat` starts the OpenGL 1 reference.
- **On any system:** run `ioquake3 +set cl_renderer soft`.

## Based on ioquake3

q3-soft is a fork of [ioquake3](https://github.com/ioquake/ioq3), which
provides the engine, the build system and the OpenGL renderers; it is not
ioquake3 itself, and bugs in q3-soft's own changes belong here, not upstream.
ioquake3's own README (build notes for every platform, cvars it adds, and its
credits) is kept as [docs/ioquake3-README.md](docs/ioquake3-README.md).
