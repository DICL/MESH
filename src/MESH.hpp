#ifndef MESH_HPP
#define MESH_HPP

#include <iostream>
#include <cstdlib>
#include <atomic>
#include <thread>
#include <sys/types.h>
#include <unistd.h>
#include <cmath>
#include <time.h>
/* For Debug */
#include <bitset>
/* Util Header */

#include "HazardPointer/reclaimer.h"
#ifdef MESH_EPOCH_GC
#include "epoch_gc.hpp"
#endif
#include "../util/memory_pool.h"
#include "../util/pair.h"
#include "../util/persist.h"
#include "../util/hash.h"

#include "object.hpp"
#include "config.hpp"

#define CACHELINE_SIZE 64
#define NO_MASK uint64_t(0)
#define ALIGNED(N) __attribute__((aligned(N)))
#define likely(x) __builtin_expect((x), 1)
#define unlikely(x) __builtin_expect((x), 0)

#ifdef __BMI2__
#include <immintrin.h>
#endif
/* For Debug */
#define NS 1000000000

static inline uint64_t extract_bits(uint64_t x, uint64_t mask) {
#ifdef __BMI2__
  return _pext_u64(x, mask);
#else
  uint64_t out = 0;
  unsigned k = 0;
  while (mask) {
    unsigned pos = __builtin_ctzll(mask);
    out |= (((x >> pos) & 1ull) << k);
    mask &= (mask - 1);
    ++k;
  }
  return out;
#endif
}

/* Home-bucket index of hash h in a segment of M buckets, given the per-segment
 * selector stored in mask_slot (a bit mask for DA/POSTFIX, a hash seed for SEED).
 * DA/POSTFIX: fastrange(extract_bits(h, mask) << (64 - popcount), M) -- the
 *   original mapping, unchanged.
 * SEED: fastrange(fmix64(h ^ seed), M). The NO_MASK store value UINT64_MAX maps
 *   to fastrange(h, M), identical to DA's extract_bits(h, ~0) == h. */
static inline uint64_t mesh_fmix64(uint64_t k) {
  k ^= k >> 33; k *= 0xff51afd7ed558ccdULL;
  k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ULL;
  k ^= k >> 33;
  return k;
}
static inline uint64_t mesh_fastrange64(uint64_t x, uint64_t M) {
  return (uint64_t)(((__uint128_t)x * (__uint128_t)M) >> 64);
}
static inline uint64_t mesh_bucket_of(uint64_t h, uint64_t sel, uint64_t M) {
#if defined(MESH_MASK_SEED)
  if (sel == UINT64_MAX) return mesh_fastrange64(h, M);
  return mesh_fastrange64(mesh_fmix64(h ^ sel), M);
#else
  int num_bits = __builtin_popcountll(sel);
  uint64_t gathered = extract_bits(h, sel);
  uint64_t vh = (num_bits > 0 && num_bits < 64) ? (gathered << (64 - num_bits)) : gathered;
  return mesh_fastrange64(vh, M);
#endif
}

double calculate_elapsed_time(struct timespec start, struct timespec end) {
    time_t sec_diff = end.tv_sec - start.tv_sec;
    long nsec_diff = end.tv_nsec - start.tv_nsec;

    return sec_diff * NS + nsec_diff;
};

inline uint64_t rdtsc_start() {
    uint32_t dummy;
  uint64_t rax, rdx;
  asm volatile("lfence\n\t"
               "rdtsc\n\t"
               : "=a" (rax), "=d" (rdx)
               :
               : "memory");
  return (rdx << 32) | rax;
}

inline uint64_t rdtsc_end() {
  uint32_t dummy;
  uint64_t rax, rdx;
  asm volatile ("rdtscp\n\t"
                "lfence\n\t"
                : "=a" (rax), "=d" (rdx), "=c" (dummy)
                :
                : "memory");
  return (rdx << 32) | rax;
}

template <typename K, typename V>
class MESH;

template <typename K, typename V>
class TableReclaimer;

struct Directory;

template <typename K, typename V>
struct Header;

struct Segment;
struct Bucket;

typedef size_t HashKey;
typedef size_t SegmentKey;
typedef size_t SegmentIndex;
typedef size_t DirectoryIndex;
typedef struct Header<Key_t, Value_t>* Header_ptr;

struct Bucket {
    Bucket(void) {}
    void initialize() {
        for (int i = 0; i < kNumPairPerBucket; ++i) {
            data[i].key = EMPTY;
            data[i].value = nullptr;
        }
    }
    ~Bucket(void) {}
    Pair data[kNumPairPerBucket];
} ALIGNED(CACHELINE_SIZE);

