#include "race_cxl.h"
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <unordered_set>

namespace RACE_CXL {

inline uint64_t fp(uint64_t pattern) { return ((uint64_t) ((pattern) >> 32) & ((1 << 8) - 1)); }
inline uint64_t get_seg_loc(uint64_t pattern, uint64_t global_depth) { return ((pattern) & ((1 << global_depth) - 1)); }
inline uint64_t get_buc_loc(uint64_t pattern) { return (pattern >> (8 * sizeof(uint64_t) - BUCKET_BITS - 1)); }
inline uint64_t get_buc_off(uint64_t buc_idx) { return (((buc_idx / 2) * 3 + (buc_idx % 2)) * sizeof(struct Bucket)); }
inline Bucket *get_main_buc(uint64_t buc_idx, Bucket *buc) { return ((buc_idx % 2 == 0) ? (buc) : (buc + 1)); }
inline Bucket *get_over_buc(uint64_t buc_idx, Bucket *buc) { return ((buc_idx % 2 == 0) ? (buc + 1) : (buc)); }
inline uint64_t get_main_ptr(uint64_t buc_idx, uint64_t buc_ptr) { return ((buc_idx % 2 == 0) ? (buc_ptr) : (buc_ptr + sizeof(struct Bucket))); }
inline uint64_t get_over_ptr(uint64_t buc_idx, uint64_t buc_ptr) { return ((buc_idx % 2 == 0) ? (buc_ptr + sizeof(struct Bucket)) : (buc_ptr)); }
inline bool check_suffix(uint64_t suffix, uint64_t seg_loc, uint64_t local_depth)
{ return ((suffix & ((1 << local_depth) - 1)) ^ (seg_loc & ((1 << local_depth) - 1))); }

void Client::Init(CxlNode &node, uint64_t dir_base)
{
    Directory *dir_local = (Directory *) malloc(sizeof(Directory));
    memset(dir_local, 0, sizeof(Directory));
    dir_local->global_depth = INIT_DEPTH;
    dir_local->resize_lock = 0;

    uint64_t dir_size = 1ull << INIT_DEPTH;
    uint64_t next_off = dir_base + sizeof(Directory);
    Segment *seg_local = (Segment *) malloc(sizeof(Segment));
    for (uint64_t i = 0; i < dir_size; i++)
    {
        memset(seg_local, 0, sizeof(Segment));
        for (uint64_t j = 0; j < BUCKET_PER_SEGMENT * 3; j++)
        {
            seg_local->buckets[j].local_depth = INIT_DEPTH;
            seg_local->buckets[j].suffix = i;
        }
        memcpy(node.translate(next_off), seg_local, sizeof(Segment));
        dir_local->segs[i].seg_ptr = next_off;
        dir_local->segs[i].local_depth = INIT_DEPTH;
        next_off += sizeof(Segment);
    }
    memcpy(node.translate(dir_base), dir_local, sizeof(Directory));
    free(seg_local);
    free(dir_local);
}

Client::Client(CxlNode &node, uint64_t dir_base, uint64_t capacity, uint64_t num_threads, uint64_t thread_id)
    : node_(node), dir_base_(dir_base), capacity_(capacity), num_threads_(num_threads), thread_id_(thread_id)
{
    constexpr size_t kLocalScratchSize = 40ul << 20;
    local_buf_ = malloc(kLocalScratchSize);
    assert(local_buf_);
    alloc.Set((char *) local_buf_, kLocalScratchSize);

    assert(capacity_ > kDirRegionSize);
    uint64_t slice_size = (capacity_ - kDirRegionSize) / num_threads_;
    uint64_t slice_top = kDirRegionSize + slice_size * (thread_id_ + 1);
    ralloc.SetRemote(slice_top, slice_size, 0, capacity_);

    dir = (Directory *) alloc.alloc(sizeof(Directory));
    memset(dir, 0, sizeof(Directory));
    sync_dir();
}

Client::~Client() { free(local_buf_); }

void Client::sync_dir()
{
#ifdef RACE_DEBUG_SYNC
    static thread_local uint64_t __sync_calls = 0;
    ++__sync_calls;
    if (__sync_calls % 10000 == 1)
        fprintf(stderr, "[sync_dir] call#%lu global_depth=%lu dirsize_bytes=%lu\n",
                __sync_calls, dir->global_depth, (1ul << dir->global_depth) * sizeof(DirEntry));
#endif
    cxl_read(dir_base_ + sizeof(uint64_t), &dir->global_depth, sizeof(uint64_t));
    cxl_read(dir_base_ + sizeof(uint64_t) * 2, dir->segs, (1 << dir->global_depth) * sizeof(DirEntry));
    std::atomic_thread_fence(std::memory_order_acquire);
}

bool Client::FindLessBucket(Bucket *buc1, Bucket *buc2)
{
    int buc1_tot = 0;
    int buc2_tot = 0;
    Bucket *tmp_1 = buc1, *tmp_2 = buc2;
    for (int round = 0; round < 2; round++)
    {
        for (uint64_t i = 0; i < SLOT_PER_BUCKET; i++)
        {
            if (*(uint64_t *) &tmp_1->slots[i]) buc1_tot++;
            if (*(uint64_t *) &tmp_2->slots[i]) buc2_tot++;
        }
        tmp_1++;
        tmp_2++;
    }
    return buc1_tot < buc2_tot;
}

uintptr_t Client::FindEmptySlot(Bucket *buc, uint64_t buc_idx, uintptr_t buc_ptr)
{
    Bucket *main_buc = get_main_buc(buc_idx, buc);
    Bucket *over_buc = get_over_buc(buc_idx, buc);
    uint64_t main_buc_ptr = get_main_ptr(buc_idx, buc_ptr);
    uint64_t over_buc_ptr = get_over_ptr(buc_idx, buc_ptr);
    for (uint64_t i = 0; i < SLOT_PER_BUCKET; i++)
        if (*(uint64_t *) (&main_buc->slots[i]) == 0)
            return main_buc_ptr + sizeof(uint64_t) * (i + 1);
    for (uint64_t i = 0; i < SLOT_PER_BUCKET; i++)
        if (*(uint64_t *) (&over_buc->slots[i]) == 0)
            return over_buc_ptr + sizeof(uint64_t) * (i + 1);
    return 0ul;
}

bool Client::IsCorrectBucket(uint64_t segloc, Bucket *buc, uint64_t pattern)
{
    if (buc->local_depth != dir->segs[segloc].local_depth)
    {
        uint64_t suffix = get_seg_loc(pattern, buc->local_depth);
        if (buc->suffix != suffix) return false;
    }
    return true;
}

bool Client::insert(Slice *key, Slice *value)
{
#ifdef RACE_DEBUG_SYNC
    static thread_local uint64_t __insert_calls = 0;
    static thread_local std::chrono::steady_clock::time_point __t0;
    if (__insert_calls == 0) __t0 = std::chrono::steady_clock::now();
    ++__insert_calls;
    if (__insert_calls % 1000000 == 1) {
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - __t0).count();
        fprintf(stderr, "[insert] call#%lu elapsed=%.2fs global_depth=%lu\n",
                __insert_calls, secs, dir->global_depth);
    }
#endif
    alloc.ReSet(sizeof(Directory));
    uint64_t pattern_1, pattern_2;
    auto pattern = hash(key->data, key->len);
    pattern_1 = (uint64_t) pattern;
    pattern_2 = (uint64_t) (pattern >> 64);
    KVBlock *kv_block = InitKVBlock(key, value, &alloc);
    uint64_t kvblock_len = key->len + value->len + sizeof(uint64_t) * 2;
    uint64_t kvblock_ptr = ralloc.alloc(kvblock_len);
    cxl_write(kvblock_ptr, kv_block, kvblock_len);

