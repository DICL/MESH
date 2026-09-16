#include <stdlib.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <regex>
#include <string>
#include <vector>
#include <thread>
#include <dirent.h>
#include <sys/mman.h>
#include <set>
#include <array>

/* Microbench Option */
//#define LATENCY
//#define LOAD_FACTOR
//#define REAL_TIME
//#define TIMELINE

#include "cpucounters.h"
#include "hash_api.h"
#include "timer.h"
#include "utils.h"

using namespace pcm;
using namespace std;

/* Option that clear cache only last-level cache */
#define FAST_CLEAR_CACHE

#define PHYSICAL_CORE   48
#define HYPER_THREADING 2
#define L2_CACHE        96
#define L3_CACHE        120

enum { OP_INSERT, OP_READ, OP_UPDATE, OP_DELETE };
enum workload_type { YCSB, PiBench, Synthetic, RealWorld, Sequential };
enum Hash_ {
    RSOH_t, /* Working Title */
    CCEH_t,
    Dash_t,
    Pea_t,
    SEPH_t,
    CLEVEL_t,
    PCLHT_t
};

inline void SetAffinity(int coreid) {
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(coreid, &mask);
    sched_setaffinity(syscall(__NR_gettid), sizeof(mask), &mask);
}

int CpuSequenceRR(const int num) {
    if (num < 48)
        return (num % 2 == 0) ? (num / 2) : (num / 2 + 24);
    else
        return (num % 2 == 0) ? (num / 2 + 24) : (num / 2 + 48);
}

/* Move hardware IRQs onto non-benchmark cores so benchmark threads are not
 * interrupted by interrupt handlers. Requires root. */
static void shield_cores_from_irqs(int num_thread) {
    /* 3 × 32-bit words covering up to 96 cores.
     * word[0] = cores 64-95 (MSB in affinity file)
     * word[1] = cores 32-63
     * word[2] = cores  0-31 (LSB) */
    uint32_t bench[3] = {0, 0, 0};
    for (int i = 0; i < num_thread; i++) {
        int c = CpuSequenceRR(i);
        bench[2 - c / 32] |= (1u << (c % 32));
    }

    const int total = PHYSICAL_CORE * HYPER_THREADING;
    uint32_t all[3] = {0, 0, 0};
    for (int c = 0; c < total && c < 96; c++)
        all[2 - c / 32] |= (1u << (c % 32));

    uint32_t irq[3];
    for (int w = 0; w < 3; w++) irq[w] = all[w] & ~bench[w];
    if (!irq[0] && !irq[1] && !irq[2]) memcpy(irq, all, sizeof(all));

    char mask[64];
    if (irq[0])
        snprintf(mask, sizeof(mask), "%x,%08x,%08x", irq[0], irq[1], irq[2]);
    else if (irq[1])
        snprintf(mask, sizeof(mask), "%x,%08x", irq[1], irq[2]);
    else
        snprintf(mask, sizeof(mask), "%x", irq[2]);

    int ok = 0, fail = 0;
    DIR *d = opendir("/proc/irq");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d))) {
            if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
            char path[256];
            snprintf(path, sizeof(path), "/proc/irq/%s/smp_affinity", ent->d_name);
            FILE *f = fopen(path, "w");
            if (f) { fprintf(f, "%s\n", mask); fclose(f); ok++; }
            else fail++;
        }
        closedir(d);
    }
    FILE *f = fopen("/proc/irq/default_smp_affinity", "w");
    if (f) { fprintf(f, "%s\n", mask); fclose(f); }

    printf("[IRQ Shield] mask=%s  ok=%d  fail=%d%s\n",
        mask, ok, fail, fail > 0 ? " (needs root)" : "");
}

void clear_cache(uint64_t size_mb) {
    const uint64_t dummy_len = size_mb * 1024 * 1024;
    int *dummy = new int[dummy_len];

    for (uint64_t i = 0; i < dummy_len; i++) {
        dummy[i] = rand();
    }

    for (uint64_t i = 0; i < dummy_len; i += 16) {
        _mm_clflush(&dummy[i]);
    }

    _mm_mfence();
    delete[] dummy;
}

void clear_cache() {
    const size_t SIZE = 1024 * 1024 * 256;
    int *dummy = new int[SIZE];

    for (size_t i = 0; i < SIZE; i++) {
        dummy[i] = i;
    }

    for (size_t i = 100; i < SIZE - 100; i++) {
        dummy[i] = dummy[i - rand() % 100] + dummy[i + rand() % 100];
    }

    delete[] dummy;
}

inline uint64_t rdtsc_start_() {
    uint32_t dummy;
    uint64_t rax, rdx;
    asm volatile("lfence\n\t"
                 "rdtsc\n\t"
                 : "=a" (rax), "=d" (rdx)
                 :
                 : "memory");
    return (rdx << 32) | rax;
}

inline uint64_t rdtsc_end_() {
    uint32_t dummy;
    uint64_t rax, rdx;
    asm volatile("rdtscp\n\t"
                 "lfence\n\t"
                 : "=a" (rax), "=d" (rdx), "=c" (dummy)
                 :
                 : "memory");
    return (rdx << 32) | rax;
}

uint64_t LOAD_SIZE;
uint64_t RUN_SIZE;
uint64_t MAX_SIZE_LOAD         = 300000000ULL;
uint64_t MAX_SIZE_RUN          = 300000000ULL;
uint64_t LOAD_FACTOR_ITERATION = 300;
uint64_t LOAD_FACTOR_UNIT      = 1000000;