template <typename K, typename V>
struct Header {
    Header()
    : segment_key(0),
        next(nullptr),
        dbl_rsh_idx(-1),
        spl_rsh_idx(-1),
        rehash_depth(0)

    {}

    /* Reverse the bits of given hash key */
  HashKey Reverse(HashKey hash) const {
    return reverse8bits_[hash & 0xff] << 56 |
           reverse8bits_[(hash >> 8) & 0xff] << 48 |
           reverse8bits_[(hash >> 16) & 0xff] << 40 |
           reverse8bits_[(hash >> 24) & 0xff] << 32 |
           reverse8bits_[(hash >> 32) & 0xff] << 24 |
           reverse8bits_[(hash >> 40) & 0xff] << 16 |
           reverse8bits_[(hash >> 48) & 0xff] << 8 |
           reverse8bits_[(hash >> 56) & 0xff];
  }

  void initialize(SharedAllocator* pool_addr, size_t seg_key, uint32_t local_depth) {
      segment_key = seg_key;
      next.store((struct Header<K, V> *)packing(reinterpret_cast<uint64_t>(next.load()), local_depth));
      struct Bucket* buckets = (struct Bucket *)pool_addr->allocate(sizeof(struct Bucket) * pow(2, kDefaultBucketBit), true);
      for (int i = 0; i < pow(2, kDefaultBucketBit); ++i) {
          buckets[i].initialize();
        }
        for (int i = 0; i < 2; i++) {
            seg_slot[i] = 0;
            mask_slot[i] = 0;
        }
        shadow_ptr = 0;
        seg_slot[shadow_ptr] = packing_segment((uint64_t)buckets, (1 << kDefaultBucketBit));
        mask_slot[shadow_ptr] = UINT64_MAX;
        for (int i = 0; i < kNumPairPerBucket * 4; i++) {
            fingerprints[i] = 0;
            stash[i].key = EMPTY;
            stash[i].value = nullptr;
        }
    }

    void initialize(SharedAllocator* pool_addr, size_t seg_key, uint32_t local_depth,
        uint64_t bucket_length, uint64_t mask) {
        segment_key = seg_key;
        next.store((struct Header<K, V>* )packing(reinterpret_cast<uint64_t>(next.load()), local_depth));
        struct Bucket* buckets = (struct Bucket *)pool_addr->allocate(sizeof(struct Bucket) * bucket_length, true);
        for (int i = 0; i < bucket_length; ++i) {
            buckets[i].initialize();
        }
        for (int i = 0; i < 2; i++) {
            seg_slot[i] = 0;
            mask_slot[i] = 0;
        }
        shadow_ptr = 0;
        seg_slot[shadow_ptr] = packing_segment((uint64_t)buckets, bucket_length);
        if (mask == NO_MASK) {
            mask_slot[shadow_ptr] = UINT64_MAX;
        } else {
            mask_slot[shadow_ptr] = mask;
        }
        for (int i = 0; i < kNumPairPerBucket * 4; i++) {
            fingerprints[i] = 0;
            stash[i].key = EMPTY;
            stash[i].value = nullptr;
        }
    }

    void initialize(SharedAllocator* pool_addr, object_allocator<struct Bucket>* bucket_allocator, size_t seg_key,
        uint32_t local_depth, uint64_t bucket_length, uint64_t mask) {
        segment_key = seg_key;
        next.store((struct Header<K, V>*)packing(reinterpret_cast<uint64_t>(next.load()), local_depth));
        struct Bucket* buckets = (struct Bucket *)pool_addr->allocate(sizeof(struct Bucket) * bucket_length, true);
        for (int i = 0; i <bucket_length; ++i) {
            buckets[i].initialize();
        }
        for (int i = 0; i < 2; i++) {
            seg_slot[i] = 0;
            mask_slot[i] = 0;
        }
        shadow_ptr = 0;
        seg_slot[shadow_ptr] = packing_segment((uint64_t)buckets, bucket_length);
        if (mask == NO_MASK) {
            mask_slot[shadow_ptr] = UINT64_MAX;
        } else {
            mask_slot[shadow_ptr] = mask;
        }
        for (int i = 0; i < kNumPairPerBucket * 4; i++) {
            fingerprints[i] = 0;
            stash[i].key = EMPTY;
            stash[i].value = nullptr;
        }
    }