    uint64_t retry_cnt = 0;
Retry:
    alloc.ReSet(sizeof(Directory) + kvblock_len);
    retry_cnt++;
    uint64_t segloc = get_seg_loc(pattern_1, dir->global_depth);
    uintptr_t segptr = dir->segs[segloc].seg_ptr;

    uint64_t bucidx_1 = get_buc_loc(pattern_1);
    uint64_t bucidx_2 = get_buc_loc(pattern_2);
    uintptr_t bucptr_1 = segptr + get_buc_off(bucidx_1);
    uintptr_t bucptr_2 = segptr + get_buc_off(bucidx_2);

    Bucket *buc_data = (Bucket *) alloc.alloc(4ul * sizeof(Bucket));
    cxl_read(bucptr_1, buc_data, 2 * sizeof(Bucket));
    cxl_read(bucptr_2, buc_data + 2, 2 * sizeof(Bucket));

    if (dir->segs[segloc].local_depth != buc_data->local_depth ||
        dir->segs[segloc].local_depth != (buc_data + 2)->local_depth)
    {
#ifdef RACE_DEBUG_SYNC
        static thread_local uint64_t __mismatch_cnt = 0;
        ++__mismatch_cnt;
        if (__mismatch_cnt % 10000 == 1)
            fprintf(stderr, "[mismatch] cnt#%lu segloc=%lu dir_depth=%lu buc0_depth=%u buc2_depth=%u retry_cnt=%lu\n",
                    __mismatch_cnt, segloc, dir->segs[segloc].local_depth, buc_data->local_depth, (buc_data+2)->local_depth, retry_cnt);
#endif
        sync_dir();
        goto Retry;
    }

