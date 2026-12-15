#!/usr/bin/env bash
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
