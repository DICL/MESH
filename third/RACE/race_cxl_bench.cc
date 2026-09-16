#include "race_cxl.h"
#include <cstdio>
#include <thread>
#include <vector>
#include <atomic>
#include <chrono>

using namespace RACE_CXL;

int main(int argc, char **argv)
{
    int numa_node = argc > 1 ? atoi(argv[1]) : 1;
    int num_threads = argc > 2 ? atoi(argv[2]) : 4;
    uint64_t n_per_thread = argc > 3 ? strtoull(argv[3], nullptr, 10) : 1000000;
    uint64_t capacity = 1ull << 33;

    CxlNode node(numa_node, capacity);
    Client::Init(node, 0);

    std::atomic<int> ready{0};
    std::atomic<bool> go_insert{false}, go_search{false};
    std::atomic<uint64_t> mismatch{0};
    std::vector<std::thread> ths;
    std::chrono::steady_clock::time_point insert_start, insert_end, search_start, search_end;

    for (int t = 0; t < num_threads; ++t)
    {
        ths.emplace_back([&, t]() {
            Client cli(node, 0, capacity, num_threads, t);
            uint64_t base = (uint64_t) t * n_per_thread;

            ready.fetch_add(1);
            while (!go_insert.load(std::memory_order_acquire)) {}
            for (uint64_t i = 0; i < n_per_thread; ++i)
            {
                uint64_t k = base + i;
                uint64_t v = k * 7 + 1;
                Slice key{sizeof(k), (char *) &k};
                Slice val{sizeof(v), (char *) &v};
                cli.insert(&key, &val);
            }

            ready.fetch_add(1);
            while (!go_search.load(std::memory_order_acquire)) {}
            uint64_t found = 0, ok = 0;
            char vbuf[64];
            for (uint64_t i = 0; i < n_per_thread; ++i)
            {
                uint64_t k = base + i;
                uint64_t expect = k * 7 + 1;
                Slice key{sizeof(k), (char *) &k};
                Slice val{0, vbuf};
                if (cli.search(&key, &val))
                {
                    found++;
                    uint64_t got;
                    memcpy(&got, val.data, sizeof(got));
                    if (got == expect) ok++;
                }
            }
            if (found != n_per_thread || ok != n_per_thread)
            {
                mismatch.fetch_add(1);
                fprintf(stderr, "[thread %d] found=%lu/%lu correct=%lu\n", t, found, n_per_thread, ok);
            }
        });
    }

    while (ready.load() < num_threads) {}
    insert_start = std::chrono::steady_clock::now();
    go_insert.store(true, std::memory_order_release);
    while (ready.load() < 2 * num_threads) {}
    insert_end = std::chrono::steady_clock::now();

    search_start = std::chrono::steady_clock::now();
    go_search.store(true, std::memory_order_release);
    for (auto &th : ths) th.join();
    search_end = std::chrono::steady_clock::now();

    double insert_s = std::chrono::duration<double>(insert_end - insert_start).count();
    double search_s = std::chrono::duration<double>(search_end - search_start).count();
    uint64_t total_ops = n_per_thread * (uint64_t) num_threads;

    fprintf(stderr, "threads=%d n_per_thread=%lu total_ops=%lu\n", num_threads, n_per_thread, total_ops);
    fprintf(stderr, "Insert: %.3fs  %.4f Mops/s\n", insert_s, total_ops / insert_s / 1e6);
    fprintf(stderr, "Search: %.3fs  %.4f Mops/s\n", search_s, total_ops / search_s / 1e6);
    fprintf(stderr, "mismatch=%lu\n", mismatch.load());
    return 0;
}