    {
        bool buc_flag = FindLessBucket(buc_data, buc_data + 2);
        uint64_t buc_idx = buc_flag ? bucidx_1 : bucidx_2;
        Bucket *buc = buc_flag ? buc_data : buc_data + 2;
        uintptr_t buc_ptr = buc_flag ? bucptr_1 : bucptr_2;
        uintptr_t slot_ptr = FindEmptySlot(buc, buc_idx, buc_ptr);

        if (slot_ptr == 0ul)
        {
#ifdef RACE_DEBUG_SYNC
            static thread_local uint64_t __split_calls = 0;
            ++__split_calls;
            int __split_rc = Split(segloc, segptr, buc->local_depth, buc->local_depth == dir->global_depth);
            if (__split_calls % 1000 == 1)
                fprintf(stderr, "[split] call#%lu segloc=%lu local_depth=%u global_depth=%lu rc=%d\n",
                        __split_calls, segloc, buc->local_depth, dir->global_depth, __split_rc);
#else
            Split(segloc, segptr, buc->local_depth, buc->local_depth == dir->global_depth);
#endif
            goto Retry;
        }

        Slot *tmp = (Slot *) alloc.alloc(sizeof(Slot));
        tmp->fp = fp(pattern_1);
        tmp->len = kvblock_len;
        tmp->offset = ralloc.offset(kvblock_ptr);
        if (!cxl_cas_n(slot_ptr, 0, *(uint64_t *) tmp))
            goto Retry;

#ifdef RACE_DEDUP
        cxl_read(bucptr_1, buc_data, 2 * sizeof(Bucket));
        cxl_read(bucptr_2, buc_data + 2, 2 * sizeof(Bucket));

        for (uint64_t round = 0; round < 4; round++)
        {
            Bucket *rbuc = buc_data + round;
            uintptr_t rbuc_ptr = (round / 2 ? bucptr_2 : bucptr_1) + (round % 2 ? sizeof(Bucket) : 0);
            for (uint64_t i = 0; i < SLOT_PER_BUCKET; i++)
            {
                if (rbuc->slots[i].fp == tmp->fp && rbuc->slots[i].len == tmp->len && rbuc->slots[i].offset != tmp->offset)
                {
                    char *tmp_key = (char *) alloc.alloc(rbuc->slots[i].len);
                    cxl_read(ralloc.ptr(rbuc->slots[i].offset), tmp_key, rbuc->slots[i].len);
                    if (memcmp(key->data, tmp_key + sizeof(uint64_t) * 2, key->len) == 0)
                        cxl_cas_n(rbuc_ptr + sizeof(uint64_t) * (i + 1), *(uint64_t *) tmp, 0);
                }
            }
        }

        Bucket *fbuc = buc_flag ? buc_data : buc_data + 2;
        if (IsCorrectBucket(segloc, fbuc, pattern_1) == false)
        {
            cxl_cas_n(slot_ptr, *(uint64_t *) tmp, 0);
            sync_dir();
            goto Retry;
        }
#else
        Bucket fbuc_hdr;
        memset(&fbuc_hdr, 0, sizeof(fbuc_hdr));
        cxl_read(buc_ptr, &fbuc_hdr, sizeof(uint32_t) * 2);
        if (IsCorrectBucket(segloc, &fbuc_hdr, pattern_1) == false)
        {
            cxl_cas_n(slot_ptr, *(uint64_t *) tmp, 0);
            sync_dir();
            goto Retry;
        }
#endif
    }

