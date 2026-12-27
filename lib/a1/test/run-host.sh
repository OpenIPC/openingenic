#!/bin/sh
# SPDX-License-Identifier: MIT
# Makes small streams with ffmpeg and synth.py, compares what the decoder
# library programs for them with regs.py and fuzzes the library with them
set -e
cd "$(dirname "$0")"
export PYTHONDONTWRITEBYTECODE=1
dir=$(mktemp -d)
trap 'rm -r "$dir"' EXIT
src="testsrc2=s=360x202:r=25,noise=alls=9:allf=t,format=yuv420p"
ff() { ffmpeg -loglevel error -y -f lavfi -i "$src" -frames:v 24 "$@"; }
ff -c:v libx264 -x264-params bframes=3:keyint=12:cqm=jvt "$dir/b.264"
ff -c:v libx264 -x264-params ref=6:bframes=7:b-adapt=0:open-gop=1:weightp=2 \
	"$dir/pyramid.264"
ff -c:v libx264 -profile:v baseline -g 12 -x264-params slices=3 "$dir/p.264"
ff -c:v libx265 -x265-params "log-level=none:bframes=3:keyint=12" "$dir/b.265"
ff -c:v libx265 -x265-params \
	"log-level=none:ctu=32:bframes=7:b-adapt=0:b-pyramid=1:weightb=1" \
	"$dir/pyramid.265"
ff -c:v libx265 -x265-params \
	"log-level=none:bframes=0:keyint=12:ctu=16:scaling-list=default" \
	"$dir/p.265"
for seed in 1 2 3 4 5 6 7 8; do
	python3 synth.py $seed "$dir/synth$seed.264"
	python3 synth.py $seed "$dir/synth$seed.265"
done
python3 regs.py ./fuzz-host "$dir"/*
for seed in 1 2; do
	./fuzz-host -n "${ROUNDS:-2000}" -s $seed "$dir"/*
	./fuzz-host -n "${ROUNDS:-2000}" -s $seed -f 20 "$dir"/*
done