void run_test(workload_type wlt, int num_thread, std::string load_data,
              std::string run_data, hash_api *&h, std::string workload, ThreadMetrics *metrics) {
    char values[] =
        "NvhE8N7yR26f4bbpMJnUKgHncH6QbsI10HyxlvYHKFiMk5nPNDbueF2xKLzteSd0NazU2APk"
        "JWXvBW2oUu8dkZnWMMu37G8TH2qm"
        "S0c8A9z41pxrC6ZU79OnfCZ06DsNXWY3U4dt1JTGQVvylBdZSlHWXC4PokCxsMdjv8xRptFM"
        "MQyHZRqMhNDnrsGKA12DEr7Zur0n"
        "tZpsyreMmPwuw7WMRnoN5wAYWtkqDwXyQlYb4RgtSc4xsonpTx2UhIUi15oJTx1CXAhmECac"
        "CQfntFnrSZt5qs1L64eeJ9Utus0N"
        "mKgEFV8qYDsNtJ21TkjCyCDhVIATkEugCw1BfNIB9AZDGiqXc0llp4rlJPl4bIG2QC4La3M1"
        "oh3yGlZTmdvN5pj1sIGkolpdoYVJ"
        "0NZM9KAo1d5sGFv9yGC7X0CTDOqyRu5c4NPktU70NbKqWNXa1kcaigIfeAuvJBs0Wso2osHz"
        "OjrbawgpfBPs1ePaWHgw7vbOcu9v"
        "Cqz1GnmdQw4mGSo4cc6tebQuKqLkQHuXa1MdRmzinBRoGQBQehqrDmmfNhcxfozcU7hOTjFA"
        "jryJ4HdSK57gOlrte5sZlvDW9rFd"
        "4OxG6WtFdZomRQPTNc4D9t7smqBR9EYDSjiAAqmIgZUiycHrlv6JQzEiexjqfGUbo8oJV6wi"
        "u7l3Jlfb94uByDxoexkMT5AjJzls"
        "er1dc9EfQz88q5Hv00g53Q3H6jcgicoY8YW5K4josd2e53ikesQi2kzqvTI9xxM5wtFexkFm"
        "8wFdMs6YmNpvNgTf37Hz204wX1Sf"
        "djFmCYEcP533LYcGB7CslEVMPYRZXHBT98XKtt8RqES7HBW65xSJRSj3qhIDUsgeu2Flo4Yq"
        "S68QoE69JzyBnwmmYw6uulVLVIAe"
        "iLl49oUhEiEjem8RrHPpEvrUoLDWwMdh14MfxwmEQbtGnUHEpRktUB6b7JTJN8OHBlLrvr71"
        "TkRK728ZgRv32rMZJ46O17qHTYc4"
        "AepNCGbpTII0J05OYiush6hiDo6H5pVHVUWy3nm7BBrBzEHVOCBMHNniw4CIzfavGLaUfgjl"
        "Bg0D4JBmYmkg0A4maCXsE9QTnGbA"
        "fQErGZkdMnRxXJ5EJ627e7zuFuVtazb0L65B3nU5R9tyUl2bTZiDcakK9evrTXoTkbkGjkCO"
        "iMSThGFScb6Lsgvl5wNCzlUZCxof"
        "jYQCLusRkXEm0CNVuifTnytctwLfKjwob4hJ0WxlQN9FV9Mm9zT61EQ8zEMrqr6hf7XMqhcQ"
        "R7DWAaf1fM4oNLIA7ZdKaspUaU6h"
        "oP2w3t3MktVaBp6MgS6Apbkb7EsihETHHqKFkKMCkYBbKfgsq7Jy49T1Wx2UJsD3XX03kVBb"
        "qRWmryYoMIqiCTCTqa0jIKzqQEnN";

    std::string insert("INSERT");
    std::string remove("DELETE");
    std::string read("READ");
    std::string update("UPDATE");
    std::ifstream infile_load(load_data);
    std::string op;
    uint64_t key;
    uint64_t value_len;
    std::vector<uint64_t> init_keys(MAX_SIZE_LOAD);
    std::vector<uint64_t> keys(MAX_SIZE_RUN);
    std::vector<uint64_t> init_value_lens(MAX_SIZE_LOAD);
    std::vector<uint64_t> value_lens(MAX_SIZE_RUN);
    std::vector<int> ops(MAX_SIZE_RUN);

    int count = 0;
    while ((count < MAX_SIZE_LOAD) && infile_load.good()) {
        infile_load >> op >> key >> value_len;
        if (!op.size()) continue;
        if (op.size() && op.compare(insert) != 0) {
            std::cerr << "READING LOAD FILE FAIL!" << std::endl;
            std::cerr << op << std::endl;
            return;
        }
        init_keys[count] = key;
        init_value_lens[count] = value_len;
        count++;
    }
    LOAD_SIZE = count;
    infile_load.close();
    fprintf(stderr, "Loaded %lu keys for initialing. \n", LOAD_SIZE);
#ifdef LOAD_FACTOR
    // Cap the epoch count to what the load file actually populated -- the
    // default (300 * 1e6 = 300M) silently overruns `init_keys` past LOAD_SIZE
    // for any smaller workload, feeding zero-valued keys into every later
    // epoch (the vector value-initializes) and, for structures whose split
    // decision depends on the actual key distribution, walking straight into
    // a degenerate repeated-single-key insert storm.
    LOAD_FACTOR_ITERATION = LOAD_SIZE / LOAD_FACTOR_UNIT;
#endif

    std::ifstream infile_run(run_data);
    count = 0;
    while ((count < MAX_SIZE_RUN) && infile_run.good()) {
        infile_run >> op >> key;
        if (op.compare(insert) == 0) {
            infile_run >> value_len;
            ops[count] = OP_INSERT;
            keys[count] = key;
            value_lens[count] = value_len;
        } else if (op.compare(update) == 0) {
            infile_run >> value_len;
            ops[count] = OP_UPDATE;
            keys[count] = key;
            value_lens[count] = value_len;
        } else if (op.compare(read) == 0) {
            ops[count] = OP_READ;
            keys[count] = key;
        } else if (op.compare(remove) == 0) {
            ops[count] = OP_DELETE;
            keys[count] = key;
        } else {
            continue;
        }
        count++;
    }
    RUN_SIZE = count;
    std::cerr << "Run Size: " << RUN_SIZE << std::endl;

    fprintf(stderr, "Loaded %d keys for running.\n", count);
    Timer tr;
    tr.start();
#if defined(PEAT) || defined(SHARDT) || defined(RACET)
    h = new hash_api(num_thread);
#else
    h = new hash_api();
#endif
    fprintf(stderr, "hash: %s %.1f ms.\n", h->hash_name().c_str(),
            (double)tr.elapsed<std::chrono::milliseconds>());

    /* Load Phase */
#ifdef PRELOAD
    auto pre_part = (LOAD_SIZE * 0.1) / num_thread;
    auto part = (LOAD_SIZE * 0.9) / num_thread;
#else
    auto part = LOAD_SIZE / num_thread; /* Partition load data per thread */
    auto remainder = LOAD_SIZE % num_thread;
#endif

    {
        Timer sw;
        std::thread ths[num_thread];

        auto insert = [&](size_t start, size_t len, int tid, void **kv_pool) {
            SetAffinity(CpuSequenceRR(tid));
            auto end = start + len;

#ifdef LOAD_FACTOR
            printf("Calculate Load Factor per %ld Key-Value\n during %ld Iteration\n",
                   LOAD_FACTOR_UNIT, LOAD_FACTOR_ITERATION);
            for (size_t i = 0; i < LOAD_FACTOR_ITERATION; ++i) {
                std::cout << "EPOCH[" << i << "]" << std::endl;
                for (size_t j = 0; j < LOAD_FACTOR_UNIT; ++j) {
                    if (nullptr == kv_pool) {
                        h->insert(init_keys[LOAD_FACTOR_UNIT * i + j],
                                  init_value_lens[LOAD_FACTOR_UNIT * i + j],
                                  reinterpret_cast<char *>(values));
                    } else {
                        h->insert(init_keys[LOAD_FACTOR_UNIT * i + j],
                                  init_value_lens[LOAD_FACTOR_UNIT * i + j],
                                  reinterpret_cast<char *>(values), 0,
                                  (int *)(kv_pool[LOAD_FACTOR_UNIT * i + j]));
                    }
                }
                printf("%lf %lf\n", h->load_factor(), h->memory_usage());
            }
#ifdef MESHT
            fprintf(stderr, "TOTAL_MIGRATIONS %lu\n", h->total_migrations());
            fprintf(stderr, "MASK_GEN_AVG_NS %lf\n", h->mask_gen_avg_ns());
#endif
            fflush(stdout); // stdout is fully buffered when redirected to a file;
                             // std::abort() skips normal exit-time flushing, which
                             // silently dropped the last epoch's line without this.
            std::abort();
#endif

#ifdef SEPHT
            for (size_t i = start; i < end; ++i) {
                h->insert(init_keys[i], init_value_lens[i],
                    reinterpret_cast<char *>(values), tid, (int *)kv_pool[i]);
            }
#else
            for (size_t i = start; i < end; ++i) {
                h->insert(init_keys[i], init_value_lens[i],
                    reinterpret_cast<char *>(values), tid, nullptr);
            }
#endif
        };

#ifdef SEPHT
        void **kv_pool = (void **)malloc(LOAD_SIZE * sizeof(void *));
        for (size_t i = 0; i < LOAD_SIZE; ++i) {
            kv_pool[i] = h->pm_pool->allocate(sizeof(varlen_kv) +
                std::to_string(init_keys[i]).length() + 1 + init_value_lens[i], true);
        }
#endif /* SEPHT(ifdef) */

        fprintf(stderr, "[Cache Clearing and Environment Setup]\n");
        fprintf(stderr, "[Physical Core: %d]\t [Logical Core: %d]\n", PHYSICAL_CORE, PHYSICAL_CORE * HYPER_THREADING);
        fprintf(stderr, "[L2 Cache: %d MiB]\t [L3 Cache: %d MiB]\n", L2_CACHE, L3_CACHE);

#ifndef FAST_CLEAR_CACHE
        {
            std::vector<std::thread> initializers;
            size_t l2_cache = L2_CACHE / PHYSICAL_CORE + 1; /* It should be larger than the L2 cache */
            for (int i = 0; i < PHYSICAL_CORE; ++i) {
                initializers.emplace_back([&, i] {
                    SetAffinity(i);
                    clear_cache(l2_cache);
                });
            }
            for (auto &t : initializers) {
                t.join();
            }
        }

        {
            std::vector<std::thread> initializers;
            size_t l3_cache = L3_CACHE / HYPER_THREADING + 10; /* It should be larger than L3 cache */
            for (int i = 0; i < HYPER_THREADING; i++) {
                initializers.emplace_back([&, i] {
                    SetAffinity(i * (PHYSICAL_CORE / HYPER_THREADING));
                    clear_cache(l3_cache);
                });
            }
            for (auto &t : initializers) {
                t.join();
            }
        }
#else
        clear_cache();
#endif /* FAST CLEAR CACHE (ifndef) */

#ifdef PRELOAD
#ifdef SEPHT
        for (size_t i = 0; i < num_thread; ++i) {
            ths[i] = std::thread(insert, pre_part * i, pre_part, i, kv_pool);
        }
#else
        for (size_t i = 0; i < num_thread; ++i) {
            ths[i] = std::thread(insert, pre_part * i, pre_part, i, nullptr);
        }
#endif /* SEPHT(ifdef) */
        for (size_t i = 0; i < num_thread; ++i) {
            ths[i].join();
        }
#endif
        sw.start();

        size_t current_start = 0;
#ifdef SEPHT
        for (size_t i = 0; i < num_thread; ++i) {
            size_t my_size = part + (i < remainder ? 1 : 0);
            ths[i] = std::thread(insert, current_start, my_size, i, kv_pool);
            current_start += my_size;
        }
#else
        for (size_t i = 0; i < num_thread; ++i) {
            size_t my_size = part + (i < remainder ? 1 : 0);
            ths[i] = std::thread(insert, current_start, my_size, i, nullptr);
            current_start += my_size;
        }
#endif /* SEPHT(ifdef) */

        for (size_t i = 0; i < num_thread; ++i) {
            ths[i].join();
        }

        auto t = sw.elapsed<std::chrono::milliseconds>();
        fprintf(stderr, "Throughput: load, %f Mops/s\n",
            (LOAD_SIZE / 1000000.0) / (t / 1000.0));
    }

    /* Run Phase */
    part = RUN_SIZE / num_thread;
    remainder = RUN_SIZE % num_thread;
#ifdef REAL_TIME
    std::vector<std::vector<std::pair<uint64_t, uint64_t>>> rt_samples(num_thread);
    constexpr size_t RT_BIN_SIZE = 1;
#endif
#ifdef TIMELINE
    struct alignas(64) TLCounter { std::atomic<uint64_t> val{0}; };
    std::vector<TLCounter> tl_ops_done(num_thread);
    std::atomic<bool> tl_running{false};
    std::vector<std::pair<double, uint64_t>> tl_data;
    tl_data.reserve(200000);
    std::thread tl_sampler;
    std::chrono::high_resolution_clock::time_point tl_t0;
#endif
    Timer sw;
#ifdef LATENCY
    std::vector<size_t> latency_all;
    Mutex latency_mtx;
#endif

    std::function<void(size_t start, size_t len, int tid, void **kv_pool, ThreadMetrics *metric)> func;
    auto operate = [&](size_t start, size_t len, int tid, void **kv_pool, ThreadMetrics *metric) {
        SetAffinity(CpuSequenceRR(tid));
        struct sched_param sp = {};
        std::vector<size_t> latency;
        latency.reserve(len);
        auto end = start + len;
        Timer l;
        bool rf = false;

#ifdef REAL_TIME
        Timer rt_l;
        uint64_t rt_max = 0;
        size_t rt_bin_count = 0;
        size_t rt_op_count = 0;
        rt_samples[tid].reserve(len / RT_BIN_SIZE + 1);
#endif

        for (size_t i = start; i < end; ++i) {
#ifdef LATENCY
            l.start();
#endif
#ifdef REAL_TIME
            rt_l.start();
#endif
            if (ops[i] == OP_INSERT) {
#ifdef SEPHT
                rf = h->insert(keys[i], value_lens[i], reinterpret_cast<char *>(values),
                    tid, (int *)kv_pool[i], metric);
#else
                rf = h->insert(keys[i], value_lens[i], reinterpret_cast<char *>(values),
                    tid, nullptr, metric);
#endif
            } else if (ops[i] == OP_UPDATE) {
#ifdef SEPHT
                rf = h->update(keys[i], value_lens[i], reinterpret_cast<char *>(values),
                    tid, (int *)kv_pool[i]);
#else
                rf = h->update(keys[i], value_lens[i], reinterpret_cast<char *>(values),
                    tid, nullptr);
#endif
            } else if (ops[i] == OP_READ) {
                rf = h->find(keys[i]);
            } else if (ops[i] == OP_DELETE) {
                h->erase(keys[i], tid);
            }
#ifdef TIMELINE
            tl_ops_done[tid].val.fetch_add(1, std::memory_order_relaxed);
#endif
#ifdef REAL_TIME
            {
                uint64_t lat_ns = rt_l.elapsed<std::chrono::nanoseconds>();
                if (lat_ns > rt_max) rt_max = lat_ns;
                if (++rt_bin_count == RT_BIN_SIZE) {
                    rt_op_count += RT_BIN_SIZE;
                    rt_samples[tid].emplace_back(start + rt_op_count, rt_max);
                    rt_max = 0;
                    rt_bin_count = 0;
                }
            }
#endif
#ifdef LATENCY
            latency.push_back(l.elapsed<std::chrono::nanoseconds>());
#endif
        }
#ifdef LATENCY
        std::lock_guard<Mutex> lock(latency_mtx);
        latency_all.insert(latency_all.end(), latency.begin(), latency.end());
#endif
        h->wait();
    };

    fprintf(stderr, "Cache Clearing...\n");
#ifndef FAST_CLEAR_CACHE
    {
        std::vector<std::thread> initializers;
        size_t l2_cache = L2_CACHE / PHYSICAL_CORE + 1; /* It should be larger than the L2 cache */
        for (int i = 0; i < PHYSICAL_CORE; ++i) {
            initializers.emplace_back([&, i] {
                SetAffinity(i);
                clear_cache(l2_cache);
            });
        }
        for (auto &t : initializers) {
            t.join();
        }
    }

    {
        std::vector<std::thread> initializers;
        size_t l3_cache = L3_CACHE / HYPER_THREADING + 10; /* It should be larger than L3 cache */
        for (int i = 0; i < HYPER_THREADING; i++) {
            initializers.emplace_back([&, i] {
                SetAffinity(i * (PHYSICAL_CORE / HYPER_THREADING));
                clear_cache(l3_cache);
            });
        }
        for (auto &t : initializers) {
            t.join();
        }
    }
#else
    clear_cache();
#endif /* FAST CLEAR CACHE (ifndef) */

#ifdef BANDWIDTH
    PCM *pcm_inst = PCM::getInstance();
    const bool pcm_ok = (pcm_inst->programServerUncoreMemoryMetrics(PartialWrites) == PCM::Success);
    if (!pcm_ok) fprintf(stderr, "[BW] PCM uncore init failed (needs root)\n");
#endif

    func = operate;
    std::thread ths[num_thread];

#ifdef SEPHT
    void **run_kv_pool = (void **)malloc(RUN_SIZE * sizeof(void *));
    for (size_t i = 0; i < RUN_SIZE; ++i) {
        run_kv_pool[i] = h->pm_pool->allocate(sizeof(varlen_kv) +
            std::to_string(keys[i]).length() + 1 + value_lens[i], true);
    }
#endif
#ifdef BANDWIDTH
    SystemCounterState bw_sys_before;
    std::vector<ServerUncoreCounterState> bw_unc_before;
    if (pcm_ok) {
        bw_sys_before = getSystemCounterState();
        bw_unc_before.resize(pcm_inst->getNumSockets());
        for (uint32_t s = 0; s < pcm_inst->getNumSockets(); ++s)
            bw_unc_before[s] = pcm_inst->getServerUncoreCounterState(s);
    }
#endif
    sw.start();
#ifdef TIMELINE
    tl_t0 = std::chrono::high_resolution_clock::now();
    tl_running.store(true);
    tl_sampler = std::thread([&]() {
        while (tl_running.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            auto now = std::chrono::high_resolution_clock::now();
            double ms = std::chrono::duration<double, std::milli>(now - tl_t0).count();
            uint64_t total = 0;
            for (size_t i = 0; i < (size_t)num_thread; ++i)
                total += tl_ops_done[i].val.load(std::memory_order_relaxed);
            tl_data.emplace_back(ms, total);
        }
    });
#endif

    size_t current_start = 0;
#ifdef SEPHT
    for (size_t i = 0; i < num_thread; ++i) {
        size_t my_size = part + (i < remainder ? 1 : 0);
        ths[i] = std::thread(func, current_start, my_size, i, run_kv_pool, &metrics[i]);
        current_start += my_size;
    }
#else
#ifdef DEBUG
    part = RUN_SIZE / 1;
    for (size_t i = 0; i < 1; ++i) {
        ths[i] = std::thread(func, part * i, part, i, nullptr, &metrics[i]);
    }
#else
    for (size_t i = 0; i < num_thread; ++i) {
        size_t my_size = part + (i < remainder ? 1 : 0);
        ths[i] = std::thread(func, current_start, my_size, i, nullptr, &metrics[i]);
        current_start += my_size;
    }
#endif
#endif
#ifdef DEBUG
    for (size_t i = 0; i < 1; ++i) {
        ths[i].join();
    }
#else
    for (size_t i = 0; i < num_thread; ++i) {
        ths[i].join();
    }
#endif
#ifdef TIMELINE
    tl_running.store(false);
    tl_sampler.join();
#endif
#ifdef BANDWIDTH
    if (pcm_ok) {
        const double elapsed_s = sw.elapsed<std::chrono::milliseconds>() / 1000.0;
        SystemCounterState bw_sys_after = getSystemCounterState();
        std::vector<ServerUncoreCounterState> bw_unc_after(pcm_inst->getNumSockets());
        for (uint32_t s = 0; s < pcm_inst->getNumSockets(); ++s)
            bw_unc_after[s] = pcm_inst->getServerUncoreCounterState(s);

        const bool bhs = pcm_inst->nearMemoryMetricsAvailable();
        double cxl_read_mb = 0.0, cxl_write_mb = 0.0;
        for (uint32_t s = 0; s < pcm_inst->getNumSockets(); ++s) {
            for (uint32_t p = 0; p < (uint32_t)pcm_inst->getNumCXLPorts(s); ++p) {
                // RxC_MEM (reads) is at counter index 4 — try unconditionally
                cxl_read_mb += getCXLCMCounter(p, PCM::EventPosition::CXL_RxC_MEM,
                                               bw_unc_before[s], bw_unc_after[s]) * 64.0 / 1e6 / elapsed_s;
                if (bhs) {
                    // BHS (SPR+PMM): writes come from the DP path
                    cxl_write_mb += getCXLDPCounter(p, PCM::EventPosition::CXL_TxC_MEM,
                                                    bw_unc_before[s], bw_unc_after[s]) * 64.0 / 1e6 / elapsed_s;
                } else {
                    // non-BHS: writes via CM TxC with 0.5 scaling factor
                    cxl_write_mb += getCXLCMCounter(p, PCM::EventPosition::CXL_TxC_MEM,
                                                    bw_unc_before[s], bw_unc_after[s]) * 64.0 * 0.5 / 1e6 / elapsed_s;
                }
            }
        }
        printf("[BW] CXL .mem Read:  %.1f MB/s\n", cxl_read_mb);
        printf("[BW] CXL .mem Write: %.1f MB/s\n", cxl_write_mb);
    }
#endif
#ifdef REAL_TIME
    {
        std::vector<std::pair<uint64_t, uint64_t>> all_rt;
        for (auto &sv : rt_samples)
            all_rt.insert(all_rt.end(), sv.begin(), sv.end());
        std::sort(all_rt.begin(), all_rt.end());
        printf("op_count,latency_ns\n");
        for (auto &[cnt, lat] : all_rt)
            printf("%.6f,%lu\n", cnt / 1e6, lat);
    }
#else
#ifdef TIMELINE
    {
        printf("time_ms,throughput_mops\n");
        for (size_t i = 1; i < tl_data.size(); ++i) {
            double dt     = tl_data[i].first  - tl_data[i-1].first;
            uint64_t dops = tl_data[i].second - tl_data[i-1].second;
            if (dt > 0)
                printf("%.1f,%.3f\n", tl_data[i].first,
                       (double)dops / (dt * 1e-3) / 1e6);
        }
    }
#endif
    auto t = sw.elapsed<std::chrono::milliseconds>();

    fprintf(stderr, "Throughput: run, %f Mops/s\n",
            ((RUN_SIZE * 1.0) / 1000000) / (t / 1000.0));

    fprintf(stderr, "Average Latency (throughput-derived, single-thread only): %f nsec\n",
            (t * 1000000.0) / (RUN_SIZE * 1.0));

    fprintf(stderr, "Total elapsed (run phase, ms): %f\n", (double) t);

#ifdef LOAD_FACTOR
    h->load_factor();
    h->memory_usage();
#endif
#endif
#ifdef LATENCY
    sort(latency_all.begin(), latency_all.end());
    auto sz = latency_all.size();
    size_t avg = 0;
    for (size_t i = 0; i < sz; i++) {
        avg += latency_all[i];
    }
    avg /= sz;

    size_t step = 1000;
    if (step < 1) step = 1;

    for (size_t i = 0; i < sz; i += step) {
        double cdf = static_cast<double>(i + 1) / sz;
        printf("%zu %.6f\n", latency_all[i], cdf);
    }
    printf("%zu 1.000000\n", latency_all[sz - 1]);

    cerr << "Latency (per-op avg): " << avg << " ns\n"
         << "\t0 "       << latency_all[0]                     << "\n"
         << "\t25% "     << latency_all[size_t(0.25   * sz)]   << "\n"
         << "\t50% "     << latency_all[size_t(0.5    * sz)]   << "\n"
         << "\t75% "     << latency_all[size_t(0.75   * sz)]   << "\n"
         << "\t90% "     << latency_all[size_t(0.9    * sz)]   << "\n"
         << "\t99% "     << latency_all[size_t(0.99   * sz)]   << "\n"
         << "\t99.9% "   << latency_all[size_t(0.999  * sz)]   << "\n"
         << "\t99.99% "  << latency_all[size_t(0.9999 * sz)]   << "\n"
         << "\t99.999% " << latency_all[size_t(0.99999 * sz)]  << "\n"
         << "\t100% "    << latency_all[sz - 1]                << endl;
#endif
}