    return true;
}

int Client::Split(uint64_t seg_loc, uintptr_t seg_ptr, uint64_t local_depth, bool global_flag)
{
    if (local_depth == MAX_DEPTH)
    {
        fprintf(stderr, "RACE_CXL: Exceed MAX_DEPTH\n");
        exit(-1);
    }
    if (LockDir())
    {
        sync_dir();
        return 1;
    }

    uint64_t *remote_depth = (uint64_t *) alloc.alloc(sizeof(uint64_t));
    cxl_read(dir_base_ + sizeof(uint64_t), remote_depth, sizeof(uint64_t));
    if (*remote_depth != dir->global_depth)
    {
        UnlockDir();
        sync_dir();
        return 1;
    }

    DirEntry *remote_entry = (DirEntry *) alloc.alloc(sizeof(DirEntry));
    cxl_read(dir_base_ + 2 * sizeof(uint64_t) + seg_loc * sizeof(DirEntry), remote_entry, sizeof(DirEntry));
    if (remote_entry->local_depth != dir->segs[seg_loc].local_depth)
    {
        UnlockDir();
        sync_dir();
        return 1;
    }
    if (remote_entry->split_lock == 1)
    {
        UnlockDir();
        sync_dir();
        return 1;
    }

    Segment *new_seg = (Segment *) alloc.alloc(sizeof(Segment));
    memset(new_seg, 0, sizeof(Segment));
    uint64_t new_seg_ptr = ralloc.alloc(sizeof(Segment), true);
    uint64_t first_seg_loc = seg_loc & ((1ull << local_depth) - 1);
    uint64_t new_seg_loc = first_seg_loc | (1ull << local_depth);
    for (uint64_t i = 0; i < BUCKET_PER_SEGMENT * 3; i++)
    {
        new_seg->buckets[i].local_depth = local_depth + 1;
        new_seg->buckets[i].suffix = new_seg_loc;
    }
    cxl_write(new_seg_ptr, new_seg, sizeof(Segment));

    std::atomic_thread_fence(std::memory_order_release);

    sync_dir();
    if (global_flag)
    {
        dir->segs[seg_loc].split_lock = 1;
        dir->segs[seg_loc].local_depth = local_depth + 1;
        cxl_write(dir_base_ + 2 * sizeof(uint64_t) + seg_loc * sizeof(DirEntry), &dir->segs[seg_loc], sizeof(DirEntry));

        uint64_t dir_size = 1 << dir->global_depth;
        memcpy(dir->segs + dir_size, dir->segs, dir_size * sizeof(DirEntry));
        dir->segs[new_seg_loc].local_depth = local_depth + 1;
        dir->segs[new_seg_loc].split_lock = 1;
        dir->segs[new_seg_loc].seg_ptr = new_seg_ptr;
        cxl_write(dir_base_ + 2 * sizeof(uint64_t) + dir_size * sizeof(DirEntry), dir->segs + dir_size, dir_size * sizeof(DirEntry));

        dir->global_depth++;
        cxl_write(dir_base_ + sizeof(uint64_t), &dir->global_depth, sizeof(uint64_t));
    }
    else
    {
        uint64_t stride = (1llu) << (dir->global_depth - local_depth);
        for (uint64_t i = 0; i < stride; i++)
        {
            uint64_t cur_seg_loc = (i << local_depth) | first_seg_loc;
            if (i & 1) dir->segs[cur_seg_loc].seg_ptr = new_seg_ptr;
            else dir->segs[cur_seg_loc].seg_ptr = seg_ptr;
            dir->segs[cur_seg_loc].local_depth = local_depth + 1;
            dir->segs[cur_seg_loc].split_lock = 1;
            cxl_write(dir_base_ + 2 * sizeof(uint64_t) + cur_seg_loc * sizeof(DirEntry), dir->segs + cur_seg_loc, sizeof(DirEntry));
        }
    }
    UnlockDir();

    Segment *old_seg = (Segment *) alloc.alloc(sizeof(Segment));
    MoveData(seg_ptr, new_seg_ptr, old_seg, new_seg);

    while (LockDir()) {}

    if (global_flag)
    {
        dir->segs[seg_loc].split_lock = 0;
        cxl_write(dir_base_ + 2 * sizeof(uint64_t) + seg_loc * sizeof(DirEntry), &(dir->segs[seg_loc].split_lock), sizeof(uint64_t));
        dir->segs[new_seg_loc].split_lock = 0;
        cxl_write(dir_base_ + 2 * sizeof(uint64_t) + new_seg_loc * sizeof(DirEntry), &(dir->segs[new_seg_loc].split_lock), sizeof(uint64_t));
    }
    else
    {
        uint64_t stride = (1llu) << (dir->global_depth - local_depth + 2);
        for (uint64_t i = 0; i < stride; i++)
        {
            uint64_t cur_seg_loc = (i << local_depth) | first_seg_loc;
            dir->segs[cur_seg_loc].split_lock = 0;
            cxl_write(dir_base_ + 2 * sizeof(uint64_t) + cur_seg_loc * sizeof(DirEntry), &(dir->segs[cur_seg_loc].split_lock), sizeof(uint64_t));
        }
    }
    UnlockDir();

    return 0;
}

