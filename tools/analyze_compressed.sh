#!/usr/bin/env bash
# Analyze an MP3/M4A/OGG/FLAC song with CounterWave.
# CounterWave reads WAV only, so this decodes the file to 32-bit float WAV first
# (float keeps any decoder overshoot above 0 dBFS instead of clipping it), then runs
# `counterwave_cli analyze`. The original file is never touched.
#
# Usage: tools/analyze_compressed.sh <song.mp3> [output_folder] [path/to/counterwave_cli]
# Needs ffmpeg on PATH.
#
# Note: lossy formats (MP3, AAC, OGG) add their own artifacts, most visibly a
# brick-wall lowpass and pre-echo smearing on sharp hits. Results on a lossy file
# describe the decoded file, not necessarily what Suno originally rendered.
set -euo pipefail
in="${1:?usage: analyze_compressed.sh <song> [out_dir] [cli]}"
out="${2:-$(dirname "$in")/counterwave_$(basename "${in%.*}")}"
cli="${3:-$(dirname "$0")/../build/counterwave_cli}"
command -v ffmpeg >/dev/null || { echo "ffmpeg not found on PATH" >&2; exit 1; }
[ -x "$cli" ] || { echo "counterwave_cli not found at $cli (build first)" >&2; exit 1; }
mkdir -p "$out"
wav="$out/decoded_f32.wav"
ffmpeg -hide_banner -loglevel error -y -i "$in" -map 0:a:0 -c:a pcm_f32le "$wav"
ffprobe -hide_banner "$in" 2>&1 | grep -E "Duration|Audio:" > "$out/source_info.txt" || true
"$cli" analyze "$wav" --json "$out/report.json" | tee "$out/report.txt"
echo "Results in: $out"
