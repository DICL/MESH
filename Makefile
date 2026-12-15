CXX      = g++
CXXFLAGS = -std=c++20 -O3 -march=native -L./ -I./ -I./third -g
#CXXFLAGS = -std=c++20 -O1 -g -fsanitize=address -fno-omit-frame-pointer -march=native
CURR := $(shell pwd)

# ── Per-hash-table compiler flags ────────────────────────────────────────────
CCEH_F := $(CXXFLAGS) -DCCEHT \
    -L./third/pmdk/src/nondebug \
    -I./third/pmdk/src/include \
    -Wl,-rpath,$(CURR)/third/pmdk/src/nondebug

DASH_F := $(CXXFLAGS) -DDASHT \
    -L./third/pmdk/src/nondebug \
    -I./third/pmdk/src/include \
    -Wl,-rpath,$(CURR)/third/pmdk/src/nondebug

CLEVEL_F := $(CXXFLAGS) -DCLEVELT \
    -I./third/CLevel/src/common -I./third/CLevel -I./third/CLevel/src

SEPH_F := $(CXXFLAGS) -DSEPHT \
    -L./third/pmdk/src/nondebug \
    -I./third/pmdk/src/include \
    -Wl,-rpath,$(CURR)/third/pmdk/src/nondebug

# ── PCM / bandwidth ──────────────────────────────────────────────────────────
# Intel PCM (https://github.com/intel/pcm), built separately -- not vendored
# in this repo. Override with `make PCM_DIR=/path/to/pcm` (or `export
# PCM_DIR=...`) if it's not at the default path. See LIBPCM below / README.
PCM_DIR ?= /home/smrc/pcm
PCM     := -I$(PCM_DIR) -L$(PCM_DIR)
#BANDWIDTH_FLAG := -DBANDWIDTH
BANDWIDTH_FLAG :=

# ── Common link flags per family ─────────────────────────────────────────────
MESH_LIBS   := -lpthread -lpcm -lnuma -mbmi2 -funroll-loops
CCEH_LIBS   := -lpthread -lpmemobj -DDEVDAX -lpcm -lnuma
DASH_LIBS   := -lpthread -lpmemobj -DDEVDAX -lpcm -lnuma
PEA_LIBS    := -lpthread -lpcm -lnuma
SEPH_LIBS   := -lpthread -lpmem -lpmemobj -lpcm -lnuma -lfmt
RSOH_LIBS   := -lpthread -lpcm -lnuma
CLEVEL_LIBS := -lpthread -lpmemobj -lpcm

# CXL port of Shard's RDMA Iceberg-hash baseline (see ~/MESH/third/SHARD).
SHARD_DIR   := ./third/SHARD
SHARD_LIBS  := -lpthread -lpcm -lnuma -L$(SHARD_DIR) -lfcontext

# CXL port of RACE, the SepHash authors' RDMA reimplementation (see ~/MESH/third/RACE).
# No libfcontext needed -- the coroutine/task-pool machinery SHARD's port still uses
# was stripped entirely for RACE (see the race_cxl.h/.cc header comments). -I$(SHARD_DIR)
# is still needed: race_cxl.h reuses SHARD's CxlNode (smart/cxl_backend.h) as-is.
RACE_DIR    := ./third/RACE
RACE_LIBS   := -lpthread -lpcm -lnuma

BIN_DIR := ./bin
LIB_DIR := ./lib

# ── PM crash-consistency toggle ──────────────────────────────────────────────
# `make mesh NO_PERSIST=1` builds MESH with every pool_addr->persist() call turned
# into a no-op (no clflush/mfence at all) -- useful for comparing against baselines
# that don't do PM durability of their own (e.g. SHARD). Default (unset) keeps the
# original persist behavior.
ifdef NO_PERSIST
PERSIST_FLAG := -DDISABLE_PM_PERSIST
else
PERSIST_FLAG :=
endif

# ── Build groups ─────────────────────────────────────────────────────────────
SYNTHETIC_TARGETS = \
    MESH_PERF_SYNTHETIC MESH_PERF_SYNTHETIC_RDMA MESH_PERF_SYNTHETIC_GC \
    MESH_MEM_SYNTHETIC MESH_MEM_SYNTHETIC_RDMA MESH_MEM_SYNTHETIC_GC \
    MESH_BAL_SYNTHETIC MESH_BAL_SYNTHETIC_RDMA MESH_BAL_SYNTHETIC_GC \
    CCEH_SYNTHETIC DASH_SYNTHETIC PEA_SYNTHETIC SEPH_SYNTHETIC RSOH_SYNTHETIC CLEVEL_SYNTHETIC \
    $(SHARD_TARGETS) $(RACE_TARGETS)