void Client::MoveData(uint64_t old_seg_ptr, uint64_t new_seg_ptr, Segment *seg, Segment *new_seg)
{
    for (uint64_t i = 0; i < BUCKET_PER_SEGMENT * 3; i++)
    {
        uint64_t buc_ptr = old_seg_ptr + i * sizeof(Bucket);
        Bucket *cur_buc = &seg->buckets[i];
        cxl_read(buc_ptr, cur_buc, sizeof(Bucket));

        cur_buc->local_depth = new_seg->buckets[0].local_depth;
        cxl_write(buc_ptr, cur_buc, sizeof(uint64_t));

        for (uint64_t slot_idx = 0; slot_idx < SLOT_PER_BUCKET; slot_idx++)
        {
            if (*(uint64_t *) (&cur_buc->slots[slot_idx]) == 0) continue;
            KVBlock *kv_block = (KVBlock *) alloc.alloc(cur_buc->slots[slot_idx].len);
            cxl_read(ralloc.ptr(cur_buc->slots[slot_idx].offset), kv_block, cur_buc->slots[slot_idx].len);

            auto pattern = hash(kv_block->data, kv_block->k_len);
            uint64_t pattern_1 = (uint64_t) pattern;
            uint64_t pattern_2 = (uint64_t) (pattern >> 64);
            uint64_t suffix = get_seg_loc(pattern_1, dir->global_depth);
            if (check_suffix(suffix, new_seg->buckets[0].suffix, new_seg->buckets[0].local_depth) == 0)
            {
                uint64_t bucidx_1 = get_buc_loc(pattern_1);
                uint64_t bucptr_1 = new_seg_ptr + get_buc_off(bucidx_1);
                uint64_t main_buc_ptr1 = get_main_ptr(bucidx_1, bucptr_1);
                uint64_t over_buc_ptr1 = get_over_ptr(bucidx_1, bucptr_1);
                uint64_t bucidx_2 = get_buc_loc(pattern_2);
                uint64_t bucptr_2 = new_seg_ptr + get_buc_off(bucidx_2);
                uint64_t main_buc_ptr2 = get_main_ptr(bucidx_2, bucptr_2);
                uint64_t over_buc_ptr2 = get_over_ptr(bucidx_2, bucptr_2);

                if (SetSlot(main_buc_ptr1, *(uint64_t *) (&cur_buc->slots[slot_idx])) &&
                    SetSlot(over_buc_ptr1, *(uint64_t *) (&cur_buc->slots[slot_idx])) &&
                    SetSlot(main_buc_ptr2, *(uint64_t *) (&cur_buc->slots[slot_idx])) &&
                    SetSlot(over_buc_ptr2, *(uint64_t *) (&cur_buc->slots[slot_idx])))
                {
                    continue;
                }

                uint64_t old_slot = *(uint64_t *) (&cur_buc->slots[slot_idx]);
                cxl_cas(buc_ptr + sizeof(uint64_t) * (slot_idx + 1), &old_slot, 0);
            }
        }
    }
}

