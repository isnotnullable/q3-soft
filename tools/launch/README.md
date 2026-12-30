# Launching the game

Windows batch files that start Quake 3 with a chosen renderer. Copy them next
to `ioquake3.exe` (in a build, `build\Release\`) and double-click one:

| File | Renderer |
|---|---|
| `q3-soft.bat` | `renderer_soft`, the software renderer (no GPU or 3D driver) |
| `q3-opengl1.bat` | `renderer_opengl1`, the reference picture the software renderer matches |
| `q3-opengl2.bat` | `renderer_opengl2`, ioquake3's modern GL renderer, for comparison |

Each passes `+set cl_renderer <name>` for that launch, and any extra
arguments, so these work too (in PowerShell, from the game folder):

```powershell
.\q3-soft.bat +set r_mode -2 +set r_fullscreen 1      # desktop resolution, fullscreen
.\q3-soft.bat +devmap q3dm17                          # straight into a map
```

`cl_renderer` is saved in your `q3config.cfg` like any setting, so the last
renderer used is also what plain `ioquake3.exe` starts with next time.

You need your own Quake 3 data (`baseq3\pak0.pk3` and the point-release
paks) in `baseq3\` next to the game, or `+set fs_basepath <your Quake 3 folder>`.
