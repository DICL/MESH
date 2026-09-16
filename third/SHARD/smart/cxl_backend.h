
#ifndef SDS_CXL_BACKEND_H
#define SDS_CXL_BACKEND_H

#include <cassert>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <atomic>
#include <vector>
#include <functional>
#include <numa.h>

#include "common.h"
#include "global_address.h"
#include "thread.h"

namespace sds {

namespace cxl_detail {
    constexpr int kNumSizeClasses = 12;
    constexpr size_t kSizeClass[kNumSizeClasses] = {
        8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384
    };
    static_assert(kSizeClass[kNumSizeClasses - 1] == kChunkSize, "");

    inline int size_class(size_t size) {
        for (int i = 0; i < kNumSizeClasses; ++i) {
            if (size <= kSizeClass[i]) return i;
        }
        assert(false && "size_class() called with size > kChunkSize");
        return kNumSizeClasses - 1;
    }
}

class CxlNode {
public:
    static const int kMaxRootEntries = 8;

    CxlNode(int numa_node, size_t capacity) : capacity_(capacity), chunk_bump_(0) {
        base_ = (char *) numa_alloc_onnode(capacity, numa_node);
        if (!base_) {
            SDS_PERROR("numa_alloc_onnode");
            exit(EXIT_FAILURE);
        }
        for (auto &e : root_entries_) e = 0;
    }

    ~CxlNode() {
        numa_free(base_, capacity_);
    }

    CxlNode(const CxlNode &) = delete;
    CxlNode &operator=(const CxlNode &) = delete;

    void *translate(uint64_t offset) const {
        assert(offset < capacity_);
        return base_ + offset;
    }

    void *alloc_chunk(size_t count) {
        return base_ + bump_chunks(count);
    }

    GlobalAddress rel_ptr(void *addr) const {
        return GlobalAddress(0, (uint64_t) ((char *) addr - base_));
    }

    void set_root_entry(uint8_t index, uint64_t value) {
        assert(index < kMaxRootEntries);
        root_entries_[index] = value;
    }

    uint64_t get_root_entry(uint8_t index) const {
        assert(index < kMaxRootEntries);
        return root_entries_[index];
    }

    uint64_t alloc(size_t size) {
        if (size >= kChunkSize) {
            uint64_t count = (size + kChunkSize - 1) / kChunkSize;
            return bump_chunks(count);
        }
        return alloc_class(GetThreadID(), cxl_detail::size_class(size));
    }

    void free(uint64_t offset, size_t size) {
        if (size >= kChunkSize) return;
        free_list_[GetThreadID()].sz[cxl_detail::size_class(size)].push_back(offset);
    }

private:
    uint64_t alloc_class(int tid, int sz_id) {
        auto &fl = free_list_[tid].sz[sz_id];
        if (!fl.empty()) {
            uint64_t off = fl.back();
            fl.pop_back();
            return off;
        }
        if (sz_id == cxl_detail::kNumSizeClasses - 1) {
            return bump_chunks(1);
        }
        uint64_t off = alloc_class(tid, sz_id + 1);
        fl.push_back(off + cxl_detail::kSizeClass[sz_id]);
        return off;
    }

    uint64_t bump_chunks(uint64_t count) {
        uint64_t bytes = count * kChunkSize;
        uint64_t off = chunk_bump_.fetch_add(bytes, std::memory_order_relaxed);
        assert(off + bytes <= capacity_);
        return off;
    }

private:
    char *base_;
    size_t capacity_;
    std::atomic<uint64_t> chunk_bump_;
    uint64_t root_entries_[kMaxRootEntries];

    struct FreeListArray { std::vector<uint64_t> sz[cxl_detail::kNumSizeClasses]; };
    FreeListArray free_list_[kMaxThreads];
};

class CxlRegistry {
public:
    static CxlRegistry &Get() {
        static CxlRegistry inst;
        return inst;
    }