STANDARD_TARGETS = \
    MESH_PERF_STANDARD MESH_MEM_STANDARD MESH_BAL_STANDARD \
    CCEH_STANDARD DASH_STANDARD PEA_STANDARD SEPH_STANDARD RSOH_STANDARD CLEVEL

QUEUE_TARGETS = \
    MESH_PERF_QUEUE MESH_BAL_QUEUE MESH_MEM_QUEUE MESH_MEM_QUEUE_RDMA \
    CCEH_QUEUE DASH_QUEUE PEA_QUEUE RSOH_QUEUE SEPH_QUEUE CLEVEL_QUEUE \
    SHARD_QUEUE RACE_QUEUE

MESH_TARGETS = MESH_PERF_SYNTHETIC MESH_PERF_SYNTHETIC_RDMA MESH_PERF_SYNTHETIC_GC \
    MESH_BAL_SYNTHETIC MESH_BAL_SYNTHETIC_RDMA MESH_BAL_SYNTHETIC_GC \
    MESH_MEM_SYNTHETIC MESH_MEM_SYNTHETIC_RDMA MESH_MEM_SYNTHETIC_GC
SHARD_TARGETS = SHARD_SYNTHETIC SHARD_SYNTHETIC_nolat
RACE_TARGETS = RACE_SYNTHETIC RACE_SYNTHETIC_nolat

# -DLATENCY variants for the 6.3 (CXL Memory) and 6.4 (RDMA-on-CXL) baseline
# comparisons: single-thread per-op latency CDF, not part of `make all`.
LATENCY_TARGETS = \
    MESH_PERF_SYNTHETIC_LATENCY MESH_BAL_SYNTHETIC_LATENCY MESH_MEM_SYNTHETIC_LATENCY \
    MESH_MEM_SYNTHETIC_RDMA_LATENCY \
    CCEH_SYNTHETIC_LATENCY DASH_SYNTHETIC_LATENCY PEA_SYNTHETIC_LATENCY \
    SEPH_SYNTHETIC_LATENCY CLEVEL_SYNTHETIC_LATENCY

# Load-factor/memory-usage instrumentation builds (see ~/MESH/utilization).
# Not available for CLevel: its hash_api::load_factor() is an unimplemented
# stub that always returns 0.0.
LF_TARGETS = \
    MESH_PERF_LF_SYNTHETIC MESH_BAL_LF_SYNTHETIC MESH_MEM_LF_SYNTHETIC \
    CCEH_LF_SYNTHETIC DASH_LF_SYNTHETIC SEPH_LF_SYNTHETIC PEA_LF_SYNTHETIC \
    RACE_LF_SYNTHETIC SHARD_LF_SYNTHETIC

.PHONY: all synthetic standard queue mesh shard race lf latency clean LIBPCM CUSTOM_PMDK LIBFCONTEXT

all: synthetic

synthetic: $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(SYNTHETIC_TARGETS))
standard:  $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(STANDARD_TARGETS))
queue:     $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(QUEUE_TARGETS))
mesh:      $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(MESH_TARGETS))
shard:     $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(SHARD_TARGETS))
race:      $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(RACE_TARGETS))
lf:        $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(LF_TARGETS))
latency:   $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(LATENCY_TARGETS))

$(addprefix $(BIN_DIR)/, $(SYNTHETIC_TARGETS) $(STANDARD_TARGETS) $(QUEUE_TARGETS) $(LATENCY_TARGETS) $(LF_TARGETS)): LIBPCM
$(addprefix $(BIN_DIR)/, $(SHARD_TARGETS)): LIBPCM LIBFCONTEXT
$(addprefix $(BIN_DIR)/, $(RACE_TARGETS)): LIBPCM
$(BIN_DIR)/SHARD_QUEUE: LIBFCONTEXT
$(BIN_DIR)/SHARD_LF_SYNTHETIC: LIBFCONTEXT

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

LIBPCM:
	@test -f $(PCM_DIR)/libPCM.a || \
		(echo "ERROR: $(PCM_DIR)/libPCM.a not found." && \
		 echo "  Clone and build Intel PCM (https://github.com/intel/pcm), e.g.:" && \
		 echo "    git clone --recursive https://github.com/intel/pcm.git $(PCM_DIR) && make -C $(PCM_DIR)" && \
		 echo "  If PCM lives elsewhere, rerun with PCM_DIR=/path/to/pcm (or export PCM_DIR=...)." && \
		 exit 1)
	@test -e $(PCM_DIR)/libpcm.a || ln -sf libPCM.a $(PCM_DIR)/libpcm.a

