# MESH: A Spectrum of Performance and Memory Usage Predictability in Extendible Segmented Hashing

## Build

```bash
make all
```

Binaries are placed under `bin/`. Synthetic-workload binaries end in `_SYNTHETIC` (e.g. `MESH_PERF_SYNTHETIC`, `CCEH_SYNTHETIC`).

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
