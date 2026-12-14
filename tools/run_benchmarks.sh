#!/usr/bin/env bash
# HEM CounterWave full-song benchmark (spec Section 34), Linux / macOS.
# Usage: tools/run_benchmarks.sh <out-folder> [song.wav ...]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cli="${CW_CLI:-$here/../build/counterwave_cli}"
[ -x "$cli" ] || { echo "counterwave_cli not found at $cli (set CW_CLI)"; exit 1; }
out="${1:?usage: tools/run_benchmarks.sh <out-folder> [song.wav ...]}"
shift
args=()
for s in "$@"; do args+=(--song "$s"); done
"$cli" bench "$out" "${args[@]}"
echo "Report: $out/BENCHMARK_REPORT.md"
