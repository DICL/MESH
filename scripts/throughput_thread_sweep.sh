#!/usr/bin/env bash
# Throughput vs. thread-count (scalability) sweep. DRAM-only -- no CXL/PM
# hardware needed (CXL_NODES in hash_api.h just names a plain NUMA node).
#
# --group cxl  (default): MESH (PERF/BAL/MEM, persist ON) vs CCEH, Dash,
#              SEPH, Pea, CLevel -- the paper's "Evaluation on CXL Memory"
#              comparison (section 6.3).
# --group rdma: MESHmem (persist OFF) vs RACE, SHARD -- the paper's
#              "RDMA-based Hash Indexes on CXL" comparison (section 6.4).
#              Persist is off here because RACE/SHARD don't do PM
#              durability of their own; leaving MESH's on would charge it
#              for work the other side isn't doing.
#
# A binary that fails to build (e.g. CLevel's libClevel.a isn't built on
# this machine) is skipped with a warning instead of aborting the sweep.
#
# Usage: scripts/throughput_thread_sweep.sh [--group cxl|rdma] <workload_prefix> [threads...]
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p bin

GROUP=cxl
WORKLOAD=""
THREADS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --group) GROUP="$2"; shift 2 ;;
        *) if [ -z "$WORKLOAD" ]; then WORKLOAD="$1"; else THREADS+=("$1"); fi; shift ;;
    esac
done
[ -z "$WORKLOAD" ] && { echo "Usage: $0 [--group cxl|rdma] <workload_prefix> [threads...]" >&2; exit 1; }
[ ${#THREADS[@]} -eq 0 ] && THREADS=(1 2 4 8 16 32 64)

case "$GROUP" in
    cxl)  BINS=(MESH_PERF_SYNTHETIC MESH_BAL_SYNTHETIC MESH_MEM_SYNTHETIC \
                CCEH_SYNTHETIC DASH_SYNTHETIC SEPH_SYNTHETIC PEA_SYNTHETIC CLEVEL_SYNTHETIC) ;;
    rdma) BINS=(MESH_MEM_SYNTHETIC_RDMA RACE_SYNTHETIC_nolat SHARD_SYNTHETIC_nolat) ;;
    *) echo "unknown --group $GROUP (expected cxl or rdma)" >&2; exit 1 ;;
esac

AVAILABLE=()
for BIN in "${BINS[@]}"; do
    if make "bin/$BIN" >/dev/null 2>&1; then
        AVAILABLE+=("$BIN")
    else
        echo "[skip] bin/$BIN failed to build (see 'make bin/$BIN' for details)" >&2
    fi
done

printf "%-24s %-8s %-14s %-14s\n" "binary" "threads" "load_Mops/s" "run_Mops/s"
for BIN in "${AVAILABLE[@]}"; do
    for T in "${THREADS[@]}"; do
        OUT=$("./bin/$BIN" "$WORKLOAD" "$T" 2>&1)
        LOAD=$(echo "$OUT" | grep -oP 'Throughput: load, \K[0-9.]+' || echo "NA")
        RUN=$(echo "$OUT"  | grep -oP 'Throughput: run, \K[0-9.]+'  || echo "NA")
        printf "%-24s %-8s %-14s %-14s\n" "$BIN" "$T" "$LOAD" "$RUN"
    done
done
