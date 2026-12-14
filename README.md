# MESH: A Spectrum of Performance and Memory Usage Predictability in Extendible Segmented Hashing

This repository contains the artifact for our FAST '27 paper: the MESH hash index, all baselines used in the paper, a synthetic workload generator, and scripts to run the experiments.

## Artifact Claims

- **C1. Stable and predictable memory usage (Figures 9 and 13).** MESH keeps its load factor close to the target load factor, so its memory usage grows nearly linearly with the number of keys, whereas the baselines show large load-factor fluctuations. These results do not depend on the memory hardware and can be reproduced on ordinary DRAM.
- **C2. Performance (Figures 10, 11, 12, 14, and 15).** These experiments were run on CXL memory (Samsung CMM-D and CMM-H). The scripts run on DRAM by default; absolute numbers depend on the memory latency and the number of cores, so they will differ from the paper without CXL memory.

## Repository Layout

| Path | Contents |
|---|---|
| `src/` | MESH implementation |
| `third/` | Baselines: CCEH, Dash, SEPH, Pea, CLevel, RSOH, RACE, SHARD |
| `Synthetic/` | Workload generator |
| `scripts/` | Experiment scripts (Detailed Instructions) |
| `bin/` | Built binaries (created by `make`) |

## Requirements

- **Hardware:** x86-64 CPU with BMI2 (`PEXT`) support — MESH's DA-masking (`src/MESH.hpp`) requires it, and the Makefile builds MESH with `-mbmi2`. Free memory should be at least `pool_size` (default 48 GB, see Configuration); reduce `pool_size` if your machine has less.
- **OS:** Linux (tested on Ubuntu 24.04, kernel 6.8).
- **Software:** GCC supporting C++20 (this environment: GCC 11.4), libnuma, libfmt (for SEPH), PMDK (built automatically from `third/pmdk` by `make`), Python 3.8+ (this environment: 3.10).
- **Intel PCM:** every binary links against it, but it isn't vendored in this repo. Build it once and point the Makefile at it:
  ```
  git clone --recursive https://github.com/intel/pcm.git /path/to/pcm
  make -C /path/to/pcm
  ```
  Then either `export PCM_DIR=/path/to/pcm` or pass it per-build, e.g. `make all PCM_DIR=/path/to/pcm`. Defaults to `/home/smrc/pcm` if unset.

---

## Getting Started Instructions (about 30 minutes)

This section checks that everything builds and runs on a small workload.

**1. Build all binaries.**

```
make all
```

Binaries are placed under `bin/`. Synthetic-workload binaries end in `_SYNTHETIC` (e.g., `MESH_PERF_SYNTHETIC`, `CCEH_SYNTHETIC`).

**2. Generate a small insert-only workload.**

```
cd Synthetic
python3 workload_generator.py -p 8 -s 0.1 --load-ops 1000000 --run-ops 1000000 \
  --mix "insert=100" --seed 42
cd ..
```

This creates `Synthetic/Synthetic_Skew_0_1_W100_R0_D0_1M_1M.load` and `.run`.

**3. Run MESH.**

```
./bin/MESH_MEM_SYNTHETIC Synthetic_Skew_0_1_W100_R0_D0_1M_1M 4
```

The binary loads `<prefix>.load` and then runs `<prefix>.run`. A successful run prints:

```
workload: Synthetic_Skew_0_1_W100_R0_D0_1M_1M, threads: 4
Loaded 1000001 keys for initialing.
Run Size: 1000001
Loaded 1000001 keys for running.
...
HashTable Initialized
hash: MESH 11.0 ms.
Throughput: load, 9.345804 Mops/s
Throughput: run, 3.875973 Mops/s
Average Latency (throughput-derived, single-thread only): 257.999742 nsec
Total elapsed (run phase, ms): 258.000000
```

(Exact timings will differ by machine.)

---

## Detailed Instructions

### Configuration

Everything runs on plain DRAM by default; no PM or CXL hardware is required. The only hardware-specific settings are in `hash_api.h`:

- `CXL_NODES`: NUMA node(s) to allocate the index from (default `{0}`). To place the index in CXL memory as in the paper, set this to the NUMA node(s) of your CXL devices.
- `pool_size`: size of the memory pool (default 48 GB). Reduce it if your machine has less memory.

Rebuild with `make all` after changing these settings.

### Workloads

Workloads are generated under `Synthetic/`:

```
cd Synthetic
python3 workload_generator.py -p 8 -s 0.1 --load-ops 10000000 --run-ops 20000000 \
  --mix "insert=50,read=40,delete=10" --seed 42
```

- `-s`: key skew, not a Zipfian θ. Keys are 64-bit; `-p` splits the 64 bits into that many contiguous regions, each assigned a random "dominant" bit value. Within a region, each bit's probability of matching the dominant value follows a Gaussian centered on the region's middle bit, with `-s` as its width (stddev). A small `-s` keeps that probability near 0.5 (coin flip) for almost every bit, so keys come out close to uniformly distributed; a larger `-s` keeps more bits strongly biased toward their region's dominant value, so keys cluster onto a few bit patterns, i.e. a small set of hot keys repeated often. `-s 0.1` ≈ uniform, `-s 0.4` and up is skewed, increasing further toward `0.9`.
- `--mix`: operation mix; must sum to 100.
- `--negative`: makes reads target keys that are not in the loaded set.
- `--seed`: makes generation reproducible.

