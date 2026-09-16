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

# ── PCM / bandwidth ──────────────────────────────────────────────────────────
PCM_DIR := /home/smrc/pcm
PCM     := -I$(PCM_DIR) -L$(PCM_DIR)
#BANDWIDTH_FLAG := -DBANDWIDTH
BANDWIDTH_FLAG :=

# ── Common link flags per family ─────────────────────────────────────────────
MESH_LIBS   := -lpthread -lpmem2 -lpcm -lnuma -mbmi2 -funroll-loops
CCEH_LIBS   := -lpthread -lpmemobj -lpmem2 -DDEVDAX -lpcm -lnuma
DASH_LIBS   := -lpthread -lpmemobj -lpmem2 -DDEVDAX -lpcm -lnuma
PEA_LIBS    := -lpthread -lpmem2 -lpcm -lnuma
SEPH_LIBS   := -lpthread -lpmem -lpcm -lnuma -lfmt
RSOH_LIBS   := -lpthread -lpmem2 -lpcm -lnuma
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
    MESH_PERF_SYNTHETIC MESH_PERF_SYNTHETIC_RDMA \
    MESH_MEM_SYNTHETIC MESH_MEM_SYNTHETIC_RDMA \
    MESH_AVG_SYNTHETIC MESH_AVG_SYNTHETIC_RDMA \
    CCEH_SYNTHETIC DASH_SYNTHETIC PEA_SYNTHETIC SEPH_SYNTHETIC RSOH_SYNTHETIC CLEVEL_SYNTHETIC \
    $(SHARD_TARGETS) $(RACE_TARGETS)

STANDARD_TARGETS = \
    MESH_PERF_STANDARD MESH_MEM_STANDARD MESH_AVG_STANDARD \
    CCEH_STANDARD DASH_STANDARD PEA_STANDARD SEPH_STANDARD RSOH_STANDARD CLEVEL

QUEUE_TARGETS = \
    MESH_PERF_QUEUE MESH_AVG_QUEUE MESH_MEM_QUEUE \
    CCEH_QUEUE DASH_QUEUE PEA_QUEUE RSOH_QUEUE SEPH_QUEUE

MESH_TARGETS = MESH_PERF_SYNTHETIC MESH_PERF_SYNTHETIC_RDMA \
    MESH_AVG_SYNTHETIC MESH_AVG_SYNTHETIC_RDMA \
    MESH_MEM_SYNTHETIC MESH_MEM_SYNTHETIC_RDMA
SHARD_TARGETS = SHARD_SYNTHETIC
RACE_TARGETS = RACE_SYNTHETIC RACE_SYNTHETIC_nolat

# Load-factor/memory-usage instrumentation builds (see ~/MESH/utilization).
LF_TARGETS = MESH_MEM_LF_SYNTHETIC RACE_LF_SYNTHETIC SHARD_LF_SYNTHETIC

.PHONY: all synthetic standard queue mesh shard race lf clean LIBPCM CUSTOM_PMDK LIBFCONTEXT

all: synthetic

synthetic: $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(SYNTHETIC_TARGETS))
standard:  $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(STANDARD_TARGETS))
queue:     $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(QUEUE_TARGETS))
mesh:      $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(MESH_TARGETS))
shard:     $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(SHARD_TARGETS))
race:      $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(RACE_TARGETS))
lf:        $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(LF_TARGETS))

$(addprefix $(BIN_DIR)/, $(SYNTHETIC_TARGETS) $(STANDARD_TARGETS) $(QUEUE_TARGETS)): LIBPCM
$(addprefix $(BIN_DIR)/, $(SHARD_TARGETS)): LIBPCM LIBFCONTEXT
$(addprefix $(BIN_DIR)/, $(RACE_TARGETS)): LIBPCM
$(BIN_DIR)/MESH_MEM_LF_SYNTHETIC: LIBPCM
$(BIN_DIR)/RACE_LF_SYNTHETIC: LIBPCM
$(BIN_DIR)/SHARD_LF_SYNTHETIC: LIBPCM LIBFCONTEXT

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

LIBPCM:
	@test -f $(PCM_DIR)/libPCM.a || \
		(echo "ERROR: $(PCM_DIR)/libPCM.a not found. Build PCM in $(PCM_DIR) first." && exit 1)
	@test -e $(PCM_DIR)/libpcm.a || ln -sf libPCM.a $(PCM_DIR)/libpcm.a

