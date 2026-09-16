#pragma once

#include "alloc.h"
#include "hash.h"
#include "kv_trait.h"
#include "../SHARD/smart/cxl_backend.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <tuple>

namespace RACE_CXL {

using sds::CxlNode;

constexpr uint64_t SLOT_PER_BUCKET = 8;
constexpr uint64_t BUCKET_BITS = 6;
constexpr uint64_t BUCKET_PER_SEGMENT = 1 << (BUCKET_BITS);
constexpr uint64_t INIT_DEPTH = 4;
constexpr uint64_t MAX_DEPTH = 20;
constexpr uint64_t DIR_SIZE = (1 << MAX_DEPTH);

constexpr uint64_t kDirRegionSize = 32ull << 20;

struct Slice {
    uint64_t len;
    char *data;
};

struct Slot {
    uint8_t fp : 8;
    uint8_t len : 8;
    uint64_t offset : 48;
} __attribute__((aligned(1)));

struct KVBlock {
    uint64_t k_len;
    uint64_t v_len;
    char data[0];
};

template <typename Alloc>
requires Alloc_Trait<Alloc, uint64_t> KVBlock *InitKVBlock(Slice *key, Slice *value, Alloc *alloc)
{
    KVBlock *kv_block = (KVBlock *) alloc->alloc(2 * sizeof(uint64_t) + key->len + value->len);
    kv_block->k_len = key->len;
    kv_block->v_len = value->len;
    memcpy(kv_block->data, key->data, key->len);
    memcpy(kv_block->data + key->len, value->data, value->len);
    return kv_block;
}

struct Bucket {
    uint32_t local_depth;
    uint32_t suffix;
    Slot slots[SLOT_PER_BUCKET];
} __attribute__((aligned(1)));

struct Segment {
    struct Bucket buckets[BUCKET_PER_SEGMENT * 3];
} __attribute__((aligned(1)));

struct DirEntry {
    uint64_t split_lock;
    uintptr_t seg_ptr;
    uint64_t local_depth;
} __attribute__((aligned(1)));

struct Directory {
    uint64_t resize_lock;
    uint64_t global_depth;
    struct DirEntry segs[DIR_SIZE];
    uint64_t start_cnt;
} __attribute__((aligned(1)));

class Client {
  public:
    Client(CxlNode &node, uint64_t dir_base, uint64_t capacity, uint64_t num_threads, uint64_t thread_id);
    Client(const Client &) = delete;
    ~Client();

    static void Init(CxlNode &node, uint64_t dir_base);

    bool insert(Slice *key, Slice *value);
    bool search(Slice *key, Slice *value);
    bool update(Slice *key, Slice *value);
    bool remove(Slice *key);

    float Utilization();
    double Memory_Usage();

  private:
    void sync_dir();
    std::tuple<uintptr_t, uint64_t> search_impl(Slice *key, Slice *value);
    std::tuple<uintptr_t, uint64_t> search_on_resize(Slice *key, Slice *value);
    bool search_bucket(Slice *key, Slice *value, uintptr_t &slot_ptr, uint64_t &slot, Bucket *buc_data,
                        uintptr_t bucptr_1, uintptr_t bucptr_2, uint64_t pattern_1);

    bool FindLessBucket(Bucket *buc1, Bucket *buc2);
    uintptr_t FindEmptySlot(Bucket *buc, uint64_t buc_idx, uintptr_t buc_ptr);
    bool IsCorrectBucket(uint64_t segloc, Bucket *buc, uint64_t pattern);

    int Split(uint64_t seg_loc, uintptr_t seg_ptr, uint64_t local_depth, bool global_flag);

    int LockDir();
    void UnlockDir();
    int SetSlot(uint64_t buc_ptr, uint64_t slot);
    void MoveData(uint64_t old_seg_ptr, uint64_t new_seg_ptr, Segment *seg, Segment *new_seg);

    inline void *ptr(uint64_t offset) { return node_.translate(offset); }
    void cxl_read(uint64_t offset, void *local, size_t len) { memcpy(local, ptr(offset), len); }
    void cxl_write(uint64_t offset, const void *local, size_t len) { memcpy(ptr(offset), local, len); }
    bool cxl_cas(uint64_t offset, uint64_t *cmpval, uint64_t swapval) {
        return __atomic_compare_exchange_n((uint64_t *) ptr(offset), cmpval, swapval, false,
                                            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    bool cxl_cas_n(uint64_t offset, uint64_t cmpval, uint64_t swapval) {
        uint64_t expected = cmpval;
        return __atomic_compare_exchange_n((uint64_t *) ptr(offset), &expected, swapval, false,
                                            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    uint64_t cxl_fetch_add(uint64_t offset, uint64_t addval) {
        return __atomic_fetch_add((uint64_t *) ptr(offset), addval, __ATOMIC_SEQ_CST);
    }

    CxlNode &node_;
    uint64_t dir_base_;
    uint64_t capacity_;
    uint64_t num_threads_;
    uint64_t thread_id_;

    Alloc alloc;
    RAlloc ralloc;
    void *local_buf_{nullptr};

    Directory *dir;
};

} // namespace RACE_CXL