#ifndef QUEUE_LATENCY
int main(int argc, char **argv) {
    bool recovery = false;
    bool init_pool = false;
    fprintf(stderr, "workload: %s, threads: %s\n", argv[1], argv[2]);
    if (argv[3] != nullptr) { init_pool = true; }
    std::string workload = argv[1];
    workload_type wlt;
    std::string load_data = "";
    std::string run_data = "";
    if (workload.find("ycsb") != std::string::npos) {
        load_data = "YCSB/workloads/ycsb_load_workload";
        load_data += workload[workload.size() - 1];
        run_data = "YCSB/workloads/ycsb_run_workload";
        run_data += workload[workload.size() - 1];
        wlt = YCSB;
    } else if (workload.find("PiBench") != std::string::npos) {
        load_data = "PiBench/";
        load_data += workload;
        load_data += ".load";
        run_data = "PiBench/";
        run_data += workload;
        run_data += ".run";
        wlt = PiBench;
    } else if (workload.find("Synthetic") != std::string::npos) {
        load_data = "Synthetic/";
        load_data += workload;
        load_data += ".load";
        run_data = "Synthetic/";
        run_data += workload;
        run_data += ".run";
        wlt = Synthetic;
    } else if (workload.find("graph") != std::string::npos) {
        load_data = "Graph/";
        load_data += workload;
        load_data += ".load";
        std::cout << load_data << std::endl;
        run_data = "Graph/";
        run_data += workload;
        run_data += ".run";
        std::cout << run_data << std::endl;
        wlt = RealWorld;
    } else if (workload.find("Sequential") != std::string::npos) {
        load_data = "Sequential/";
        load_data += workload;
        load_data += ".load";
        std::cout << load_data << std::endl;
        run_data = "Sequential/";
        run_data += workload;
        run_data += ".run";
        std::cout << run_data << std::endl;
        wlt = Sequential;
    }

    int num_thread = atoi(argv[2]);
    ThreadMetrics *metrics = new ThreadMetrics[num_thread];
    hash_api *h;
    run_test(wlt, num_thread, load_data, run_data, h, workload, metrics);
    delete h;
    return 0;
}
#endif // !QUEUE_LATENCY