int Client::SetSlot(uint64_t buc_ptr, uint64_t slot)
{
    uint64_t slot_idx = 0;
    while (slot_idx < SLOT_PER_BUCKET)
    {
        if (cxl_cas_n(buc_ptr + sizeof(uint64_t) * (slot_idx + 1), 0, slot)) return 0;
        slot_idx++;
    }
    return 1;
}

int Client::LockDir()
{
    if (cxl_cas_n(dir_base_, 0, 1)) return 0;
    return 1;
}

void Client::UnlockDir()
{
    cxl_cas_n(dir_base_, 1, 0);
}

bool Client::search_bucket(Slice *key, Slice *value, uintptr_t &slot_ptr, uint64_t &slot, Bucket *buc_data,
                           uintptr_t bucptr_1, uintptr_t bucptr_2, uint64_t pattern_1)
{
    for (uint64_t round = 0; round < 4; round++)
    {
        Bucket *buc = buc_data + round;
        uintptr_t buc_ptr = (round / 2 ? bucptr_2 : bucptr_1) + (round % 2 ? sizeof(Bucket) : 0);
        for (uint64_t i = 0; i < SLOT_PER_BUCKET; i++)
        {
            if (*(uint64_t *) (&buc->slots[i]) && buc->slots[i].fp == fp(pattern_1))
            {
                KVBlock *kv_block = (KVBlock *) alloc.alloc(buc->slots[i].len);
                cxl_read(ralloc.ptr(buc->slots[i].offset), kv_block, buc->slots[i].len);
                if (memcmp(key->data, kv_block->data, key->len) == 0)
                {
                    slot_ptr = buc_ptr + sizeof(uint64_t) + sizeof(Slot) * i;
                    slot = *(uint64_t *) &(buc->slots[i]);
                    value->len = kv_block->v_len;
                    memcpy(value->data, kv_block->data + kv_block->k_len, value->len);
                    return true;
                }
            }
        }
    }
    return false;
}

std::tuple<uintptr_t, uint64_t> Client::search_impl(Slice *key, Slice *value)
{
    alloc.ReSet(sizeof(Directory));
    uint64_t pattern_1, pattern_2;
    auto pattern = hash(key->data, key->len);
    pattern_1 = (uint64_t) pattern;
    pattern_2 = (uint64_t) (pattern >> 64);
    uint64_t segloc = get_seg_loc(pattern_1, dir->global_depth);
    uintptr_t segptr = dir->segs[segloc].seg_ptr;

    if (dir->segs[segloc].split_lock == 1)
        return search_on_resize(key, value);

    uint64_t bucidx_1 = get_buc_loc(pattern_1);
    uint64_t bucidx_2 = get_buc_loc(pattern_2);
    uintptr_t bucptr_1 = segptr + get_buc_off(bucidx_1);
    uintptr_t bucptr_2 = segptr + get_buc_off(bucidx_2);
    Bucket *buc_data = (Bucket *) alloc.alloc(4ul * sizeof(Bucket));
    cxl_read(bucptr_1, buc_data, 2 * sizeof(Bucket));
    cxl_read(bucptr_2, buc_data + 2, 2 * sizeof(Bucket));
    if (IsCorrectBucket(segloc, buc_data, pattern_1) == false ||
        IsCorrectBucket(segloc, buc_data + 2, pattern_2) == false)
        return search_on_resize(key, value);

    uintptr_t slot_ptr;
    uint64_t slot;
    if (search_bucket(key, value, slot_ptr, slot, buc_data, bucptr_1, bucptr_2, pattern_1))
        return std::make_tuple(slot_ptr, slot);
    return std::make_tuple(0ull, 0);
}