    bool Less (struct Header* header, K search_key, bool isRead) {
        size_t local_depth = header->GetLocalDepth(reinterpret_cast<uint64_t>(header->next.load()));
        if (isRead) {}

        SegmentIndex idx = header->segment_key & ((1 << local_depth) - 1);
        SegmentIndex h_idx = (search_key >> kShift) & ((1 << local_depth) - 1);

        if (idx == h_idx) { return false; }
        if (Reverse(idx) < Reverse(h_idx)) { return true; }
        else { return false; }
    }

    bool GreaterOrEquals(struct Header* header, K search_key, bool isRead) {
        return !(Less(header, search_key, isRead));
    }

    bool Equals(struct Header* header, K search_key, bool isRead) {
        size_t local_depth = header->GetLocalDepth(reinterpret_cast<uint64_t>(header->next.load()));
        if (isRead) {}

        SegmentIndex idx = header->segment_key & ((1 << local_depth) - 1);
        SegmentIndex h_idx = (search_key >> kShift) & ((1 << local_depth) - 1);

        if (idx != h_idx) { return false; }
        else { return true; }
    }

/* Bit Calculation for tagged_ptr */

  uint64_t get_pointer(uint64_t offset) {
    return offset & 0x0000ffffffffffff;
  }

  struct Header* get_next() {
    return (struct Header<K, V> *)(get_pointer(reinterpret_cast<uint64_t>(next.load(std::memory_order_relaxed))));
  }

  uint64_t packing(uint64_t offset, uint64_t local_depth) {
      return offset & 0x0000ffffffffffff | (local_depth << 48);
    }

    uint64_t GetLocalDepth(uint64_t offset) {
    return (offset & 0xffff000000000000) >> 48;
  }

  uint64_t packing_segment(uint64_t offset, uint64_t bucket_bit) {
    return offset & 0x0000ffffffffffff | (bucket_bit << 48);
  }

    uint64_t GetBucketBit(uint64_t offset) {
        return (offset & 0xffff000000000000) >> 48;
    }

    uint64_t GetSegmentMask(uint64_t offset) {
        return (offset & 0x0fff000000000000) >> 48;
    }

    bool CheckSegmentMask(uint64_t offset) {
        return (offset & 0x00ff000000000000) == 0 ? false : true;
    }

/* Reclaimer Function */
  bool is_marked_reference(uint64_t next) const {
    return (reinterpret_cast<unsigned long>(next) & 0x1) == 0x1;
  }

  uint64_t get_marked_reference(uint64_t next) const {
    return reinterpret_cast<uint64_t>(reinterpret_cast<unsigned long>(next) | 0x1);
  }

  uint64_t get_unmarked_reference(uint64_t next) const {
    return reinterpret_cast<uint64_t>(reinterpret_cast<unsigned long>(next) & ~0x1);
  }

/* API */
    bool InsertKV(SharedAllocator* pool_addr, HashKey hash_key, K key, V value);
    const char* SearchKV(SharedAllocator* pool_addr, HashKey hash_key, K find_key);
    bool DeleteKV(SharedAllocator* pool_addr, HashKey hash_key, K delete_key);
    bool ConsistencyCheckForABA(struct Header* head, K search_key, struct Header** prev_ptr, struct Header** cur_ptr, bool isRead);

    /* Total Segment Header Size = 64Byte (Cacheline Conscious Design) */
    SegmentKey segment_key; // 8Byte
    std::atomic<struct Header *> next; // tagged pointer (local depth(16B) + next header ptr(48B))

    std::atomic<uint64_t> mask_slot[2]; // 16B
    std::atomic<uint64_t> seg_slot[2]; // 16B
    std::atomic<uint32_t>    shadow_ptr; // 4B

    uint32_t dbl_rsh_idx; // 4B
    uint32_t spl_rsh_idx; // 4B

    uint32_t rehash_depth; // 4B
    uint8_t fingerprints[kNumPairPerBucket * 4];
    Pair stash[kNumPairPerBucket * 4]; // 4 Cacheline for Stash

} ALIGNED(CACHELINE_SIZE);

struct Directory {
    explicit Directory(): data(nullptr) {}

    Header_ptr* get_sub_segments() const {
        return static_cast<Header_ptr *>(__atomic_load_n(&data, __ATOMIC_SEQ_CST));
    }

    struct Directory* get_sub_directories() const {
        return static_cast<struct Directory *>(__atomic_load_n(&data, __ATOMIC_SEQ_CST));
    }

    ~Directory() {}

