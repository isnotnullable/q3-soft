#!/bin/sh
# Golden-image pictures: frames of a demo, and the scripted scenes, in each
# renderer. Ported from quake2-modern's tools/scenes/run-scenes.sh (GPL v2).
#
#   tools/scenes/run-golden.sh <game dir> <out dir> [renderers...]
#
# <game dir> holds the built ioquake3, renderer_*.so and baseq3/ with your
# own pak files (nothing here ships game data). Renderers default to
# "opengl1 soft". Runs headless under Xvfb at $WIDTH x $HEIGHT (default
# 1920x1080); OpenGL runs on Mesa's llvmpipe, which is fine for reference
# pictures. Writes <out dir>/<renderer>/*.tga, then compare with:
#   python3 tools/scenes/compare.py <out>/opengl1 <out>/soft
#
# Demo frames: $DEMO (default four) is played as a timedemo advancing 10 ms
# a frame, and the frames in $SHOTS are saved: the same game moment in
# every renderer. Scenes: every *.cfg here not starting with _ (copied to
# baseq3/scenes/), each ending with a screenshot and quit.
set -e
game=$(cd "$1" && pwd); out=$2; shift 2
refs=${*:-opengl1 soft}
here=$(cd "$(dirname "$0")" && pwd)
W=${WIDTH:-1920}; H=${HEIGHT:-1080}
DEMO=${DEMO:-four}
SHOTS=${SHOTS:-"100 300 500 800 1200 1600 2000"}
home=$(mktemp -d)
mkdir -p "$out" "$home/baseq3/scenes"
cp "$here"/*.cfg "$home/baseq3/scenes/"
export LIBGL_ALWAYS_SOFTWARE=1
run() {	# renderer, log name, extra args (paths may contain spaces)
	ref=$1; log=$2; shift 2
	timeout 600 xvfb-run -a -s "-screen 0 ${W}x${H}x24" "$game/ioquake3" \
		+set fs_basepath "$game" +set fs_homepath "$home" +set r_mode -1 \
		+set r_customwidth "$W" +set r_customheight "$H" +set r_fullscreen 0 \
		+set s_initsound 0 +set com_introplayed 1 +set in_nograb 1 +set com_seed 1 \
		+set r_dynamiclight 1 +set r_flares 0 +set r_swapInterval 0 +set com_maxfps 0 \
		+set cl_renderer "$ref" "$@" > "$out/$log-$ref.log" 2>&1 || true
}
for ref in $refs; do
	mkdir -p "$out/$ref"
	rm -rf "$home/baseq3/screenshots"
	run "$ref" "$DEMO" +set cl_timedemoMsec 10 +set bench_demo "$DEMO" \
		+set bench_shots "$SHOTS" +set bench_out "$home/bench.json" +set bench_quit 1 \
		+set timedemo 1 +demo "$DEMO"
	for cfg in "$here"/*.cfg; do
		scene=$(basename "$cfg" .cfg)
		case $scene in _*) continue;; esac
		before=$(ls "$home/baseq3/screenshots" 2>/dev/null | wc -l)
		run "$ref" "$scene" +exec "scenes/$scene.cfg"
		shot=$(ls -t "$home"/baseq3/screenshots/shot*.tga 2>/dev/null | head -1)
		if [ -n "$shot" ]; then mv "$shot" "$home/baseq3/screenshots/$scene-$ref.tga"; fi
	done
	n=0
	for f in "$home"/baseq3/screenshots/*.tga; do
		[ -e "$f" ] || continue
		mv "$f" "$out/$ref/"; n=$((n+1))
	done
	echo "$ref: $n pictures in $out/$ref"
done
rm -rf "$home"
