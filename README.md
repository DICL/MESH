# MESH: A Spectrum of Performance and Memory Usage Predictability in Extendible Segmented Hashing

This repository contains the artifact for our FAST '27 paper: the MESH hash index, all baselines used in the paper, a synthetic workload generator, and scripts to run the experiments.

## Note on Hardware

The experiments in the paper were run on CXL memory (Samsung CMM-D and CMM-H). Since CXL memory devices are not yet widely available, we configured all scripts to run on ordinary DRAM by default. Absolute performance numbers may therefore differ from the paper unless CXL memory is configured (see Configuration).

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
- **Software:** GCC supporting C++20 (this environment: GCC 11.4), libnuma, libfmt (for SEPH), PMDK (built automatically from `third/pmdk` by `make`; SEPH also links against it, no separate libpmem/libpmemobj system packages needed), Python 3.8+ (this environment: 3.10). On Ubuntu/Debian:
  ```
  sudo apt install libnuma-dev libfmt-dev
  ```
  (RHEL/CentOS/Fedora: `numactl-devel` and `fmt-devel`.)
- **Intel PCM:** every binary links against it, but it isn't vendored in this repo. Build it once and point the Makefile at it:
  ```
  git clone --recursive https://github.com/intel/pcm.git /path/to/pcm
  make -C /path/to/pcm
  ```
  Then either `export PCM_DIR=/path/to/pcm` or pass it per-build, e.g. `make all PCM_DIR=/path/to/pcm`. Defaults to `./pcm` if unset.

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
| 7, 8 | Quantifying effect of each designs | `mask_ablation_sweep.sh` | DRAM |
| 9 | Load factor | `load_factor_sweep.sh` + `analyze_load_factor.py` | 300M inserts |
| 13 | Memory usage | `memory_usage_sweep.sh` + `analyze_load_factor.py` | 100M inserts |
| 10a | Single-thread insert latency | `latency_single_thread.sh` | CMM-D |
| 11 | Throughput scalability | `throughput_thread_sweep.sh` | CMM-D, 1–96 threads |
| 12 | Convoy effect | `convoy_effect.sh` | CMM-D, 96 threads, mean inter-arrival 15 ns |
| 14 | Latency vs. RDMA-based indexes | `latency_single_thread.sh --group rdma` | CMM-H |
| 15 | Scalability vs. RDMA-based indexes | `throughput_thread_sweep.sh --group rdma` | CMM-H, 1-96 threads |

### Common Script Options

All scripts are under `scripts/` and print results to stdout/stderr (no plotting). Each script builds the binaries it needs and skips, with a warning, any that fail to build in the current environment (e.g., CLevel if `lib/libClevel.a` is not present).

The performance scripts take an optional `--group cxl|rdma` flag (default `cxl`):

- `cxl`: binaries for evaluating MESH against PM-based hash indexes (CCEH, Dash, SEPH, Pea, and CLevel) on CMM-D (Section 6.3). Since the PM-based indexes issue cache-line flushes, we keep these flushes enabled for a fair comparison and enable them in MESH as well.
- `rdma`: binaries for evaluating MESH against RDMA-based hash indexes (RACE and SHARD) on CMM-H (Section 6.4). No index issues cache-line flushes in this group.

### Quantifying (Figures 7 and 8)

```
scripts/mask_ablation_sweep.sh Synthetic_Skew_0_1_W0_R100_D0_300M_300M results/ 1 4 8 12
```

Sweeps `MESH_MASK_CANDIDATES` — the compile-time knob controlling how many mask candidates MESH's DA-masking samples per resize — rebuilding MESH MEM with each value and saving its `-DLOAD_FACTOR` log to `results/MESH_MASK_<N>.out`. MESH-only (the candidate counts given, `1 4 8 12`, are optional and default to those values). Follow up with `scripts/analyze_load_factor.py results/MESH_MASK_*.out` to see how load-factor stability changes with candidate count.

Needs a workload with a populated `.load` file (see the note under [Load Factor](#load-factor-figure-9)) — an insert-only workload like `Synthetic_Skew_0_1_W100_R0_D0_0_300M` has an empty `.load` and yields zero epochs here.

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

### Load Factor (Figure 9)

These results do not depend on cache-line flushes, so this script has no `--group` option.

```
scripts/load_factor_sweep.sh Synthetic_Skew_0_1_W0_R100_D0_300M_300M results/
python3 scripts/analyze_load_factor.py results/*.out --skip 50
```

`load_factor_sweep.sh` runs the `-DLOAD_FACTOR` build of every index (MESH PERF/BAL/MEM, CCEH, Dash, SEPH, Pea, RACE, and SHARD; CLevel is excluded because its `load_factor()` is an unimplemented stub that always returns 0.0) and saves each per-epoch log to `results/<BIN>.out`. **Each run intentionally ends with `abort()` after the last epoch; this is expected.**

`analyze_load_factor.py` parses the logs and prints each index's average load factor (and average memory usage, where implemented). `--skip 50` discards the first 50 epochs (50M keys, 1M keys per epoch) as warmup; omit it to average over all epochs. For this figure, use the printed `avg_load_factor`.

**This mode reads from the workload's `.load` file, not `.run`**: `benchmark.cpp`'s `-DLOAD_FACTOR` path derives `LOAD_FACTOR_ITERATION` from the number of keys loaded from `<prefix>.load`, and inserts those (not the `.run` keys) one epoch at a time. An insert-only workload like `Synthetic_Skew_0_1_W100_R0_D0_0_300M` puts all 300M inserts in `.run` and leaves `.load` empty, so it silently produces zero epochs here — use a workload whose `.load` file is actually populated, like `Synthetic_Skew_0_1_W0_R100_D0_300M_300M` above (its `.run` happens to be a 300M-read workload, which this mode ignores; only its 300M-key `.load` matters).

### Memory Usage (Figure 13)

Same `-DLOAD_FACTOR` build and log format as Figure 9, but restricted to the indexes with a real `memory_usage()` (MESH PERF/BAL/MEM, SHARD, and RACE) — CCEH, Dash, SEPH, Pea, CLevel, and RSOH always report `0.000000` for it, so there's no point building or running them for this figure.

```
scripts/memory_usage_sweep.sh Synthetic_Skew_0_1_W0_R100_D0_300M_300M results/
python3 scripts/analyze_load_factor.py results/*.out --skip 50
```

The paper's Figure 13 uses 100M inserts; any insert-only `_SYNTHETIC` workload works here (adjust `--skip` to taste for the warmup window). Use the printed `avg_memory_usage_mb` for this figure, and ignore `avg_load_factor` (that's Figure 9's number).