bool Client::search(Slice *key, Slice *value)
{
    auto [slot_ptr, slot] = search_impl(key, value);
    (void) slot;
    return slot_ptr != 0ull;
}

std::tuple<uintptr_t, uint64_t> Client::search_on_resize(Slice *key, Slice *value)
{
    uintptr_t slot_ptr;
    uint64_t slot;
Retry:
    alloc.ReSet(sizeof(Directory));
    sync_dir();
    uint64_t pattern_1, pattern_2;
    auto pattern = hash(key->data, key->len);
    pattern_1 = (uint64_t) pattern;
    pattern_2 = (uint64_t) (pattern >> 64);
    uint64_t segloc = get_seg_loc(pattern_1, dir->global_depth);
    uintptr_t segptr = dir->segs[segloc].seg_ptr;

    uint64_t bucidx_1 = get_buc_loc(pattern_1);
    uint64_t bucidx_2 = get_buc_loc(pattern_2);
    uintptr_t bucptr_1 = segptr + get_buc_off(bucidx_1);
    uintptr_t bucptr_2 = segptr + get_buc_off(bucidx_2);
    Bucket *buc_data = (Bucket *) alloc.alloc(4ul * sizeof(Bucket));
    cxl_read(bucptr_1, buc_data, 2 * sizeof(Bucket));
    cxl_read(bucptr_2, buc_data + 2, 2 * sizeof(Bucket));

    if (search_bucket(key, value, slot_ptr, slot, buc_data, bucptr_1, bucptr_2, pattern_1))
        return std::make_tuple(slot_ptr, slot);

    if (IsCorrectBucket(segloc, buc_data, pattern_1) == false ||
        IsCorrectBucket(segloc, buc_data + 2, pattern_2) == false)
        goto Retry;

    uint64_t first_bit = segloc & (1 << buc_data->local_depth);
    if (dir->segs[segloc].split_lock == 1 && first_bit)
    {
        uintptr_t old_segptr = dir->segs[segloc].seg_ptr;
        uintptr_t old_bucptr_1 = old_segptr + get_buc_off(bucidx_1);
        uintptr_t old_bucptr_2 = old_segptr + get_buc_off(bucidx_2);
        cxl_read(old_bucptr_1, buc_data, 2 * sizeof(Bucket));
        cxl_read(old_bucptr_2, buc_data + 2, 2 * sizeof(Bucket));
        if (search_bucket(key, value, slot_ptr, slot, buc_data, old_bucptr_1, old_bucptr_2, pattern_1))
            return std::make_tuple(slot_ptr, slot);

        cxl_read(bucptr_1, buc_data, 2 * sizeof(Bucket));
        cxl_read(bucptr_2, buc_data + 2, 2 * sizeof(Bucket));
        if (search_bucket(key, value, slot_ptr, slot, buc_data, bucptr_1, bucptr_2, pattern_1))
            return std::make_tuple(slot_ptr, slot);
    }
    return std::make_tuple(0ull, 0);
}