// ============================================================
// Queue-Latency Benchmark  (compiled only with -DQUEUE_LATENCY)
//
// Latency = done_tsc - arrive_tsc  (queueing delay + service time).
// ============================================================

#ifdef QUEUE_LATENCY

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <pthread.h>
#include <random>
#include <sched.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
#include <x86intrin.h>

// Calibrate RDTSC: returns nanoseconds per TSC tick.
// Measures over 20ms to reduce jitter.
static double calibrate_tsc_ns() {
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    uint64_t r0 = __rdtsc();
    usleep(20000);
    uint64_t r1 = __rdtsc();
    clock_gettime(CLOCK_MONOTONIC, &t1);

    double wall_ns =
        (double)(t1.tv_sec - t0.tv_sec) * 1e9 +
        (double)(t1.tv_nsec - t0.tv_nsec);

    return wall_ns / (double)(r1 - r0);
}

static inline void update_atomic_max(std::atomic<uint64_t> &a, uint64_t v) {
    uint64_t old = a.load(std::memory_order_relaxed);
    while (v > old &&
           !a.compare_exchange_weak(old, v,
                                    std::memory_order_relaxed,
                                    std::memory_order_relaxed)) {
    }
}

// ---- main --------------------------------------------------
int main(int argc, char **argv) {
    uint64_t num_requests  = 300'000'000;
    double   mean_iat_ns   = 28.0;
    size_t   queue_cap     = 0;      // kept only for CLI compatibility; unused
    uint64_t seed          = 42;
    int      num_workers   = 1;
    uint64_t preload_count = 0;
    uint64_t warmup_count  = 0;
    std::string arrival_mode = "poisson"; // "poisson" or "constant"
    uint64_t chunk_size = 200;            // reduce next_id.fetch_add contention
    double   read_ratio  = 0.0;           // fraction of requests that are reads [0, 1]

    for (int i = 1; i < argc; ++i) {
        std::string a(argv[i]);

        if ((a == "--num_requests" || a == "--num_ops") && i + 1 < argc) {
            num_requests = std::stoull(argv[++i]);
        } else if (a == "--mean_interarrival_ns" && i + 1 < argc) {
            mean_iat_ns = std::stod(argv[++i]);
        } else if (a == "--queue_capacity" && i + 1 < argc) {
            queue_cap = std::stoull(argv[++i]);
        } else if (a == "--seed" && i + 1 < argc) {
            seed = std::stoull(argv[++i]);
        } else if ((a == "--workers" || a == "-t") && i + 1 < argc) {
            num_workers = std::stoi(argv[++i]);
        } else if (a == "--preload" && i + 1 < argc) {
            preload_count = std::stoull(argv[++i]);
        } else if (a == "--warmup" && i + 1 < argc) {
            warmup_count = std::stoull(argv[++i]);
        } else if (a == "--arrival" && i + 1 < argc) {
            arrival_mode = std::string(argv[++i]);
        } else if (a == "--chunk" && i + 1 < argc) {
            chunk_size = std::stoull(argv[++i]);
        } else if (a == "--read_ratio" && i + 1 < argc) {
            read_ratio = std::stod(argv[++i]);
        }
    }

    if (arrival_mode != "poisson" && arrival_mode != "constant") {
        fprintf(stderr, "ERROR: --arrival must be either poisson or constant\n");
        return 1;
    }

    if (mean_iat_ns <= 0.0) {
        fprintf(stderr, "ERROR: --mean_interarrival_ns must be positive\n");
        return 1;
    }

    if (chunk_size < 1) {
        chunk_size = 1;
    }

    if (read_ratio < 0.0) read_ratio = 0.0;
    if (read_ratio > 1.0) read_ratio = 1.0;

    // Auto-calculate preload from read_ratio unless --preload was explicitly given.
    if (read_ratio > 0.0 && preload_count == 0) {
        preload_count = (uint64_t)(read_ratio * (double)num_requests);
    }

    int nproc = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (nproc < 2) {
        fprintf(stderr, "ERROR: need at least 2 online CPUs\n");
        return 1;
    }

    if (num_workers < 1) {
        num_workers = 1;
    }

    // Leave one logical CPU for the main thread if possible.
    if (num_workers >= nproc) {
        num_workers = nproc - 1;
    }

    fprintf(stderr, "num_requests=%lu\n",            num_requests);
    fprintf(stderr, "mean_interarrival_ns=%.1f\n",   mean_iat_ns);
    fprintf(stderr, "queue_capacity=%zu (unused)\n", queue_cap);
    fprintf(stderr, "seed=%lu\n",                    seed);
    fprintf(stderr, "num_workers=%d\n",              num_workers);
    fprintf(stderr, "arrival=%s\n",                  arrival_mode.c_str());
    fprintf(stderr, "chunk_size=%lu\n",              chunk_size);
    fprintf(stderr, "read_ratio=%.2f\n",             read_ratio);
    fprintf(stderr, "preload_count=%lu\n",           preload_count);

    // Suppress hash_api init messages from polluting latency output on stdout.
    hash_api *h = nullptr;
    {
        int saved_fd = dup(STDOUT_FILENO);
        dup2(STDERR_FILENO, STDOUT_FILENO);

        std::streambuf *saved_buf = std::cout.rdbuf(std::cerr.rdbuf());

#ifdef PEAT
        h = new hash_api(1);
#elif defined(SHARDT) || defined(RACET)
        h = new hash_api(num_workers);
#else
        h = new hash_api();
#endif

        std::cout.rdbuf(saved_buf);
        fflush(stdout);

        dup2(saved_fd, STDOUT_FILENO);
        close(saved_fd);
    }

    fprintf(stderr, "hash=%s\n", h->hash_name().c_str());
    fprintf(stderr, "warmup_count=%lu\n", warmup_count);

    // Generate all keys upfront.
    std::mt19937_64 krng(seed);
    const uint64_t total_keys = preload_count + warmup_count + num_requests;

    std::vector<uint64_t> all_keys(total_keys);
    for (auto &k : all_keys) {
        k = krng();
    }

    // SEPH: pre-allocate one varlen_kv slot per key.
    std::vector<void *> kv_pool;

#ifdef SEPHT
    {
        const size_t kv_entry_sz = sizeof(varlen_kv) + 22 + 8;

        fprintf(stderr, "preallocating kv_pool (%lu entries, %.1f GB)...\n",
                total_keys,
                (double)(total_keys * kv_entry_sz) / (1024.0 * 1024.0 * 1024.0));

        kv_pool.resize(total_keys);

        for (uint64_t i = 0; i < total_keys; ++i) {
            kv_pool[i] = h->pm_pool->allocate(kv_entry_sz, true);
        }

        fprintf(stderr, "kv_pool_ready\n");
    }
#endif

    static char vbuf[8] = {};

    if (preload_count > 0) {
        fprintf(stderr, "preloading (%lu inserts, %d threads)...\n",
                preload_count, num_workers);

        auto preload_start = std::chrono::steady_clock::now();

        std::vector<std::thread> pthreads;
        pthreads.reserve(num_workers);

        uint64_t per = preload_count / (uint64_t)num_workers;

        for (int w = 0; w < num_workers; ++w) {
            uint64_t pstart = (uint64_t)w * per;
            uint64_t pend   = (w == num_workers - 1)
                            ? preload_count
                            : pstart + per;

            pthreads.emplace_back([&, w, pstart, pend]() {
                cpu_set_t cs;
                CPU_ZERO(&cs);
                CPU_SET(CpuSequenceRR(w), &cs);
                pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);

                for (uint64_t i = pstart; i < pend; ++i) {
                    h->insert(all_keys[i], 8, vbuf, 0,
                              kv_pool.empty() ? nullptr : (int *)kv_pool[i]);
                }
            });
        }

        for (auto &t : pthreads) {
            t.join();
        }

        auto preload_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - preload_start).count();

        printf("preload_done  preload_ms=%ld  preload_Mops=%.2f\n",
                preload_ms,
                preload_ms > 0
                    ? preload_count / (preload_ms / 1000.0) / 1e6
                    : 0.0);
    }

    // Multi-threaded warmup: bring hash table to steady state before measuring.
    if (warmup_count > 0) {
        fprintf(stderr, "warming up (%lu inserts, %d threads)...\n",
                warmup_count, num_workers);

        auto warmup_start = std::chrono::steady_clock::now();

        std::vector<std::thread> wthreads;
        wthreads.reserve(num_workers);

        uint64_t base = preload_count;
        uint64_t per  = warmup_count / (uint64_t)num_workers;

        for (int w = 0; w < num_workers; ++w) {
            uint64_t wstart = base + (uint64_t)w * per;
            uint64_t wend   = (w == num_workers - 1)
                            ? base + warmup_count
                            : wstart + per;

            wthreads.emplace_back([&, w, wstart, wend]() {
                cpu_set_t cs;
                CPU_ZERO(&cs);
                CPU_SET(CpuSequenceRR(w), &cs);
                pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);

                for (uint64_t i = wstart; i < wend; ++i) {
                    h->insert(all_keys[i], 8, vbuf, 0,
                              kv_pool.empty() ? nullptr : (int *)kv_pool[i]);
                }
            });
        }

        for (auto &t : wthreads) {
            t.join();
        }

        auto warmup_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - warmup_start).count();

        fprintf(stderr, "warmup_done  warmup_ms=%ld  warmup_Mops=%.2f\n",
                warmup_ms,
                warmup_ms > 0
                    ? warmup_count / (warmup_ms / 1000.0) / 1e6
                    : 0.0);
    }

    uint64_t *bench_keys = all_keys.data() + preload_count + warmup_count;

    void **bench_kv_pool = kv_pool.empty()
                         ? nullptr
                         : kv_pool.data() + preload_count + warmup_count;

    double ns_per_tick  = calibrate_tsc_ns();
    double ticks_per_ns = 1.0 / ns_per_tick;

    fprintf(stderr, "tsc_ns_per_tick=%.4f  (%.3f GHz)\n",
            ns_per_tick, 1.0 / ns_per_tick);

    // ------------------------------------------------------------
    // Precompute logical arrival times.
    //
    // Important:
    // - No real-time producer exists in this version.
    // - Requests are logically considered to arrive at:
    //     bench_start_tsc + arrival_offset_tsc[id]
    // - Latency is:
    //     completion_tsc - logical_arrival_tsc
    // ------------------------------------------------------------
    fprintf(stderr, "precomputing_arrivals...\n");

    std::vector<uint64_t> arrival_offset_tsc(num_requests);

    if (arrival_mode == "constant") {
        const uint64_t iat_ticks =
            (uint64_t)((double)mean_iat_ns * ticks_per_ns);

        for (uint64_t i = 0; i < num_requests; ++i) {
            arrival_offset_tsc[i] = i * iat_ticks;
        }
    } else {
        std::mt19937_64 rng(seed ^ 0xCAFEBABEull);
        std::exponential_distribution<double> exp_dist(1.0 / mean_iat_ns);

        double cumulative_ns = 0.0;

        for (uint64_t i = 0; i < num_requests; ++i) {
            cumulative_ns += exp_dist(rng);
            arrival_offset_tsc[i] =
                (uint64_t)(cumulative_ns * ticks_per_ns);
        }
    }

    fprintf(stderr, "arrival_precompute_done\n");

    // Build op_type[]: 0 = INSERT, 1 = READ.
    // READ requests are scattered uniformly; they all read from the preloaded key pool.
    std::vector<uint8_t> op_type(num_requests, 0);
    if (read_ratio > 0.0 && preload_count > 0) {
        uint64_t num_reads = (uint64_t)(read_ratio * (double)num_requests);
        std::fill(op_type.begin(), op_type.begin() + num_reads, (uint8_t)1);
        std::mt19937_64 op_rng(seed ^ 0xDEADBEEFull);
        std::shuffle(op_type.begin(), op_type.end(), op_rng);
        fprintf(stderr, "num_reads=%lu  num_inserts=%lu\n",
                num_reads, num_requests - num_reads);
    }

    // Store latency directly by request id.
    // This avoids per-request push_back overhead and per-worker vector metadata updates.
    std::vector<int64_t> lats(num_requests);

    std::atomic<uint64_t> next_id(0);
    std::atomic<uint64_t> bench_start_tsc_a(0);

    std::atomic<uint64_t> worker_late_count_a(0);
    std::atomic<uint64_t> worker_late_max_ticks_a(0);

    std::vector<std::thread> workers;
    workers.reserve(num_workers);

    for (int w = 0; w < num_workers; ++w) {
        workers.emplace_back([&, w]() {
            cpu_set_t cs;
            CPU_ZERO(&cs);

            // Use CPUs [0, nproc-2] for workers and leave nproc-1 for main if possible.
            CPU_SET(w % (nproc - 1), &cs);
            pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);

            uint64_t bench_start_tsc = 0;

            while ((bench_start_tsc =
                        bench_start_tsc_a.load(std::memory_order_acquire)) == 0) {
                asm volatile("pause" ::: "memory");
            }

            uint64_t local_late_count = 0;
            uint64_t local_late_max_ticks = 0;

            for (;;) {
                uint64_t begin =
                    next_id.fetch_add(chunk_size, std::memory_order_relaxed);

                if (begin >= num_requests) {
                    break;
                }

                uint64_t end = std::min(begin + chunk_size, num_requests);

                for (uint64_t id = begin; id < end; ++id) {
                    uint64_t arrive_tsc =
                        bench_start_tsc + arrival_offset_tsc[id];

                    uint64_t now_tsc = __rdtsc();

                    if (now_tsc < arrive_tsc) {
                        while (__rdtsc() < arrive_tsc) {
                            asm volatile("pause" ::: "memory");
                        }
                    } else {
                        uint64_t late_ticks = now_tsc - arrive_tsc;

                        ++local_late_count;

                        if (late_ticks > local_late_max_ticks) {
                            local_late_max_ticks = late_ticks;
                        }
                    }

                    if (op_type[id]) {
                        // READ: cycle through preloaded keys (guaranteed to hit)
                        h->find(all_keys[id % preload_count]);
                    } else {
                        h->insert(bench_keys[id], 8, vbuf, 0,
                                  bench_kv_pool ? (int *)bench_kv_pool[id] : nullptr);
                    }

                    uint64_t done_tsc = __rdtsc();

                    int64_t lat_ns =
                        (int64_t)((double)(done_tsc - arrive_tsc) * ns_per_tick);

                    lats[id] = lat_ns;
                }
            }

            worker_late_count_a.fetch_add(local_late_count,
                                          std::memory_order_relaxed);

            update_atomic_max(worker_late_max_ticks_a, local_late_max_ticks);
        });
    }

    // Give worker threads time to start and set CPU affinity.
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // Pin main thread to the last CPU if possible.
    {
        cpu_set_t cs;
        CPU_ZERO(&cs);
        CPU_SET(nproc - 1, &cs);
        pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
    }

    const auto bench_start_tp = std::chrono::steady_clock::now();

    uint64_t bench_start_tsc = __rdtsc();
    bench_start_tsc_a.store(bench_start_tsc, std::memory_order_release);

    for (auto &t : workers) {
        t.join();
    }

    auto bench_elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - bench_start_tp).count();

    uint64_t worker_late_count = worker_late_count_a.load(std::memory_order_relaxed);
    uint64_t worker_late_max_ticks =
        worker_late_max_ticks_a.load(std::memory_order_relaxed);

    fprintf(stderr, "worker_late_count=%lu\n", worker_late_count);
    fprintf(stderr, "worker_late_max_ns=%.1f\n",
            (double)worker_late_max_ticks * ns_per_tick);

    fprintf(stderr, "bench_ms=%ld  bench_Mops=%.2f\n",
            bench_elapsed_ms,
            bench_elapsed_ms > 0
                ? num_requests / (bench_elapsed_ms / 1000.0) / 1e6
                : 0.0);

    fprintf(stderr, "benchmark_done\n");

    // Sort and output latencies for CDF plotting.
    // stdout must contain only sorted latency_ns values.
    std::sort(lats.begin(), lats.end());

    for (int64_t lat : lats) {
        printf("%ld\n", lat);
    }

    delete h;
    return 0;
}

#endif // QUEUE_LATENCY