    void *data;
} ALIGNED(CACHELINE_SIZE);

template <typename K, typename V>
class MESH {
  static_assert(std::is_copy_constructible_v<K>, "K requires copy constructor");
  static_assert(std::is_copy_constructible_v<V>, "V requires copy constructor");
  friend TableReclaimer<K, V>;
public:
  MESH(void) { bucket_allocator = new object_allocator<struct Bucket>(); }
  MESH(SharedAllocator* pool_addr) { bucket_allocator = new object_allocator<struct Bucket>(pool_addr); }
  ~MESH(void) {}
  MESH(const MESH& other) = delete;
  MESH(MESH&& other) = delete;
  MESH& operator=(const MESH& other) = delete;
  MESH& operator=(MESH&& other) = delete;

#ifdef MESH_EPOCH_GC
	BucketGarbageCollector gc_;
#endif

/* Initialize Hash Table */
    void initHashTable(SharedAllocator* pool_addr, size_t initCap);
    struct Header<K, V>* InitializeSegment(SharedAllocator *pool_addr, SegmentIndex segment_index);

/* High-level API */
    bool Insert(SharedAllocator* pool_addr, const K& key, const V& vlaue);
    const char* Get(SharedAllocator* pool_addr, const K& find_key);
    bool Delete(SharedAllocator *pool_addr, const K& delete_key);

/* Util API */
    bool SearchSegment(struct Header<K, V>* head, K search_key, struct Header<K, V>** prev_ptr, struct Header<K, V>** cur_ptr, bool isRead);
    bool InsertNode(struct Header<K, V>* head, struct Header<K, V>* new_head, struct Header<K, V>** real_head);
    bool RetryInsert(SharedAllocator* pool_addr, struct Header <K, V>* head_hdr, HashKey hash_key, K key, V value);
    bool Structual_Modifying_Decision(SharedAllocator* pool_addr, struct Header<K, V>* cur_hdr, struct Header<K, V>* next_hdr, uint64_t cur_seg, HashKey hash_key, K key, V value);
    bool SegmentResizing(SharedAllocator* pool_addr, struct Header<K, V>* cur_hdr, struct Header<K, V>* next_hdr, uint64_t cur_seg, HashKey hash_key, K key, V value, uint64_t resize_degree, uint64_t mask);
    bool SegmentSplit(SharedAllocator* pool_addr, uint64_t bucket_bit, struct Header<K, V>* cur_hdr, struct Header<K, V>* next_hdr, HashKey hash_key, K key, V value, uint64_t mask, uint64_t new_bucket_bit);
    void Directory_Update(SharedAllocator* pool_addr, struct Header<K, V>* split_hdr);
/* Measure Load Factor */
    float Utilization(void);
    float Memory_Usage(void);
    void CountDirectoryNodes(struct Directory* directories, int level, size_t& dir_nodes, size_t& leaf_arrays);
    double Space_Utilization(void);
    double Average_Segment_Size(void);
/* For Debug */
    void FindAnyway(K find_key);

private:
    size_t segment_size() const {
        return 1 << power_of_2_;
    }

    uint64_t get_pointer(uint64_t offset) {
        return offset & 0x0000ffffffffffff;
    }

    struct Directory* NewDirectories(SharedAllocator *pool_addr) {
        Directory* directories = (struct Directory *)pool_addr->allocate(sizeof(struct Directory) * kDirectorySize);
        for (uint32_t i = 0; i < kDirectorySize; ++i) {
            __atomic_store_n(&directories[i].data, nullptr, __ATOMIC_SEQ_CST);
        }
        return directories;
    }

    Header_ptr* NewHeaderPtr(SharedAllocator *pool_addr) {
        Header_ptr* header_ptr = (Header_ptr *)pool_addr->allocate(sizeof(Header_ptr) * kDirectorySize);
        for (uint32_t i = 0; i < kDirectorySize; ++i) {
            __atomic_store_n(&header_ptr[i], nullptr, __ATOMIC_SEQ_CST);
        }
        return header_ptr;
    }

  SegmentIndex GetSegmentParent(SegmentIndex segment_index) const {
    return (~(0x8000000000000000 >> (__builtin_clzl(segment_index))) & segment_index);
  };

    struct Header<K, V>* GetSegmentHeadByIndex(SegmentIndex segment_index);
    struct Header<K, V>* GetSegmentHeadByIndexRecursive(SegmentIndex segment_index, int level, struct Directory* directories);