CUSTOM_PMDK:
	chmod +x ./third/pmdk/utils/check-os.sh
	make -C ./third/pmdk/src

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

$(BIN_DIR)/MESH_AVG_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_AVG_SYNTHETIC_RDMA: benchmark.cpp hash_api.h
	$(MESH_CC_RDMA) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_PERF_STANDARD: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DCXL

$(BIN_DIR)/MESH_MEM_STANDARD: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DCXL

$(BIN_DIR)/MESH_AVG_STANDARD: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DCXL

$(BIN_DIR)/MESH_PERF_QUEUE: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/MESH_AVG_QUEUE: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DQUEUE_LATENCY -DCXL

$(BIN_DIR)/MESH_MEM_QUEUE: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DQUEUE_LATENCY -DCXL

# ── CCEH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/CCEH_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CCEH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/CCEH_STANDARD: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(CCEH_LIBS) -DCXL

$(BIN_DIR)/CCEH_QUEUE: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(CCEH_F) $(PCM) -o $@ $< $(CCEH_LIBS) -DQUEUE_LATENCY -DCXL

# ── DASH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/DASH_SYNTHETIC: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(DASH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/DASH_STANDARD: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) $(BANDWIDTH_FLAG) -o $@ $< $(DASH_LIBS) -DCXL

$(BIN_DIR)/DASH_QUEUE: benchmark.cpp hash_api.h CUSTOM_PMDK
	$(CXX) $(DASH_F) $(PCM) -o $@ $< $(DASH_LIBS) -DQUEUE_LATENCY -DCXL

# ── PEA ───────────────────────────────────────────────────────────────────────
$(BIN_DIR)/PEA_SYNTHETIC: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/PEA_STANDARD: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DCXL

$(BIN_DIR)/PEA_QUEUE: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) -I./third/peahash/util $(PCM) -DPEAT -o $@ $< $(PEA_LIBS) -DQUEUE_LATENCY -DCXL

# ── SEPH ──────────────────────────────────────────────────────────────────────
$(BIN_DIR)/SEPH_SYNTHETIC: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DSEPHT -o $@ $< $(SEPH_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/SEPH_STANDARD: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DSEPHT -o $@ $< $(SEPH_LIBS) -DCXL

$(BIN_DIR)/SEPH_QUEUE: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) -DSEPHT -o $@ $< $(SEPH_LIBS) -DQUEUE_LATENCY -DCXL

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

# ── SHARD (CXL port) ──────────────────────────────────────────────────────────
$(BIN_DIR)/SHARD_SYNTHETIC: benchmark.cpp hash_api.h third/SHARD/shard.cpp third/SHARD/shard.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(SHARD_DIR) -DSHARDT -o $@ $< $(SHARD_LIBS) -DSYNTHETIC -DCXL -DLATENCY

# See MESH_MEM_LF_SYNTHETIC above -- same LOAD_FACTOR epoch-loop instrumentation.
$(BIN_DIR)/SHARD_LF_SYNTHETIC: benchmark.cpp hash_api.h third/SHARD/shard.cpp third/SHARD/shard.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(SHARD_DIR) -DSHARDT -o $@ $< $(SHARD_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── RACE (CXL port) ───────────────────────────────────────────────────────────
# RACE_SYNTHETIC: -DLATENCY on, for per-op latency CDF (stdout: "<ns> <cdf>" lines).
# RACE_SYNTHETIC_nolat: -DLATENCY off, for pure throughput -- matches
# SHARD_SYNTHETIC_nolat / MESH_MEM_SYNTHETIC_nolat_nopersist, since -DLATENCY's
# own instrumentation measurably distorts throughput (breaks ILP/MLP overlap).
$(BIN_DIR)/RACE_SYNTHETIC: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DSYNTHETIC -DCXL -DLATENCY

$(BIN_DIR)/RACE_SYNTHETIC_nolat: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DSYNTHETIC -DCXL

# See MESH_MEM_LF_SYNTHETIC above -- same LOAD_FACTOR epoch-loop instrumentation.
$(BIN_DIR)/RACE_LF_SYNTHETIC: benchmark.cpp hash_api.h third/RACE/race_cxl.cc third/RACE/race_cxl.h third/RACE/hash.cc
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -I$(RACE_DIR) -I$(SHARD_DIR) -DRACET -o $@ $< $(RACE_LIBS) -DSYNTHETIC -DCXL -DLOAD_FACTOR

# ── Misc ──────────────────────────────────────────────────────────────────────
clean:
	rm -f *.o *.a
