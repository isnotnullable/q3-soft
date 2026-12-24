# Third-party code

Every external piece in this repository and its licence. q3-soft as a whole is
GPL v2 (see [LICENSE](LICENSE), the same text as ioquake3's
[COPYING.txt](COPYING.txt)). Add a row whenever code from
somewhere else comes in, in the same change.

| Piece | Where | Licence | Notes |
|---|---|---|---|
| ioquake3 | whole tree | GPL v2 | This repository is a fork of [ioquake/ioq3](https://github.com/ioquake/ioq3), itself id Software's Quake III Arena 1.32 GPL release |
| quake2-modern | `code/client/cl_bench.c`, `tools/benchmark/`, `tools/scenes/` | GPL v2 | Ported from [isnotnullable/quake2-modern](https://github.com/isnotnullable/quake2-modern) (benchmark results format, PowerShell runner, charts, scene scripts) |
| SDL2 headers | `code/thirdparty/SDL2-2.32.8` | zlib | From ioquake3 |
| libcurl headers | `code/thirdparty/curl-8.15.0` | curl (MIT-style) | From ioquake3 |
| libjpeg | `code/thirdparty/jpeg-9f` | IJG | From ioquake3 |
| libogg | `code/thirdparty/libogg-1.3.6` | BSD 3-clause | From ioquake3 |
| libvorbis | `code/thirdparty/libvorbis-1.3.7` | BSD 3-clause | From ioquake3 |
| Opus, opusfile | `code/thirdparty/opus-1.5.2`, `opusfile-0.12` | BSD 3-clause | From ioquake3 |
| OpenAL Soft headers | `code/thirdparty/openal-soft-1.24.3` | LGPL v2 (headers) | From ioquake3; loaded at run time |
| zlib | `code/thirdparty/zlib-1.3.1` | zlib | From ioquake3 |
| stb_image and friends | where ioquake3 uses them | public domain / MIT | From ioquake3 |
| Prebuilt libraries | `code/thirdparty/libs` | as above | ioquake3's own prebuilt SDL/OpenAL/curl for Windows and macOS builds; kept as upstream ships them |

Studied, not copied (would need a row here if any code is taken): Mesa
softpipe and llvmpipe (MIT), Quake3e (GPL v2), ioq3-renderer-bgfx.

No game data is stored here: no `pak*.pk3`, maps, models, textures or
reference screenshots. Tests and benchmarks read the player's own `baseq3`
from a path on their machine; golden images live outside the repository.