    struct Header<K, V>* GetSegmentHeadByHash(SharedAllocator *pool_addr, HashKey hash) {
        SegmentIndex segment_index = (hash & (segment_size() -1));
        struct Header<K, V>* head = GetSegmentHeadByIndex(segment_index);
        while (head == nullptr) {
            segment_index = GetSegmentParent(segment_index);
            head = GetSegmentHeadByIndex(segment_index);
            if (!segment_index && head == nullptr) { std::abort(); }
        }
        return head;
    }

  HashKey Reverse(HashKey hash) const {
    return reverse8bits_[hash & 0xff] << 56 |
           reverse8bits_[(hash >> 8) & 0xff] << 48 |
           reverse8bits_[(hash >> 16) & 0xff] << 40 |
           reverse8bits_[(hash >> 24) & 0xff] << 32 |
           reverse8bits_[(hash >> 32) & 0xff] << 24 |
           reverse8bits_[(hash >> 40) & 0xff] << 16 |
           reverse8bits_[(hash >> 48) & 0xff] << 8 |
           reverse8bits_[(hash >> 56) & 0xff];
  }

    bool Less(struct Header<K, V>* header, K search_key, bool isRead) {
        size_t local_depth;
        local_depth = header->GetLocalDepth(reinterpret_cast<uint64_t>(header->next.load()));

        SegmentIndex idx = header->segment_key & ((1 << local_depth) - 1);
        SegmentIndex h_idx = search_key & ((1 << local_depth) -1);

        if (idx == h_idx) { return false; }
        if (Reverse(idx) < Reverse(h_idx)) { return true; }
        else { return false; }
    }

  bool GreaterOrEquals(struct Header<K, V>* header, K search_key, bool isRead) {
    return !(Less(header, search_key, isRead));
  }

  bool Equals(struct Header<K, V>* header, K search_key, bool isRead) {
      size_t local_depth;
      local_depth = header->GetLocalDepth(reinterpret_cast<uint64_t>(header->next.load()));


        SegmentIndex idx = header->segment_key & ((1 << local_depth) - 1);
        SegmentIndex h_idx = search_key & ((1 << local_depth) -1);

        if (idx != h_idx) { return false; }
        else { return true; }
    }

  uint64_t packing(uint64_t offset, uint64_t local_depth) {
    return offset & 0x0000ffffffffffff | (local_depth << 48);
  }

  uint64_t GetLocalDepth(uint64_t offset) {
    return (offset & 0xffff000000000000) >> 48;
  }

  uint64_t packing_segment(uint64_t offset, uint64_t bucket_bit) {
    return offset & 0x0000ffffffffffff | (bucket_bit << 48);
  }

 uint64_t GetBucketBit(uint64_t offset) {
    return (offset & 0xffff000000000000) >> 48;
  }

  uint64_t GetSegmentMask(uint64_t offset) {
    return (offset & 0x0fff000000000000) >> 48;
  }

  uint64_t SetSegmentMask(uint16_t entryNum) {
    return ((1 << (entryNum -1)) -1) | (1 << entryNum);
  }

  bool CheckSegmentMask(uint64_t offset) {
    return (offset & 0x00ff000000000000) == 0 ? false : true;
  }

  bool is_marked_reference(uint64_t next) const {
    return (reinterpret_cast<unsigned long>(next) & 0x1) == 0x1;
  }
  uint64_t get_marked_reference(uint64_t next) const {
    return reinterpret_cast<uint64_t>(reinterpret_cast<unsigned long>(next) | 0x1);
  }

  uint64_t get_unmarked_reference(uint64_t next) const {
    return reinterpret_cast<uint64_t>(reinterpret_cast<unsigned long>(next) & ~0x1);
  }


    size_t power_of_2_; // Global Depth
    Directory* rootDir_;
    static Reclaimer::HazardPointerList global_hp_list_;
    object_allocator<Bucket>* bucket_allocator;
} ALIGNED(CACHELINE_SIZE);

template <typename K, typename V>
Reclaimer::HazardPointerList MESH<K, V>::global_hp_list_;

template <typename K, typename V>
class TableReclaimer : public Reclaimer {
  friend MESH<K, V>;

private:
  TableReclaimer(HazardPointer& hp_list) : Reclaimer(hp_list) {}
  ~TableReclaimer() override = default;

  static TableReclaimer<K, V>& GetInstance() {
    thread_local static TableReclaimer reclaimer(
      MESH<K, V>::global_hp_list_);
    return reclaimer;
  }
};
#endif // MESH_HPP
