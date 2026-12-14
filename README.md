# MESH: A Spectrum of Performance and Memory Usage Predictability in Extendible Segmented Hashing

## Build

```bash
make all
```

Binaries are placed under `bin/`. Synthetic-workload binaries end in `_SYNTHETIC` (e.g. `MESH_PERF_SYNTHETIC`, `CCEH_SYNTHETIC`).

Everything runs on plain DRAM by default, no PM/CXL hardware required. The only hardware-specific settings are in `hash_api.h`: `CXL_NODES` (NUMA node(s) to allocate from, default `{0}`) and `pool_size` (default 48GB). Edit these if your machine has a different NUMA layout or less memory.

## Run

```bash
./bin/<executable> <workload_prefix> <num_threads>
```

```bash
./bin/MESH_PERF_SYNTHETIC Synthetic_Skew_0_1_W100_R0_0_20M 96
```

Loads `<workload_prefix>.load`, then runs `<workload_prefix>.run`.

## Workloads

Generated under `Synthetic/`.

```bash
cd Synthetic
python3 workload_generator.py -p 8 -s 0.1 --load-ops 10000000 --run-ops 20000000 \
  --mix "insert=50,read=40,delete=10" --seed 42
```

`-s` is skew (0.1 = uniform). `--mix` must sum to 100. `--negative` makes reads target keys not in the loaded set.

Or generate a batch: `cd Synthetic && ./auto_gen.sh`.

Requires Python 3.8+.

## Scripts

All under `scripts/`, DRAM-only, output to stdout/stderr (no plotting). Each builds the binaries it needs and skips (with a warning) any that fail to build in the current environment, e.g. CLevel if `lib/libClevel.a` isn't present.

Every script below also takes an optional `--group cxl|rdma` flag (default `cxl`):
- `cxl` — the Section 6.3 comparison (MESH PERF/BAL/MEM vs. CCEH, Dash, SEPH, Pea, CLevel), PM persistence on.
- `rdma` — the Section 6.4 comparison (MESHmem only vs. RACE, SHARD), PM persistence off, since RACE/SHARD don't do PM durability of their own.

### Throughput (thread sweep)

```bash
scripts/throughput_thread_sweep.sh Synthetic_Skew_0_1_W100_R0_0_20M 1 4 16 96
```

Runs each baseline at each thread count given (here: 1, 4, 16, 96), prints a load/run throughput table. Add `--group rdma` to run the RDMA-group baselines instead.

### Latency (single thread)

```bash
scripts/latency_single_thread.sh Synthetic_Skew_0_1_W100_R0_0_20M
```

Runs each baseline single-threaded, prints its per-op latency percentile summary (0/25/50/75/90/99/99.9/99.99/99.999/100%).

### Convoy effect (queueing)

```bash
scripts/convoy_effect.sh --arrival poisson --mean_interarrival_ns 1000 --num_requests 2000000 --workers 4 --read_ratio 0.5
```

Runs each baseline's `QUEUE_LATENCY` build (true arrival-to-completion latency, capturing resize-stall pileup) and prints percentile/max queueing delay. The flags shown are all optional, with those defaults — e.g. just `scripts/convoy_effect.sh` also works.

### Load factor (memory utilization)

Not split by `--group`, since it's independent of PM persistence:

```bash
scripts/load_factor_sweep.sh Synthetic_Skew_0_1_W100_R0_0_300M results/
python3 scripts/analyze_load_factor.py results/*.out --skip 50
```

`load_factor_sweep.sh` runs every baseline's `-DLOAD_FACTOR` build (MESH PERF/BAL/MEM, CCEH, Dash, SEPH, Pea, RACE, SHARD — not CLevel, whose `load_factor()` is an unimplemented stub) and saves each one's raw per-epoch log to `results/<BIN>.out`. Each run intentionally ends in `abort()` after the last epoch; that's expected. `analyze_load_factor.py` then parses the saved logs and prints each baseline's average load factor; `--skip 50` discards the first 50 epochs (50M keys, 1M/epoch) as warmup before averaging — omit it to average over every epoch instead.
