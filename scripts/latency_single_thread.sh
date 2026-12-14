#!/usr/bin/env bash
# Single-thread per-operation latency (CDF + percentiles). DRAM-only.
#
# --group cxl  (default): MESH (PERF/BAL/MEM, persist ON) vs CCEH, Dash,
#              SEPH, Pea, CLevel (section 6.3).
# --group rdma: MESHmem (persist OFF) vs RACE, SHARD (section 6.4).
#              RACE_SYNTHETIC/SHARD_SYNTHETIC already build with -DLATENCY
#              baked in (no separate _LATENCY-suffixed target for them).
#
# A binary that fails to build (e.g. CLevel's libClevel.a isn't built on
# this machine) is skipped with a warning instead of aborting.
#
# Usage: scripts/latency_single_thread.sh [--group cxl|rdma] <workload_prefix>
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p bin

GROUP=cxl
WORKLOAD=""
while [ $# -gt 0 ]; do
    case "$1" in
        --group) GROUP="$2"; shift 2 ;;
        *) WORKLOAD="$1"; shift ;;
    esac
done
[ -z "$WORKLOAD" ] && { echo "Usage: $0 [--group cxl|rdma] <workload_prefix>" >&2; exit 1; }

case "$GROUP" in
    cxl)  BINS=(MESH_PERF_SYNTHETIC_LATENCY MESH_BAL_SYNTHETIC_LATENCY MESH_MEM_SYNTHETIC_LATENCY \
                CCEH_SYNTHETIC_LATENCY DASH_SYNTHETIC_LATENCY SEPH_SYNTHETIC_LATENCY \
                PEA_SYNTHETIC_LATENCY CLEVEL_SYNTHETIC_LATENCY) ;;
    rdma) BINS=(MESH_MEM_SYNTHETIC_RDMA_LATENCY RACE_SYNTHETIC SHARD_SYNTHETIC) ;;
    *) echo "unknown --group $GROUP (expected cxl or rdma)" >&2; exit 1 ;;
esac

for BIN in "${BINS[@]}"; do
    if ! make "bin/$BIN" >/dev/null 2>&1; then
        echo "[skip] bin/$BIN failed to build (see 'make bin/$BIN' for details)" >&2
        continue
    fi
    echo "=== $BIN (single thread) ==="
    # stdout carries the (large) raw CDF dump -- discard it here; stderr
    # carries the workload/progress lines plus the percentile summary.
    "./bin/$BIN" "$WORKLOAD" 1 2>&1 >/dev/null | sed -n '/Latency (per-op avg)/,/100%/p'
    echo
done
