# MESH: A Spectrum of Performance and Memory Usage Predictability in Extendible Segmented Hashing

This repository contains the artifact for our FAST '27 paper: the MESH hash index, all baselines used in the paper, a synthetic workload generator, and scripts to run the experiments.

## Note on Hardware

Note on Hardware. The experiments in the paper were run on Samsung CXL memory devices (CMM-D and the CMM-H prototype) installed in Samsung's internal servers. Since we cannot provide access to these servers, all scripts are configured to run on ordinary DRAM by default. Absolute performance numbers may therefore differ from those in the paper. To run the experiments on CXL memory, see Configuration.

## Repository Layout

| Path | Contents |
|---|---|
| `src/` | MESH implementation |
| `third/` | Baselines: CCEH, Dash, SEPH, Pea, CLevel, RSOH, RACE, SHARD |
| `Synthetic/` | Workload generator |
| `scripts/` | Experiment scripts (Detailed Instructions) |
| `bin/` | Built binaries (created by `make`) |

## Requirements

- **Hardware:** x86-64 CPU with BMI2. At least `pool_size` of free memory (48 GB by default; see Configuration).
- **OS:** Linux. Tested on Ubuntu 24.04 (kernel 6.8).
- **Software:** GCC with C++20 support (tested with 11.4), libnuma, libfmt, and Python 3.10+.
  PMDK is built automatically from `third/pmdk`.

```
  sudo apt install libnuma-dev libfmt-dev
```

- **Intel PCM:** Required by all binaries. Build it once and pass its path to `make`.

```
  git clone --recursive https://github.com/intel/pcm.git /path/to/pcm
  make -C /path/to/pcm
```
---

## Getting Started Instructions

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

- `-s`: skew of the key bits. `0.1` (used in the paper) produces nearly uniform keys; values of `0.4` and above produce skewed keys.
- `--mix`: operation mix; must sum to 100.
- `--negative`: makes reads target keys that are not in the loaded set.
- `--seed`: makes generation reproducible.

To generate all workloads used by the scripts at once, run `cd Synthetic && ./auto_gen.sh`.

### Mapping from Figures to Scripts

| Figure | Experiment | Script | Paper setting |
|---|---|---|---|
| 7, 8 | Quantifying effect of each designs | `mask_ablation_sweep.sh` | DRAM |
| 9 | Load factor | `load_factor_sweep.sh` | 300M inserts |
| 10a | Single-thread insert latency | `latency_single_thread.sh` | CMM-D |
| 11 | Throughput scalability | `throughput_thread_sweep.sh` | CMM-D, 1–96 threads |
| 12 | Convoy effect | `convoy_effect.sh` | CMM-D, 96 threads, mean inter-arrival 15 ns |
| 13 | Memory usage | `memory_usage_sweep.sh` | 100M inserts |
| 14 | Latency vs. RDMA-based indexes | `latency_single_thread.sh --group rdma` | CMM-H |
| 15 | Scalability vs. RDMA-based indexes | `throughput_thread_sweep.sh --group rdma` | CMM-H, 1-96 threads |

### Common Script Options

All scripts are under `scripts/` and print results to stdout/stderr (no plotting). Each script builds the binaries it needs and skips, with a warning, any that fail to build in the current environment (e.g., CLevel if `lib/libClevel.a` is not present).

The performance scripts take an optional `--group cxl|rdma` flag (default `cxl`):

- `cxl`: binaries for evaluating MESH against PM-based hash indexes (CCEH, Dash, SEPH, Pea, and CLevel) on CMM-D (Section 6.3). Since the PM-based indexes issue cache-line flushes, we keep these flushes enabled for a fair comparison and enable them in MESH as well.
- `rdma`: binaries for evaluating MESH against RDMA-based hash indexes (RACE and SHARD) on CMM-H (Section 6.4). No index issues cache-line flushes in this group.

### Quantifying MESH Designs (Figures 7 and 8)

```
scripts/mask_ablation_sweep.sh Synthetic_Skew_0_1_W0_R100_D0_300M_300M results/ 1 4 8 12
python3 scripts/analyze_load_factor.py results/MESH_MASK_*.out
```

Rebuilds MESH MEM with 1, 4, 8, and 12 candidate masks and reports the average load factor of each.
This script covers the load-factor results of LRM(k) in Figure 7.

### Load Factor (Figure 9)

```
scripts/load_factor_sweep.sh Synthetic_Skew_0_1_W0_R100_D0_300M_300M results/
python3 scripts/analyze_load_factor.py results/*.out --skip 50
```

Runs the `-DLOAD_FACTOR` build of each index and saves its per-epoch log to `results/<BIN>.out`.
CLevel is excluded because it does not report its load factor.
Each run ends with `abort()` after the last epoch; this is expected.
`--skip 50` excludes the first 50 epochs (50M keys) as warm-up.

This mode inserts the keys in the workload's `.load` file, so use a workload whose `.load` file is not empty.

### Throughput (Figure 11 and 15)

```
scripts/throughput_thread_sweep.sh Synthetic_Skew_0_1_W100_R0_D0_0_300M 1 4 16 96
```

Runs each baseline at each given thread count (here 1, 4, 16, and 96) and prints a load/run throughput table. Add `--group rdma` for Figure 15.

### Latency (Figures 10a and 14)

```
scripts/latency_single_thread.sh Synthetic_Skew_0_1_W100_R0_D0_0_300M
```

Runs each baseline single-threaded and prints its per-operation latency percentiles (0/25/50/75/90/99/99.9/99.99/99.999/100%). Add `--group rdma` for Figure 14.

### Convoy Effect (Figure 12)

```
scripts/convoy_effect.sh --arrival poisson --mean_interarrival_ns 1000 --num_requests 2000000 --workers 4 --read_ratio 0.5
```

Runs each baseline's `QUEUE_LATENCY` build, which measures latency from arrival to completion and thus captures queries stalled behind SMOs, and prints the percentile and maximum queueing delay. All flags are optional and default to the values shown. The paper uses 96 workers and a mean inter-arrival time of 15 ns (`--workers 96 --mean_interarrival_ns 15`), with read ratios of 0.5 and 0.7.

### Memory Usage (Figure 13)

```
scripts/memory_usage_sweep.sh Synthetic_Skew_0_1_W0_R100_D0_100M_100M results/
python3 scripts/analyze_load_factor.py results/*.out --skip 50
```

Same as Figure 9, but runs only MESH, RACE, and SHARD. Use `avg_memory_usage_mb` in the output.