bool Client::update(Slice *key, Slice *value)
{
    char data[1024];
    Slice ret_value;
    ret_value.data = data;
    KVBlock *kv_block = InitKVBlock(key, value, &alloc);
    uint64_t kvblock_len = key->len + value->len + sizeof(uint64_t) * 2;
    uint64_t kvblock_ptr = ralloc.alloc(kvblock_len);
    cxl_write(kvblock_ptr, kv_block, kvblock_len);

    uint64_t pattern_1, pattern_2;
    auto pattern = hash(key->data, key->len);
    pattern_1 = (uint64_t) pattern;
    pattern_2 = (uint64_t) (pattern >> 64);
Retry:
    alloc.ReSet(sizeof(Directory) + kvblock_len);
    uint64_t segloc = get_seg_loc(pattern_1, dir->global_depth);

    if (dir->segs[segloc].split_lock == 1)
    {
        sync_dir();
        goto Retry;
    }

    {
        auto [slot_ptr, slot] = search_impl(key, &ret_value);
        Slot *tmp = (Slot *) alloc.alloc(sizeof(Slot));
        tmp->fp = fp(pattern_1);
        tmp->len = kvblock_len;
        tmp->offset = ralloc.offset(kvblock_ptr);
        if (slot_ptr != 0ull)
        {
            if (!cxl_cas_n(slot_ptr, slot, *(uint64_t *) tmp))
                goto Retry;
        }
        else
        {
            return false;
        }
    }
    return true;
}

float Client::Utilization()
{
    sync_dir();
    uint64_t dir_size = 1ull << dir->global_depth;

    std::unordered_set<uintptr_t> seen;
    seen.reserve(dir_size);
    uint64_t total_slots = 0;
    uint64_t used_slots = 0;

    for (uint64_t i = 0; i < dir_size; i++)
    {
        uintptr_t seg_ptr = dir->segs[i].seg_ptr;
        if (!seen.insert(seg_ptr).second) continue;

        Bucket *buckets = (Bucket *) ptr(seg_ptr);
        for (uint64_t b = 0; b < BUCKET_PER_SEGMENT * 3; b++)
        {
            for (uint64_t s = 0; s < SLOT_PER_BUCKET; s++)
            {
                total_slots++;
                if (*(uint64_t *) &buckets[b].slots[s] != 0) used_slots++;
            }
        }
    }
    return total_slots ? (float) ((double) used_slots / (double) total_slots) : 0.0f;
}

double Client::Memory_Usage()
{
    sync_dir();
    uint64_t dir_size = 1ull << dir->global_depth;

    std::unordered_set<uintptr_t> seen;
    seen.reserve(dir_size);
    uint64_t seg_count = 0;
    uint64_t kv_bytes = 0;

    for (uint64_t i = 0; i < dir_size; i++)
    {
        uintptr_t seg_ptr = dir->segs[i].seg_ptr;
        if (!seen.insert(seg_ptr).second) continue;
        seg_count++;

        Bucket *buckets = (Bucket *) ptr(seg_ptr);
        for (uint64_t b = 0; b < BUCKET_PER_SEGMENT * 3; b++)
        {
            for (uint64_t s = 0; s < SLOT_PER_BUCKET; s++)
            {
                if (*(uint64_t *) &buckets[b].slots[s] != 0)
#ifdef KV_FLAT16
                    kv_bytes += 16;
#else
                    kv_bytes += buckets[b].slots[s].len;
#endif
            }
        }
    }

    double total_bytes = (double) sizeof(Directory)
                        + (double) seg_count * sizeof(Segment)
                        + (double) kv_bytes;
    return total_bytes / (1024.0 * 1024.0);
}

bool Client::remove(Slice *key)
{
    char data[1024];
    Slice ret_value;
    ret_value.data = data;
Retry:
    alloc.ReSet(sizeof(Directory));
    uint64_t pattern_1, pattern_2;
    auto pattern = hash(key->data, key->len);
    pattern_1 = (uint64_t) pattern;
    pattern_2 = (uint64_t) (pattern >> 64);
    uint64_t segloc = get_seg_loc(pattern_1, dir->global_depth);

    if (dir->segs[segloc].split_lock == 1)
    {
        sync_dir();
        goto Retry;
    }

    {
        auto [slot_ptr, slot] = search_impl(key, &ret_value);
        if (slot_ptr != 0ull)
        {
            if (!cxl_cas_n(slot_ptr, slot, 0))
                goto Retry;
        }
        else
        {
            return false;
        }
    }
    return true;
}

} // namespace RACE_CXL
