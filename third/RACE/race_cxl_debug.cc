#include "race_cxl.h"
#include <cstdio>
#include <thread>
#include <vector>
#include <atomic>
#include <mutex>

using namespace RACE_CXL;

std::mutex print_mutex;

int main(int argc, char **argv)
{
    int numa_node = argc > 1 ? atoi(argv[1]) : 1;
    uint64_t capacity = 1ull << 30;
    int num_threads = argc > 2 ? atoi(argv[2]) : 4;
    uint64_t n_per_thread = 200000;

    CxlNode node(numa_node, capacity);
    Client::Init(node, 0);

    std::atomic<uint64_t> immediate_fail{0};
    std::atomic<uint64_t> later_fail{0};
    std::vector<std::thread> ths;
    for (int t = 0; t < num_threads; ++t)
    {
        ths.emplace_back([&, t]() {
            Client cli(node, 0, capacity, num_threads, t);
            uint64_t base = (uint64_t) t * n_per_thread;
            char vbuf[64];
            for (uint64_t i = 0; i < n_per_thread; ++i)
            {
                uint64_t k = base + i;
                uint64_t v = k * 7 + 1;
                Slice key{sizeof(k), (char *) &k};
                Slice val{sizeof(v), (char *) &v};
                cli.insert(&key, &val);

                Slice val2{0, vbuf};
                if (!cli.search(&key, &val2))
                {
                    immediate_fail.fetch_add(1);
                    std::lock_guard<std::mutex> lg(print_mutex);
                    fprintf(stderr, "[thread %d] IMMEDIATE miss for key=%lu at i=%lu\n", t, k, i);
                }
            }
            uint64_t found = 0;
            for (uint64_t i = 0; i < n_per_thread; ++i)
            {
                uint64_t k = base + i;
                Slice key{sizeof(k), (char *) &k};
                Slice val{0, vbuf};
                if (cli.search(&key, &val)) found++;
                else {
                    later_fail.fetch_add(1);
                    std::lock_guard<std::mutex> lg(print_mutex);
                    fprintf(stderr, "[thread %d] FINAL-PASS miss for key=%lu at i=%lu\n", t, k, i);
                }
            }
            fprintf(stderr, "[thread %d] done found=%lu/%lu\n", t, found, n_per_thread);
        });
    }
    for (auto &th : ths) th.join();

    fprintf(stderr, "immediate_fail=%lu later_fail=%lu\n", immediate_fail.load(), later_fail.load());
    return 0;
}
