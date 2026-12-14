#!/usr/bin/env bash
# Design ablation (Figures 7, 8): sweeps MESH_MASK_CANDIDATES, the compile-time
# knob controlling how many mask candidates MESH's DA-masking samples per
# resize, and reports the resulting load-factor stability for each candidate
# count via the same -DLOAD_FACTOR instrumentation as load_factor_sweep.sh.
# MESH-only; not split by --group (RDMA baselines don't have this knob).
#
# LOAD_FACTOR mode intentionally ends in std::abort() after the last epoch
# (see benchmark.cpp) -- a non-zero exit code per build is expected, not a
# sweep failure.
#
# Follow up with scripts/analyze_load_factor.py to compute avg load factor
# per candidate count.
#
# Usage: scripts/mask_ablation_sweep.sh <workload_prefix> [outdir] [candidates...]
# Default candidates: 16 24 32 48
set -u
cd "$(dirname "$0")/.."
mkdir -p bin

WORKLOAD="${1:?Usage: $0 <workload_prefix> [outdir] [candidates...]}"
OUTDIR="${2:-mask_ablation_results}"
shift $(( $# >= 2 ? 2 : 1 ))
CANDIDATES=("$@")
[ ${#CANDIDATES[@]} -eq 0 ] && CANDIDATES=(16 24 32 48)
mkdir -p "$OUTDIR"

PCM_DIR=/home/smrc/pcm
MESH_CC="g++ -std=c++20 -O3 -march=native -L./ -I./ -I./third -g -I$PCM_DIR -L$PCM_DIR -DMESHT -DADAPTIVE_MARGIN"
MESH_LIBS="-lpthread -lpmem2 -lpcm -lnuma -mbmi2 -funroll-loops"

for cand in "${CANDIDATES[@]}"; do
    BIN="bin/MESH_MASK_${cand}"
    if ! $MESH_CC -DMESH_MASK_CANDIDATES="$cand" -o "$BIN" benchmark.cpp $MESH_LIBS \
        -DMEM -DSYNTHETIC -DCXL -DLOAD_FACTOR > "$OUTDIR/build_${cand}.log" 2>&1; then
        echo "[skip] MESH_MASK_CANDIDATES=$cand failed to build (see $OUTDIR/build_${cand}.log)" >&2
        continue
    fi
    echo "[run] MESH_MASK_CANDIDATES=$cand"
    "./$BIN" "$WORKLOAD" 1 > "$OUTDIR/MESH_MASK_${cand}.out" 2> "$OUTDIR/MESH_MASK_${cand}.err"
done

echo "Logs written to $OUTDIR/MESH_MASK_*.out -- run scripts/analyze_load_factor.py on them."
