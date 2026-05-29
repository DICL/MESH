# MESH: Masked Extendible Segmented Hashing

This repository provides the implementation of **MESH** and several comparison hash index structures.  
All source code is implemented in C++ and can be compiled and executed in a Linux environment.

---

## 📁 Repository Structure

```
MESH/
├── src/              # Source code for MESH
├── third/            # Comparison hash index implementations (e.g., CCEH, DASH, SEPH, etc.)
├── Synthetic/        # Synthetic benchmark generator and datasets
├── Graph/            # SNAP-based graph workloads and preprocessing scripts
├── bin/              # Executables generated after compilation
├── lib/              # Compiled libraries
├── libpmemobj++/     # PMDK dependency (if applicable)
├── timer.h           # Timer utility
└── Makefile          # Build configuration
```
---

## ⚙️ Compilation

To build all components, simply run:
```bash
make all
All executables will be generated under the bin/ directory.
For synthetic benchmarks, the executable must be compiled with the -DSYNTHETIC option enabled.

🚀 Execution
After compilation, run benchmarks using the following syntax:

./bin/{executable_name} {benchmark_name} {num_threads}
Example
./bin/MESH_PERF_SYNTHETIC Synthetic_Skew_0_1_W100_R0_0_20M 96
{executable_name}: The hash index to run (e.g., MESH_PERF_SYNTHETIC, CCEH_SYNTHETIC etc.)

{benchmark_name}: Benchmark file prefix (without .run or .load)

{num_threads}: Number of threads to execute

🧪 Synthetic Benchmark Generation
Synthetic workloads can be generated using:

./Synthetic/auto_gen.sh
Inside the script, specify the desired workloads or manually run:

python3 workload_generator.py \
  --peaks 8 \
  --scale 0.1 \
  --load-ops 10000000 \
  --run-ops 20000000 \
  --mix "insert=50,read=40,delete=10" \
  --seed 42
Parameter Description
Index	Parameter	Description
[1]	-p	Peak interval
[2]	-s	Skew factor (0.1 = uniform)
[3]	--load-ops	Number of load operations
[4]	--run-ops	Number of run operations
[5]	--mix	Read/write ratio
[6]	--seed	Random seed
[7] --negative 

--mix controls the ratio of insert, read, and delete operations in the RUN phase.

The values in --mix should sum to 100.

If --negative is specified, READ operations target keys that were not inserted in the LOAD phase.

This generates workload files in the following format:

Synthetic_Skew_0_1_W100_R0_0_20M.load
Synthetic_Skew_0_1_W100_R0_0_20M.run

🌐 Graph Workload Generation
Graph-based workloads are created using datasets from the SNAP repository.

Download a dataset (e.g., email-EuAll.txt.gz)

Preprocess it into benchmark format:

./Graph/preprocess_snap_to_load_run.py
This script converts the dataset into:

Graph_email.load
Graph_email.run
Execute the benchmark in the same way as synthetic workloads:

./bin/MESH_PERF Graph_email 96

🧩 Notes
Both Synthetic and Graph workloads use unified .load and .run formats.

Thread counts, dataset names, and workload mixes can be freely customized.

Requires Python ≥ 3.8 for workload generation scripts.

📄 Example Workflow
# 1. Build
make all

# 2. Generate synthetic workload
cd Synthetic
python3 workload_generator.py -p 8 -s 0.1 --load-ops 0 --run-ops 20000000 --mix "read=0,insert=100" --seed 42

# 3. Run benchmark
cd ..
./bin/MESH Synthetic_Skew_0_1_W100_R0_0_20M 96

# 4. (Optional) Generate graph workload
cd Graph
python3 preprocess_snap_to_load_run.py
cd ..
./bin/MESH Graph_email 96

📚 References
SNAP Datasets: https://snap.stanford.edu/data/