CUSTOM_PMDK:
	chmod +x ./third/pmdk/utils/check-os.sh
	make -C ./third/pmdk/src NDCTL_ENABLE=n

# SHARD's task.h references jump_fcontext/make_fcontext/ontop_fcontext (coroutine
# context-switch primitives) even though our threading model never actually enables
# the coroutine task pool -- the symbols still have to resolve at link time. Built
# once into a small static lib, same pattern as LIBPCM.
LIBFCONTEXT:
	@test -f $(SHARD_DIR)/libfcontext.a || \
		($(CXX) -c $(SHARD_DIR)/fcontext-x64/jump.S -o $(SHARD_DIR)/fcontext-x64/jump.o && \
		 $(CXX) -c $(SHARD_DIR)/fcontext-x64/make.S -o $(SHARD_DIR)/fcontext-x64/make.o && \
		 $(CXX) -c $(SHARD_DIR)/fcontext-x64/ontop.S -o $(SHARD_DIR)/fcontext-x64/ontop.o && \
		 ar rcs $(SHARD_DIR)/libfcontext.a $(SHARD_DIR)/fcontext-x64/*.o)

# ── MESH ──────────────────────────────────────────────────────────────────────
MESH_CC        := $(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) $(PERSIST_FLAG) -DMESHT -DADAPTIVE_MARGIN
MESH_CC_RDMA   := $(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DDISABLE_PM_PERSIST -DMESHT -DADAPTIVE_MARGIN

$(BIN_DIR)/MESH_PERF_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_PERF_SYNTHETIC_RDMA: benchmark.cpp hash_api.h
	$(MESH_CC_RDMA) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_MEM_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_MEM_SYNTHETIC_RDMA: benchmark.cpp hash_api.h
	$(MESH_CC_RDMA) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL

# Load-factor/memory-usage instrumentation build: runs the LOAD_FACTOR epoch
# loop in benchmark.cpp (insert 1M keys, print "<load_factor> <memory_usage>",
# repeat, abort) instead of a normal timed run. See ~/MESH/utilization.
$(BIN_DIR)/MESH_MEM_LF_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL -DLOAD_FACTOR

$(BIN_DIR)/MESH_PERF_LF_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL -DLOAD_FACTOR

$(BIN_DIR)/MESH_BAL_LF_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

$(BIN_DIR)/MESH_BAL_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_BAL_SYNTHETIC_RDMA: benchmark.cpp hash_api.h
	$(MESH_CC_RDMA) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL

# Epoch-based GC builds: recycle resize-abandoned Bucket arrays instead of
# leaking them (see src/epoch_gc.hpp). Off by default everywhere else.
$(BIN_DIR)/MESH_PERF_SYNTHETIC_GC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL -DMESH_EPOCH_GC

$(BIN_DIR)/MESH_MEM_SYNTHETIC_GC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL -DMESH_EPOCH_GC

$(BIN_DIR)/MESH_BAL_SYNTHETIC_GC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL -DMESH_EPOCH_GC

$(BIN_DIR)/MESH_PERF_STANDARD: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DCXL

$(BIN_DIR)/MESH_MEM_STANDARD: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DCXL

$(BIN_DIR)/MESH_BAL_STANDARD: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DCXL

$(BIN_DIR)/MESH_PERF_QUEUE: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/MESH_BAL_QUEUE: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/MESH_MEM_QUEUE: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DQUEUE_LATENCY -DCXL

# Persist-off MESHmem convoy build, for the 6.4 MESHmem-vs-RACE/SHARD comparison.
$(BIN_DIR)/MESH_MEM_QUEUE_RDMA: benchmark.cpp hash_api.h
	$(MESH_CC_RDMA) -o $@ $< $(MESH_LIBS) -DMEM -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/MESH_PERF_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/MESH_BAL_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/MESH_MEM_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/MESH_MEM_SYNTHETIC_RDMA_LATENCY: benchmark.cpp hash_api.h
	$(MESH_CC_RDMA) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL -DLATENCY

# ── CCEH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/CCEH_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CCEH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/CCEH_STANDARD: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CCEH_LIBS) -DCXL

$(BIN_DIR)/CCEH_QUEUE: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) -o $@ $< $(CCEH_LIBS) -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/CCEH_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CCEH_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/CCEH_LF_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CCEH_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── DASH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/DASH_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(DASH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/DASH_STANDARD: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(DASH_LIBS) -DCXL

$(BIN_DIR)/DASH_QUEUE: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) -o $@ $< $(DASH_LIBS) -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/DASH_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(DASH_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/DASH_LF_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(DASH_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── PEA ───────────────────────────────────────────────────────────────────────
$(BIN_DIR)/PEA_SYNTHETIC: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/PEA_STANDARD: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DCXL

$(BIN_DIR)/PEA_QUEUE: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) -DPEAT -o $@ $< $(PEA_LIBS) -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/PEA_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/PEA_LF_SYNTHETIC: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── SEPH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/SEPH_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(SEPH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(SEPH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/SEPH_STANDARD: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(SEPH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(SEPH_LIBS) -DCXL

$(BIN_DIR)/SEPH_QUEUE: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(SEPH_F) $(PCM) -o $@ $< $(SEPH_LIBS) -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/SEPH_SYNTHETIC_LATENCY: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(SEPH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(SEPH_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/SEPH_LF_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(SEPH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(SEPH_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── RSOH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/RSOH_SYNTHETIC: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DRSOH -o $@ $< $(RSOH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/RSOH_STANDARD: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DRSOH -o $@ $< $(RSOH_LIBS) -DCXL

$(BIN_DIR)/RSOH_QUEUE: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) -DRSOH -o $@ $< $(RSOH_LIBS) -DQUEUE_LATENCY -DCXL

# ── CLEVEL ────────────────────────────────────────────────────────────────────
$(BIN_DIR)/CLEVEL: benchmark.cpp $(LIB_DIR)/libClevel.a hash_api.h
	$(CXX) $(CLEVEL_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CLEVEL_LIBS) -DCXL

$(BIN_DIR)/CLEVEL_SYNTHETIC: benchmark.cpp $(LIB_DIR)/libClevel.a hash_api.h
	$(CXX) $(CLEVEL_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CLEVEL_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/CLEVEL_SYNTHETIC_LATENCY: benchmark.cpp $(LIB_DIR)/libClevel.a hash_api.h
	$(CXX) $(CLEVEL_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CLEVEL_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/CLEVEL_QUEUE: benchmark.cpp $(LIB_DIR)/libClevel.a hash_api.h
	$(CXX) $(CLEVEL_F) $(PCM) -o $@ $< $(CLEVEL_LIBS) -DQUEUE_LATENCY -DCXL

# ── SHARD (CXL port) ──────────────────────────────────────────────────────────
$(BIN_DIR)/SHARD_SYNTHETIC: benchmark.cpp hash_api.h third/SHARD/shard.cpp third/SHARD/shard.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(SHARD_DIR) -DSHARDT -o $@ $< $(SHARD_LIBS) -DSYNTHETIC -DCXL -DLATENCY

# -DLATENCY off, for pure throughput -- matches RACE_SYNTHETIC_nolat below,
# since -DLATENCY's own instrumentation measurably distorts throughput
# (breaks ILP/MLP overlap).
$(BIN_DIR)/SHARD_SYNTHETIC_nolat: benchmark.cpp hash_api.h third/SHARD/shard.cpp third/SHARD/shard.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(SHARD_DIR) -DSHARDT -o $@ $< $(SHARD_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/SHARD_QUEUE: benchmark.cpp hash_api.h third/SHARD/shard.cpp third/SHARD/shard.h
	$(CXX) $(CXXFLAGS) $(PCM) -I$(SHARD_DIR) -DSHARDT -o $@ $< $(SHARD_LIBS) -DQUEUE_LATENCY -DCXL

# See MESH_MEM_LF_SYNTHETIC above -- same LOAD_FACTOR epoch-loop instrumentation.
$(BIN_DIR)/SHARD_LF_SYNTHETIC: benchmark.cpp hash_api.h third/SHARD/shard.cpp third/SHARD/shard.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(SHARD_DIR) -DSHARDT -o $@ $< $(SHARD_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── RACE (CXL port) ───────────────────────────────────────────────────────────
# RACE_SYNTHETIC: -DLATENCY on, for per-op latency CDF (stdout: "<ns> <cdf>" lines).
# RACE_SYNTHETIC_nolat: -DLATENCY off, for pure throughput -- matches
# SHARD_SYNTHETIC_nolat, since -DLATENCY's own instrumentation measurably
# distorts throughput (breaks ILP/MLP overlap).
$(BIN_DIR)/RACE_SYNTHETIC: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/RACE_SYNTHETIC_nolat: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/RACE_QUEUE: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DQUEUE_LATENCY -DCXL

# See MESH_MEM_LF_SYNTHETIC above -- same LOAD_FACTOR epoch-loop instrumentation.
$(BIN_DIR)/RACE_LF_SYNTHETIC: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── Misc ──────────────────────────────────────────────────────────────────────
clean:
	rm -f *.o *.a