To generate all workloads used by the scripts at once, run `cd Synthetic && ./auto_gen.sh`.

### Mapping from Figures to Scripts

| Figure | Experiment | Script | Paper setting |
|---|---|---|---|
| 7, 8 | Mask-candidate-count ablation | `mask_ablation_sweep.sh` | DRAM |
| 9, 13 | Load factor and memory usage | `load_factor_sweep.sh` + `analyze_load_factor.py` | 300M (Fig. 9), 100M (Fig. 13) inserts |
| 10a | Single-thread insert latency | `latency_single_thread.sh` | CMM-D |
| 11 | Throughput scalability | `throughput_thread_sweep.sh` | CMM-D, 1–96 threads |
| 12 | Convoy effect | `convoy_effect.sh` | CMM-D, 96 threads, mean inter-arrival 15 ns |
| 14 | Latency vs. RDMA-based indexes | `latency_single_thread.sh --group rdma` | CMM-H |
| 15 | Scalability vs. RDMA-based indexes | `throughput_thread_sweep.sh --group rdma` | CMM-H |

Figures 2 and 3 (motivation) are not included.

### Common Script Options

All scripts are under `scripts/` and print results to stdout/stderr (no plotting). Each script builds the binaries it needs and skips, with a warning, any that fail to build in the current environment (e.g., CLevel if `lib/libClevel.a` is not present).

The performance scripts take an optional `--group cxl|rdma` flag (default `cxl`):

- `cxl`: the Section 6.3 comparison (MESH PERF/BAL/MEM vs. CCEH, Dash, SEPH, Pea, CLevel). Cache-line flushes are enabled in all indexes, including MESH, as in the paper. MESH itself does not provide crash consistency; the flushes are kept for a fair comparison with the PM-based baselines.
- `rdma`: the Section 6.4 comparison (MESH MEM vs. RACE and SHARD). Cache-line flushes are disabled in all indexes, since RACE and SHARD do not use them.

### Mask-Candidate Ablation (Figures 7 and 8)

```
scripts/mask_ablation_sweep.sh Synthetic_Skew_0_1_W100_R0_0_300M results/ 16 24 32 48
```

Sweeps `MESH_MASK_CANDIDATES` — the compile-time knob controlling how many mask candidates MESH's DA-masking samples per resize — rebuilding MESH MEM with each value and saving its `-DLOAD_FACTOR` log to `results/MESH_MASK_<N>.out`. MESH-only (the candidate counts given, `16 24 32 48`, are optional and default to those values). Follow up with `scripts/analyze_load_factor.py results/MESH_MASK_*.out` to see how load-factor stability changes with candidate count.

### Throughput (Figure 11 and 15)

```
scripts/throughput_thread_sweep.sh Synthetic_Skew_0_1_W100_R0_0_20M 1 4 16 96
```

Runs each baseline at each given thread count (here 1, 4, 16, and 96) and prints a load/run throughput table. Add `--group rdma` for Figure 15.

### Latency (Figures 10a and 14)

```
scripts/latency_single_thread.sh Synthetic_Skew_0_1_W100_R0_0_20M
```

Runs each baseline single-threaded and prints its per-operation latency percentiles (0/25/50/75/90/99/99.9/99.99/99.999/100%). Add `--group rdma` for Figure 14.

### Convoy Effect (Figure 12)

```
scripts/convoy_effect.sh --arrival poisson --mean_interarrival_ns 1000 --num_requests 2000000 --workers 4 --read_ratio 0.5
```

Runs each baseline's `QUEUE_LATENCY` build, which measures latency from arrival to completion and thus captures queries stalled behind SMOs, and prints the percentile and maximum queueing delay. All flags are optional and default to the values shown. The paper uses 96 workers and a mean inter-arrival time of 15 ns (`--workers 96 --mean_interarrival_ns 15`), with read ratios of 0.5 and 0.7.

### Load Factor and Memory Usage (Figures 9 and 13)

These results do not depend on cache-line flushes, so this script has no `--group` option.

```
scripts/load_factor_sweep.sh Synthetic_Skew_0_1_W100_R0_0_300M results/
python3 scripts/analyze_load_factor.py results/*.out --skip 50
```

`load_factor_sweep.sh` runs the `-DLOAD_FACTOR` build of every index (MESH PERF/BAL/MEM, CCEH, Dash, SEPH, Pea, RACE, and SHARD; CLevel is excluded because its `load_factor()` is an unimplemented stub that always returns 0.0) and saves each per-epoch log to `results/<BIN>.out`. **Each run intentionally ends with `abort()` after the last epoch; this is expected.**

`analyze_load_factor.py` parses the logs and prints each index's average load factor and average memory usage. `--skip 50` discards the first 50 epochs (50M keys, 1M keys per epoch) as warmup; omit it to average over all epochs.

Per-epoch memory usage (the second number on each `EPOCH[i]` line, in MB) is only implemented for MESH, SHARD, and RACE — CCEH, Dash, SEPH, Pea, CLevel, and RSOH always report `0.000000` for it, so `analyze_load_factor.py`'s `avg_memory_usage_mb` is meaningless for those.
