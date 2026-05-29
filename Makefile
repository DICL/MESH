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
PCM     := -I$(PCM_DIR)/src -L$(PCM_DIR)/build/src
#BANDWIDTH_FLAG := -DBANDWIDTH
BANDWIDTH_FLAG :=

# ── Common link flags per family ─────────────────────────────────────────────
MESH_LIBS   := -lpthread -lpmem2 -lpcm -lnuma -lpapi -mbmi2 -funroll-loops
CCEH_LIBS   := -lpthread -lpmemobj -lpmem2 -DDEVDAX -lpcm -lnuma
DASH_LIBS   := -lpthread -lpmemobj -lpmem2 -DDEVDAX -lpcm -lnuma
PEA_LIBS    := -lpthread -lpmem2 -lpcm -lnuma
SEPH_LIBS   := -lpthread -lpmem -lpcm -lnuma -lfmt
RSOH_LIBS   := -lpthread -lpmem2 -lpcm -lnuma
CLEVEL_LIBS := -lpthread -lpmemobj -lpcm

BIN_DIR := ./bin
LIB_DIR := ./lib

# ── Build groups ─────────────────────────────────────────────────────────────
SYNTHETIC_TARGETS = \
    MESH_PERF_SYNTHETIC MESH_MEM_SYNTHETIC MESH_AVG_SYNTHETIC \
    CCEH_SYNTHETIC DASH_SYNTHETIC PEA_SYNTHETIC SEPH_SYNTHETIC RSOH_SYNTHETIC CLEVEL_SYNTHETIC

STANDARD_TARGETS = \
    MESH_PERF_STANDARD MESH_MEM_STANDARD MESH_AVG_STANDARD \
    CCEH_STANDARD DASH_STANDARD PEA_STANDARD SEPH_STANDARD RSOH_STANDARD CLEVEL

QUEUE_TARGETS = \
    MESH_PERF_QUEUE MESH_AVG_QUEUE MESH_MEM_QUEUE \
    CCEH_QUEUE DASH_QUEUE PEA_QUEUE RSOH_QUEUE SEPH_QUEUE

.PHONY: all synthetic standard queue clean LIBPCM CUSTOM_PMDK

all: synthetic

synthetic: $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(SYNTHETIC_TARGETS))
standard:  $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(STANDARD_TARGETS))
queue:     $(BIN_DIR) $(addprefix $(BIN_DIR)/, $(QUEUE_TARGETS))

$(addprefix $(BIN_DIR)/, $(SYNTHETIC_TARGETS) $(STANDARD_TARGETS) $(QUEUE_TARGETS)): LIBPCM

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

LIBPCM:
	@test -f $(PCM_DIR)/build/src/libpcm.a || \
		(cmake -B $(PCM_DIR)/build $(PCM_DIR) -DBUILD_SHARED_LIBS=OFF -DCMAKE_BUILD_TYPE=Release && \
		 $(MAKE) -C $(PCM_DIR)/build pcm)

CUSTOM_PMDK:
	chmod +x ./third/pmdk/utils/check-os.sh
	make -C ./third/pmdk/src

# ── MESH ──────────────────────────────────────────────────────────────────────
MESH_CC := $(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DMESHT -DADAPTIVE_MARGIN

$(BIN_DIR)/MESH_PERF_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_MEM_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_AVG_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL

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

$(BIN_DIR)/MESH_VIZ: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DSEGMENT_VIZ -DCXL

$(BIN_DIR)/MESH_BREAKDOWN: benchmark.cpp hash_api.h
	$(MESH_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DBREAKDOWN -DCXL

# ── MESH FP ───────────────────────────────────────────────────────────────────
MESH_FP_CC := $(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DMESH_FPT

$(BIN_DIR)/MESH_FP_PERF_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_FP_CC) -o $@ $< $(MESH_LIBS) -DPERF -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_FP_MEM_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_FP_CC) -o $@ $< $(MESH_LIBS) -DMEM -DSYNTHETIC -DCXL

$(BIN_DIR)/MESH_FP_AVG_SYNTHETIC: benchmark.cpp hash_api.h
	$(MESH_FP_CC) -o $@ $< $(MESH_LIBS) -DSYNTHETIC -DCXL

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
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DSYNTHETIC -DCXL

$(BIN_DIR)/PEA_STANDARD: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) $(BANDWIDTH_FLAG) -DPEAT -o $@ $< $(PEA_LIBS) -DCXL

$(BIN_DIR)/PEA_QUEUE: benchmark.cpp hash_api.h
	$(CXX) $(CXXFLAGS) $(PCM) -DPEAT -o $@ $< $(PEA_LIBS) -DQUEUE_LATENCY -DCXL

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

# ── Misc ──────────────────────────────────────────────────────────────────────
clean:
	rm -f *.o *.a
