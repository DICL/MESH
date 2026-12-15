#!/usr/bin/env bash
# Runs the -DLOAD_FACTOR build (1 thread, as benchmark.cpp's LOAD_FACTOR epoch
# loop ignores the thread-count argument) of only the indexes with a real
# memory_usage() implementation, against a workload, and saves each raw
# "EPOCH[i]\n<load_factor> <memory_usage_mb>" log to outdir/<BIN>.out.
# DRAM-only.
#
# This is the same -DLOAD_FACTOR build and log format as load_factor_sweep.sh
# (Figure 9) -- it just restricts BINS to the indexes whose memory_usage()
# isn't a stubbed-out 0.0, so a Figure 13 run doesn't waste time building and
# running indexes whose numbers would be meaningless (CCEH, Dash, SEPH, Pea,
# CLevel all always report 0.000000 for memory usage; see README).
#
# LOAD_FACTOR mode intentionally ends in std::abort() after the last epoch
# (see benchmark.cpp) -- a non-zero exit code per binary is expected, not a
# sweep failure.
#
# Follow up with scripts/analyze_load_factor.py to compute avg memory usage
# (ignore its avg_load_factor field here -- that's Figure 9's number, from
# load_factor_sweep.sh).
#
# Usage: scripts/memory_usage_sweep.sh <workload_prefix> [outdir]
set -u
cd "$(dirname "$0")/.."
mkdir -p bin

WORKLOAD="${1:?Usage: $0 <workload_prefix> [outdir]}"
OUTDIR="${2:-memory_usage_results}"
mkdir -p "$OUTDIR"

BINS=(MESH_PERF_LF_SYNTHETIC MESH_BAL_LF_SYNTHETIC MESH_MEM_LF_SYNTHETIC \
      RACE_LF_SYNTHETIC SHARD_LF_SYNTHETIC)

for BIN in "${BINS[@]}"; do
    if ! make "bin/$BIN" >/dev/null 2>&1; then
        echo "[skip] bin/$BIN failed to build (see 'make bin/$BIN' for details)" >&2
        continue
    fi
    echo "[run] $BIN"
    "./bin/$BIN" "$WORKLOAD" 1 > "$OUTDIR/$BIN.out" 2> "$OUTDIR/$BIN.err"
done

echo "Logs written to $OUTDIR/*.out -- run scripts/analyze_load_factor.py on them."
