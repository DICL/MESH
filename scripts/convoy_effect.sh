#!/usr/bin/env bash
# Convoy-effect (queueing-delay) benchmark: measures true per-request
# queueing delay (arrival-to-completion, not just service time) under
# Poisson or constant-rate arrivals -- the kind of pileup a resize stall
# causes. DRAM-only, no pre-generated workload file needed (keys are
# synthesized internally).
#
# --group cxl  (default): MESH (PERF/BAL/MEM, persist ON) vs CCEH, Dash,
#              SEPH, Pea, CLevel (section 6.3).
# --group rdma: MESHmem (persist OFF) vs RACE, SHARD (section 6.4).
#
# A binary that fails to build (e.g. CLevel's libClevel.a isn't built on
# this machine) is skipped with a warning instead of aborting.
#
# Usage: scripts/convoy_effect.sh [--group cxl|rdma] [--arrival poisson|constant] \
#            [--mean_interarrival_ns N] [--num_requests N] [--workers N] \
#            [--read_ratio R]
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p bin

GROUP=cxl
ARRIVAL=poisson
MEAN_IAT=1000
NUM_REQ=2000000
WORKERS=4
READ_RATIO=0.5

while [ $# -gt 0 ]; do
    case "$1" in
        --group)                    GROUP="$2";      shift 2 ;;
        --arrival)                  ARRIVAL="$2";    shift 2 ;;
        --mean_interarrival_ns)     MEAN_IAT="$2";   shift 2 ;;
        --num_requests)             NUM_REQ="$2";    shift 2 ;;
        --workers)                  WORKERS="$2";    shift 2 ;;
        --read_ratio)               READ_RATIO="$2"; shift 2 ;;
        *) echo "unknown arg: $1" >&2; exit 1 ;;
    esac
done

case "$GROUP" in
    cxl)  BINS=(MESH_PERF_QUEUE MESH_BAL_QUEUE MESH_MEM_QUEUE \
                CCEH_QUEUE DASH_QUEUE SEPH_QUEUE PEA_QUEUE CLEVEL_QUEUE) ;;
    rdma) BINS=(MESH_MEM_QUEUE_RDMA RACE_QUEUE SHARD_QUEUE) ;;
    *) echo "unknown --group $GROUP (expected cxl or rdma)" >&2; exit 1 ;;
esac

percentile() { # file pct -> latency_ns at that percentile (file is pre-sorted)
    local file=$1 pct=$2 n idx
    n=$(wc -l < "$file")
    idx=$(awk -v n="$n" -v p="$pct" 'BEGIN{v=int(n*p/100); if(v<1)v=1; if(v>n)v=n; print v}')
    sed -n "${idx}p" "$file"
}

for BIN in "${BINS[@]}"; do
    if ! make "bin/$BIN" >/dev/null 2>&1; then
        echo "[skip] bin/$BIN failed to build (see 'make bin/$BIN' for details)" >&2
        continue
    fi
    RAW=$(mktemp)
    TMP=$(mktemp)
    echo "=== $BIN (arrival=$ARRIVAL, mean_iat=${MEAN_IAT}ns, requests=$NUM_REQ, workers=$WORKERS) ==="
    "./bin/$BIN" --arrival "$ARRIVAL" --mean_interarrival_ns "$MEAN_IAT" \
                 --num_requests "$NUM_REQ" --workers "$WORKERS" --read_ratio "$READ_RATIO" \
                 2>&1 >"$RAW" | grep -E "worker_late_count|worker_late_max_ns|bench_ms|bench_Mops"
    # Some baselines (e.g. Pea) print stray non-numeric lines (library debug
    # output such as "Destructor.") to stdout after the latency dump -- drop
    # anything that isn't a plain integer before computing percentiles.
    grep -E '^-?[0-9]+$' "$RAW" > "$TMP"
    echo "p50=$(percentile "$TMP" 50)ns  p90=$(percentile "$TMP" 90)ns  p99=$(percentile "$TMP" 99)ns  p99.9=$(percentile "$TMP" 99.9)ns  max=$(tail -1 "$TMP")ns"
    rm -f "$RAW" "$TMP"
    echo
done