    CxlNode &get_or_create(node_t node_id, int numa_node, size_t capacity) {
        CxlNode *n = table_[node_id].load(std::memory_order_acquire);
        if (n) return *n;
        std::lock_guard<std::mutex> lock(mutex_);
        n = table_[node_id].load(std::memory_order_relaxed);
        if (n) return *n;
        n = new CxlNode(numa_node, capacity);
        table_[node_id].store(n, std::memory_order_release);
        return *n;
    }

private:
    std::mutex mutex_;
    std::atomic<CxlNode *> table_[256] {};
};

class CxlInitiator {
public:
    enum class Option { None, PostRequest, Sync };

    CxlInitiator() {}
    ~CxlInitiator() {}
    CxlInitiator(const CxlInitiator &) = delete;
    CxlInitiator &operator=(const CxlInitiator &) = delete;

    int connect(node_t mem_node_id, int numa_node, size_t capacity) {
        CxlNode &n = CxlRegistry::Get().get_or_create(mem_node_id, numa_node, capacity);
        cached_[mem_node_id] = &n;
        return 0;
    }

    int disconnect(node_t) { return 0; }

    GlobalAddress alloc_memory(node_t mem_node_id, size_t size) {
        uint64_t off = node(mem_node_id).alloc(size);
        return GlobalAddress(mem_node_id, off);
    }

    int free_memory(GlobalAddress addr, size_t size) {
        node(addr.node).free(addr.offset, size);
        return 0;
    }

    void *alloc_cache(size_t size) {
        void *p = malloc(size);
        assert(p);
        memset(p, 0, size);
        return p;
    }

    int set_root_entry(node_t mem_node_id, uint8_t index, uint64_t value) {
        node(mem_node_id).set_root_entry(index, value);
        return 0;
    }

    int get_root_entry(node_t mem_node_id, uint8_t index, uint64_t &value) {
        value = node(mem_node_id).get_root_entry(index);
        return 0;
    }

    int read(const void *local, const GlobalAddress &remote, size_t length, Option = Option::None, int = 0) {
        memcpy(const_cast<void *>(local), node(remote.node).translate(remote.offset), length);
        return 0;
    }

    int write(const void *local, const GlobalAddress &remote, size_t length, Option = Option::None, int = 0) {
        memcpy(node(remote.node).translate(remote.offset), local, length);
        return 0;
    }

    int write_release(const void *local, const GlobalAddress &remote, size_t length) {
        assert(length == sizeof(uint64_t));
        uint64_t val;
        memcpy(&val, local, sizeof(uint64_t));
        __atomic_store_n((uint64_t *) node(remote.node).translate(remote.offset), val, __ATOMIC_RELEASE);
        return 0;
    }

    int read_acquire(void *local, const GlobalAddress &remote, size_t length) {
        assert(length == sizeof(uint64_t));
        uint64_t val = __atomic_load_n((uint64_t *) node(remote.node).translate(remote.offset), __ATOMIC_ACQUIRE);
        memcpy(local, &val, sizeof(uint64_t));
        return 0;
    }

    int fetch_and_add(const void *local, const GlobalAddress &remote, uint64_t add_val, Option = Option::None, int = 0) {
        uint64_t *addr = (uint64_t *) node(remote.node).translate(remote.offset);
        uint64_t old = __atomic_fetch_add(addr, add_val, __ATOMIC_SEQ_CST);
        memcpy(const_cast<void *>(local), &old, sizeof(uint64_t));
        return 0;
    }

    int compare_and_swap(const void *local, const GlobalAddress &remote, uint64_t compare_val, uint64_t swap_val, Option = Option::None, int = 0) {
        uint64_t *addr = (uint64_t *) node(remote.node).translate(remote.offset);
        uint64_t expected = compare_val;
        __atomic_compare_exchange_n(addr, &expected, swap_val, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        memcpy(const_cast<void *>(local), &expected, sizeof(uint64_t));
        return 0;
    }

    int sync() { return 0; }

    int post_request() { return 0; }

    std::function<void()> get_poll_task(int &running_tasks) {
        running_tasks = 0;
        return [] {};
    }

    void run_tasks() {}

private:
    CxlNode &node(node_t id) const {
        assert(cached_[id] && "connect() must be called before accessing this memory node");
        return *cached_[id];
    }

private:
    CxlNode *cached_[256] = {};
};

using Target = CxlNode;
using Initiator = CxlInitiator;

} // namespace sds

#endif //SDS_CXL_BACKEND_H
