#include "MESH.hpp"
#include <iostream>
#include <typeinfo>

#define f_seed 0xc70697UL
#define s_seed 0xc70697UL
#define VALUE_MASK 0x0000FFFFFFFFFFFF 

template <typename K, typename V>
bool Header<K, V>::ConsistencyCheckForABA(struct Header<K, V>* head, K search_key, struct Header<K, V>** prev_ptr, struct Header<K, V>** cur_ptr, bool isRead) {
	if (nullptr == head) {
		return false;
	}

	if (GreaterOrEquals(head, search_key, isRead)) {
		*cur_ptr = head;
		return Equals(head, search_key, isRead);
	}

try_again:
	struct Header<K, V>* prev = head;
	struct Header<K, V>* cur = nullptr;
	cur = prev->get_next();
	struct Header<K, V>* next;
	while (true) {
		if (prev->get_next() != cur) goto try_again;
		if (nullptr == cur) {
			*prev_ptr = prev;
			*cur_ptr = cur;
			return false;
		}
		next = cur->get_next();
		if (prev->get_next() != cur) goto try_again;
    // Can not get copy_cur after above invocation,    
    // because prev may not be the prodecessor of cur at this point
    if (GreaterOrEquals(cur, search_key, isRead)) {
    	*prev_ptr = prev;
    	*cur_ptr = cur;
    	return Equals(cur, search_key, isRead);
		}
		prev = cur;
		cur = next;
	};
	assert(false);
	return false;
}

template <typename K, typename V>
bool Header<K, V>::InsertKV(SharedAllocator* pool_addr, HashKey hash_key, K key, V value) {
	struct Header<K, V>* prev_hdr;
	struct Header<K, V>* cur_hdr;
	uint64_t local_depth = GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()));

  if (segment_key != ((hash_key >> kShift) & ((1 << GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()))) -1))) {
    if (ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false)) {                                
      return cur_hdr->InsertKV(pool_addr, hash_key, key, value);    
    } else {                   
      std::cerr << "[" << __func__ << "] Cannot Find Segment" << std::endl;                                              
      std::abort();            
    }                          
  }

	uint64_t cur_seg;	
	uint64_t cur_mask;
	uint64_t cur_ptr;
	for (;;) {
		cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
		cur_mask = this->mask_slot[cur_ptr];
		cur_seg = this->seg_slot[cur_ptr];
		if (cur_seg) { break; }
	}

	struct Bucket* target_bucket = (struct Bucket *)get_pointer(cur_seg);
	uint64_t b_length = GetBucketBit(cur_seg);
	uint64_t b_idx = extract_bits(hash_key, cur_mask);

	int num_bits = __builtin_popcountll(cur_mask);
	uint64_t virtual_hash = extract_bits(hash_key, cur_mask) << (64 - num_bits);

	size_t expected_key = EMPTY;
	V expected_value = nullptr;

	for (int i = 0; i < kNumCacheLine; ++i) {
		uint64_t base_loc = (uint64_t)(((__uint128_t)virtual_hash * (__uint128_t)b_length) >> 64);
		uint64_t loc = base_loc + i;
		if (loc >= b_length) {
			loc -= b_length;
		}
		auto bucket = target_bucket[loc];
		for (int j = 0; j < kNumPairPerBucket; ++j) {
			if (bucket.data[j].key == EMPTY) {
				// Step 1. Key CAS
				expected_key = EMPTY;
				if (CAS(&target_bucket[loc].data[j].key, &expected_key, key)) {
					// Step 2. Segment Validation
					if (cur_seg != this->seg_slot[this->shadow_ptr.load()]) {
						return this->InsertKV(pool_addr, hash_key, key, value);
					}
					if (segment_key != ((hash_key >> kShift) &
						((1 << GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()))) -1))) {
						target_bucket[loc].data[j].value = nullptr;
						target_bucket[loc].data[j].key = EMPTY;
						ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false);
						return cur_hdr->InsertKV(pool_addr, hash_key, key, value);
					}
					// Step 3. Value CAS 
					expected_value = nullptr;
					if (CAS(&target_bucket[loc].data[j].value, &expected_value, value)) {
						pool_addr->persist((char *)&target_bucket[loc].data[j], sizeof(Pair));
					} else {
						target_bucket[loc].data[j].value = nullptr;
						target_bucket[loc].data[j].key = EMPTY;
						ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false);
						return cur_hdr->InsertKV(pool_addr, hash_key, key, value);
					}
					return true; // Linearization Point
				} // Do not consider duplicated key
#ifdef SYNTHETIC
			} else if (unlikely(segment_key != ((bucket.data[j].key >> kShift) & ((1 << local_depth) -1)))) {
#else
			} else if (unlikely(segment_key != ((hash_funcs[0](&bucket.data[j].key, sizeof(HashKey), f_seed) >> kShift) & ((1 << local_depth) -1)))) {
#endif
				/* TODO: Recovery */
				return true;
			}
		}
	}

	__m128i meta_vec = _mm_load_si128((__m128i*)this->fingerprints);
	__m128i zero_vec = _mm_setzero_si128();
	__m128i empty_cmp = _mm_cmpeq_epi8(meta_vec, zero_vec);

	int mask = _mm_movemask_epi8(empty_cmp);

	while (mask != 0) {
		int i = __builtin_ctz(mask);
		mask &= ~(1 << i);
		if (stash[i].key == EMPTY) {
			expected_key = EMPTY;
			if (CAS(&stash[i].key, &expected_key, key)) {
				if (segment_key != ((hash_key >> kShift) &
					((1 << GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()))) -1))) {
					stash[i].value = nullptr;
					stash[i].key = EMPTY;
					ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false);
					return cur_hdr->InsertKV(pool_addr, hash_key, key, value);
				}
				uint8_t fp = (uint8_t)(hash_key & 0xFF);
				if (fp == 0) fp = 1;
				this->fingerprints[i] = fp;
				pool_addr->persist((char *)&this->fingerprints[i], sizeof(uint8_t));
				
				expected_value = nullptr;
				if (CAS(&stash[i].value, &expected_value, value)) {
					pool_addr->persist((char *)&stash[i], sizeof(Pair));
					return true;
				} else {
					stash[i].value = nullptr;
					stash[i].key = EMPTY;
					this->fingerprints[i] = 0;
					ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false);
					return cur_hdr->InsertKV(pool_addr, hash_key, key, value);
				}
			}
		}
	}

	/* Need SMO */
	return false;
}

template <typename K, typename V>
const char* Header<K, V>::SearchKV(SharedAllocator *pool_addr, HashKey hash_key, K search_key) {
	uint64_t cur_ptr;
	uint64_t cur_seg;
	uint64_t cur_mask;

	for (;;) {
		cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
		if (this->seg_slot[cur_ptr ^ 1]) {
			cur_mask = this->mask_slot[cur_ptr ^ 1];
			cur_seg = this->seg_slot[cur_ptr ^ 1];
		} else {
			cur_mask = this->mask_slot[cur_ptr];
			cur_seg = this->seg_slot[cur_ptr];
		}
		if (cur_seg) { break; }
	}

	struct Bucket* target_bucket = (struct Bucket *)get_pointer(cur_seg);
	uint64_t b_length = GetBucketBit(cur_seg);
	uint64_t b_idx = extract_bits(hash_key, cur_mask);

	int num_bits = __builtin_popcountll(cur_mask);
	uint64_t virtual_hash = extract_bits(hash_key, cur_mask) << (64 - num_bits);
	uint64_t base_loc = (uint64_t)(((__uint128_t)virtual_hash * (__uint128_t)b_length) >> 64);

	for (int i = 0; i < kNumCacheLine/2; ++i) {
		uint64_t loc;
		loc = base_loc + i;
		if (loc >= b_length) loc -= b_length;
		_mm_prefetch((const char *)&target_bucket[loc], _MM_HINT_T0);
	}

	const char* return_value = nullptr;
	for (int i = 0; i < kNumCacheLine; ++i) {
		uint64_t loc = base_loc + i;
		if (loc >= b_length) {
			loc -= b_length;
		}
		auto bucket = target_bucket[loc];
		for (int j = 0; j < kNumPairPerBucket; ++j) {
			if (bucket.data[j].key == search_key) {
				return_value = __atomic_load_n(&target_bucket[loc].data[j].value, __ATOMIC_RELAXED);
				if (unlikely(reinterpret_cast<uintptr_t>(return_value) == REHASHED)) { // Flag : REHASHED
					cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
					if (cur_seg != this->seg_slot[cur_ptr]) { // Resizing
						return SearchKV(pool_addr, hash_key, search_key);
					} else {
						struct Header<K, V>* next_hdr = this->get_next(); // Split 
						return next_hdr->SearchKV(pool_addr, hash_key, search_key);
					} 
				} else {
					if (cur_seg != this->seg_slot[cur_ptr]) {
						return SearchKV(pool_addr, hash_key, search_key);
					}
					return return_value;
				}
			}
		}
	}

	cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
	if (cur_seg != this->seg_slot[cur_ptr]) {
		return SearchKV(pool_addr, hash_key, search_key);
	}

	uint8_t target_fp = (uint8_t)(search_key & 0xFF);
	if (target_fp == 0) target_fp = 1;

	__m128i meta_vec = _mm_load_si128((__m128i*)this->fingerprints);
	__m128i target_vec = _mm_set1_epi8((char)target_fp);
	__m128i cmp = _mm_cmpeq_epi8(meta_vec, target_vec);

	int mask = _mm_movemask_epi8(cmp);

	while (mask != 0) {
		int i = __builtin_ctz(mask);
		mask &= ~(1 << i);

		if (stash[i].key == search_key) {
			return_value = __atomic_load_n(&stash[i].value, __ATOMIC_RELAXED);
			if (unlikely(reinterpret_cast<uintptr_t>(return_value) == REHASHED)) {
				cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
				if (cur_seg != this->seg_slot[cur_ptr]) {
					return SearchKV(pool_addr, hash_key, search_key);
				} else {
					struct Header<K, V>* next_hdr = this->get_next();
					return next_hdr->SearchKV(pool_addr, hash_key, search_key);
				}
			} else {
				if (cur_seg != this->seg_slot[cur_ptr]) {
					return SearchKV(pool_addr, hash_key, search_key);
				}
				return return_value;
			}
		}
	}

	if (segment_key < ((hash_key >> kShift) & ((1 << GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()))) -1))) {
		struct Header<K, V>* next_hdr = this->get_next();
		return next_hdr->SearchKV(pool_addr, hash_key, search_key);
	}
	return nullptr;
}

template <typename K, typename V>
bool Header<K, V>::DeleteKV(SharedAllocator *pool_addr, HashKey hash_key, K delete_key) {
  struct Header<K, V> *prev_hdr;
  struct Header<K, V> *cur_hdr;
  uint64_t cur_ptr;
  uint64_t cur_seg;
  uint64_t cur_mask;

  for (;;) {
    cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
    if (this->seg_slot[cur_ptr ^ 1]) {
      cur_mask = this->mask_slot[cur_ptr ^ 1];
      cur_seg = this->seg_slot[cur_ptr ^ 1];
    } else {
      cur_mask = this->mask_slot[cur_ptr];
      cur_seg = this->seg_slot[cur_ptr];
    }

    if (!cur_seg) { continue; }
    else { break; }
  }

  struct Bucket* target_bucket = (struct Bucket *)get_pointer(cur_seg);
  uint64_t b_length = GetBucketBit(cur_seg);
  uint64_t b_idx = extract_bits(hash_key, cur_mask);

  int num_bits = __builtin_popcountll(cur_mask);
  uint64_t virtual_hash = extract_bits(hash_key, cur_mask) << (64 - num_bits);
  uint64_t base_loc = (uint64_t)(((__uint128_t)virtual_hash * (__uint128_t)b_length) >> 64);

  bool ret = false;
  const char* expected_value = nullptr;

  for (int i = 0; i < kNumCacheLine; ++i) {
    uint64_t loc = base_loc + i;
    if (loc >= b_length) loc -= b_length;
    auto bucket = target_bucket[loc];
    for (int j = 0; j < kNumPairPerBucket; ++j) {
      if (bucket.data[j].key == delete_key) {
        expected_value = __atomic_load_n(&target_bucket[loc].data[j].value, __ATOMIC_RELAXED);
        if (expected_value == nullptr) { continue; }
        else {
          if (CAS(&target_bucket[loc].data[j].value, &expected_value, DELETED)) {
            if (cur_seg != this->seg_slot[this->shadow_ptr.load()]) {
              if (dbl_rsh_idx >= loc - 1) {
                while (dbl_rsh_idx <= loc) {
                  ret = this->DeleteKV(pool_addr, hash_key, delete_key);
                  if (ret) { break; }
                }
                return this->DeleteKV(pool_addr, hash_key, delete_key);
              }
            }
            if (segment_key != ((hash_key >> kShift) &
              ((1 << GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()))) - 1))) {
              ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false);
              if (cur_hdr->spl_rsh_idx >= loc -1) {
                while (cur_hdr->spl_rsh_idx <= loc) {
                  ret = cur_hdr->DeleteKV(pool_addr, hash_key, delete_key);
                  if (ret) { break; }
                }
                return this->DeleteKV(pool_addr, hash_key, delete_key);
              }
            }
            target_bucket[loc].data[j].key = EMPTY;
            target_bucket[loc].data[j].value = nullptr;
            pool_addr->persist((char *)&target_bucket[loc].data[j], sizeof(Pair));
            return true;
          }
        }
      }
    }
  }

  cur_ptr = this->shadow_ptr.load(std::memory_order_acquire);
  if (cur_seg != this->seg_slot[cur_ptr]) {
    return DeleteKV(pool_addr, hash_key, delete_key);
  }

  uint8_t target_fp = (uint8_t)(delete_key & 0xFF);
  if (target_fp == 0) target_fp = 1;

  __m128i meta_vec = _mm_load_si128((__m128i*)this->fingerprints);
  __m128i target_vec = _mm_set1_epi8((char)target_fp);
  __m128i cmp = _mm_cmpeq_epi8(meta_vec, target_vec);

  int mask = _mm_movemask_epi8(cmp);

  while (mask != 0) {
    int i = __builtin_ctz(mask);
    mask &= ~(1 << i);

    if (stash[i].key == delete_key) {
      expected_value = __atomic_load_n(&stash[i].value, __ATOMIC_RELAXED);
      if (expected_value == nullptr) { continue; }
      else {
        if (CAS(&stash[i].value, &expected_value, DELETED)) {
          if (cur_seg != this->seg_slot[this->shadow_ptr.load()]) {
            if (dbl_rsh_idx >= b_length + i - 1) {
              while (dbl_rsh_idx <= b_length + i) {
                ret = this->DeleteKV(pool_addr, hash_key, delete_key);
                if (ret) { break; }
              }
              return this->DeleteKV(pool_addr, hash_key, delete_key);
            }
          }
          if (segment_key != ((hash_key >> kShift) &
            ((1 << GetLocalDepth(reinterpret_cast<uint64_t>(this->next.load()))) -1 ))) {
            ConsistencyCheckForABA(this, hash_key, &prev_hdr, &cur_hdr, false);
            if (cur_hdr->spl_rsh_idx >= b_length + i - 1) {
              while (cur_hdr->spl_rsh_idx <= b_length + i) {
                ret = cur_hdr->DeleteKV(pool_addr, hash_key, delete_key);
                if (ret) { break; }
              }
              return this->DeleteKV(pool_addr, hash_key, delete_key);
            }
          }
          stash[i].key = EMPTY;
          stash[i].value = nullptr;
          pool_addr->persist((char *)&stash[i], sizeof(Pair));

          this->fingerprints[i] = 0;
          pool_addr->persist((char *)&this->fingerprints[i], sizeof(uint8_t));
          return true;
        }
      }
    }
  }
  return false;
}

template <typename K, typename V>
bool MESH<K, V>::Insert(SharedAllocator *pool_addr, const K& key, const V& value) {
#ifdef SYNTHETIC
	HashKey hash_key = (uint64_t)key;
#else
	HashKey hash_key = hash_funcs[0](&key, sizeof(HashKey), f_seed);
#endif
	struct Header<K, V>* target_hdr = GetSegmentHeadByHash(pool_addr, hash_key >> kShift);
	if (target_hdr != nullptr) {
		bool ret = target_hdr->InsertKV(pool_addr, hash_key, key, value);
		if (ret) { 
			return true; 
		} else {
			struct Header<K, V>* next_hdr = target_hdr->get_next();
			return Structual_Modifying_Decision(pool_addr, target_hdr, next_hdr, target_hdr->seg_slot[target_hdr->shadow_ptr.load(std::memory_order_acquire)], hash_key, key, value);
		}
	} else {
		return false; 
	}
}

template <typename K, typename V>
const char* MESH<K, V>::Get(SharedAllocator* pool_addr, const K& find_key) {
#ifdef SYNTHETIC
	HashKey hash_key = (uint64_t)find_key;
#else
	HashKey hash_key = hash_funcs[0](&find_key, sizeof(HashKey), f_seed);
#endif
	struct Header<K, V>* target_hdr = GetSegmentHeadByHash(pool_addr, hash_key >> kShift);
	if (target_hdr != nullptr) {
		const char *ret = target_hdr->SearchKV(pool_addr, hash_key, find_key);	
		return ret;
	} else {
		return nullptr;
	}
}

template <typename K, typename V>
bool MESH<K, V>::Delete(SharedAllocator *pool_addr, const K& delete_key) {
#ifdef SYNTHETIC
  HashKey hash_key = (uint64_t)delete_key;
#else
  HashKey hash_key = hash_funcs[0](&delete_key, sizeof(HashKey), f_seed);
#endif
  struct Header<K, V>* target_hdr = GetSegmentHeadByHash(pool_addr, hash_key >> kShift);
  if (target_hdr != nullptr) {
    bool ret = target_hdr->DeleteKV(pool_addr, hash_key, delete_key);
    return ret;
  } else {
    return false;
  }
}

template <typename K, typename V>
void MESH<K, V>::initHashTable(SharedAllocator* pool_addr, size_t initCap) {
	pool_addr->set_offset(sizeof(MESH<K, V>));
	power_of_2_ = log2(initCap);
	rootDir_ = (struct Directory *)pool_addr->allocate(sizeof(struct Directory) * kDirectorySize);
	for (uint32_t i = 0; i < kDirectorySize; ++i) {
		rootDir_[i].data = nullptr;
	}
	bucket_allocator->initialize(pool_addr);
	
	int level = 1;
	struct Directory* directories = rootDir_;
	while (level++ <= kMaxLevel - 2) {
		struct Directory* sub_directories = NewDirectories(pool_addr);
		__atomic_store_n(&directories[0].data, sub_directories, __ATOMIC_SEQ_CST);
		pool_addr->persist((char *)&directories[0].data, sizeof(uint64_t));
		directories = sub_directories;
	}
	Header_ptr* header_ptr = NewHeaderPtr(pool_addr);
	__atomic_store_n(&directories[0].data, header_ptr, __ATOMIC_SEQ_CST);
	pool_addr->persist((char *)&directories[0].data, sizeof(uint64_t));

	struct Header<K, V>* head = (struct Header<K, V>* )pool_addr->allocate(sizeof(struct Header<K, V>), true);
	head->initialize(pool_addr, 0, power_of_2_); // Initial Hash Key: 0 Local Depth: log2(initCap)
	__atomic_store_n(&header_ptr[0], head, __ATOMIC_SEQ_CST);

	pool_addr->persist((char *)head, sizeof(struct Header<K, V>));
	pool_addr->persist((char *)&header_ptr[0], sizeof(uint64_t));

	for (size_t i = 0; i < pow(2, power_of_2_); i++) {
		InitializeSegment(pool_addr, i);
	}

	printf("Intial HashTable Size: %d\n", (int)(pow(2, power_of_2_)));
}

template <typename K, typename V>
struct Header<K, V>* MESH<K, V>::InitializeSegment(SharedAllocator* pool_addr, SegmentIndex segment_index) {
	size_t local_depth;
	SegmentIndex parent_index = GetSegmentParent(segment_index);
	struct Header<K, V>* parent_segment = GetSegmentHeadByIndex(parent_index);
	if (nullptr == parent_segment) {
		parent_segment = InitializeSegment(pool_addr, parent_index);
	}

	int level = 1;
	struct Directory* directories = rootDir_;
	while (level++ <= kMaxLevel - 2) {
		struct Directory& cur_directories = directories[(segment_index / static_cast<DirectoryIndex>(pow(
			kDirectorySize, kMaxLevel - level + 1))) % kDirectorySize];
		struct Directory* sub_directories = cur_directories.get_sub_directories();
		if (nullptr == sub_directories) {
			sub_directories = NewDirectories(pool_addr);
			void* expected = nullptr;
			if (!__atomic_compare_exchange_n(&cur_directories.data, &expected, sub_directories,
				false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
				sub_directories = static_cast<struct Directory *>(expected);
			}
		}
		directories = sub_directories;
	}
	struct Directory& cur_directory = directories[(segment_index / kDirectorySize) % kDirectorySize];
	Header_ptr* segments = cur_directory.get_sub_segments();
	if (nullptr == segments) {
		segments = NewHeaderPtr(pool_addr);
		void* expected = nullptr;
		if (!__atomic_compare_exchange_n(&cur_directory.data, &expected, segments,
			false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
			segments = static_cast<Header_ptr *>(expected);
		}
	}

	struct Header<K, V>* segment = (struct Header<K, V>* )pool_addr->allocate(sizeof(struct Header<K, V>), true);
	segment->initialize(pool_addr, segment_index, power_of_2_);
	struct Header<K, V>* real_segment;
	if (InsertNode(parent_segment, segment, &real_segment)) {
		void* expected = nullptr;
		__atomic_compare_exchange_n(&segments[segment_index % kDirectorySize], &expected, segment,
			false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	}
	return segment;
}

template <typename K, typename V>
struct Header<K, V>* MESH<K, V>::GetSegmentHeadByIndex(SegmentIndex segment_index) {
	int level = 1;
	struct Directory* directories = rootDir_;
	while (level++ <= kMaxLevel - 2) {
		directories = 
			directories[(segment_index / static_cast<DirectoryIndex>(pow(kDirectorySize, kMaxLevel - level + 1))) %
				kDirectorySize].get_sub_directories();
		if (nullptr == directories) return nullptr;
	}
	Header_ptr* segments =
		directories[(segment_index / kDirectorySize) % kDirectorySize].get_sub_segments();
	if (nullptr == segments) return nullptr;

	struct Header<K, V>* target_hdr = segments[segment_index % kDirectorySize];
	return target_hdr;
}

template <typename K, typename V>
bool MESH<K, V>::SearchSegment(struct Header<K, V>* head, K search_key, struct Header<K, V>** prev_ptr, struct Header<K, V>** cur_ptr, bool isRead) {
	if (nullptr == head) { 
		return false;
	}
	if (GreaterOrEquals(head, search_key, isRead)) {
		*cur_ptr = head;
		return Equals(head, search_key, isRead);
	}
try_again:
	struct Header<K, V>* prev = head;
	struct Header<K, V>* cur = nullptr;
	cur = prev->get_next();
	struct Header<K, V>* next;

	while (true) {
		if (prev->get_next() != cur) goto try_again;
		if (nullptr == cur) {
			*prev_ptr = prev;
			*cur_ptr = cur;
			return false;
		}
		next = cur->get_next();
		if (prev->get_next() != cur) goto try_again;
		if (GreaterOrEquals(cur, search_key, isRead)) {
			*prev_ptr = prev;
			*cur_ptr = cur;
			return Equals(cur, search_key, isRead);
		}
		prev = cur;
		cur = next;
	};
	assert(false);
	return false;
}

template <typename K, typename V>
bool MESH<K, V>::InsertNode(struct Header<K, V>* parent_hdr, struct Header<K, V>* new_hdr, struct Header<K, V>** real_hdr) {
	struct Header<K, V>* prev;
	struct Header<K, V>* cur;
	
	if (SearchSegment(parent_hdr, new_hdr->segment_key, &prev, &cur, false)) {
		*real_hdr = cur;
		return false;
	}
	new_hdr->next = (struct Header<K, V>*)packing(reinterpret_cast<uintptr_t>(cur), power_of_2_);
	prev->next = (struct Header<K, V>*)packing(reinterpret_cast<uintptr_t>(new_hdr), power_of_2_);
	return true;
}

template <typename K, typename V>
bool MESH<K, V>::RetryInsert(SharedAllocator* pool_addr, struct Header<K, V>* target_hdr, HashKey hash_key, K key, V value) {
	struct Header<K, V>* prev_hdr;
	struct Header<K, V>* cur_hdr;
	struct Header<K, V>* next_hdr;
	uint64_t cur_seg;
	bool SMO = false;

	if (SearchSegment(target_hdr, (hash_key >> kShift), &prev_hdr, &cur_hdr, false)) {
		next_hdr = cur_hdr->get_next();
		cur_seg = cur_hdr->seg_slot[cur_hdr->shadow_ptr.load(std::memory_order_acquire)];
		SMO = cur_hdr->InsertKV(pool_addr, hash_key, key, value);
		if (!SMO) {
			return Structual_Modifying_Decision(pool_addr, cur_hdr, next_hdr, cur_seg, hash_key, key, value);
		}
		return true;
	}
	return false;
}

static int CalculateRequiredBits(size_t M) {
	if (M <= 1) return 1;

	int min_bits = 64 - __builtin_clzll(M - 1);
	int target_bits = min_bits + 3; // Tunning parameter

	if (target_bits > 15) target_bits = 15;
	return target_bits;
}

static void AnalyzeBitCounts(const uint32_t hist[8][256], uint32_t cnt[64]) {
	for (int b = 0; b < 64; ++b) cnt[b] = 0;
	for (int bp = 0; bp < 8; ++bp) {
		uint32_t s[8] = {0};
		const uint32_t* H = hist[bp];
		for (int v = 0; v < 256; ++v) {
			if (!H[v]) continue;
			uint32_t h = H[v];
			uint8_t m = (uint8_t)v;
			while (m) {
				s[__builtin_ctz(m)] += h;
				m &= (m - 1);
			}
		}
		for (int i = 0; i < 8; ++i) cnt[bp * 8 + i] = s[i];
	}
}

static void RankBits(const uint32_t cnt[64], size_t total_keys, int sorted_indices[64]) {
	struct BitSc { int b; uint64_t sc; };
	BitSc bitarr[64];

	for (int b = 0; b < 64; ++b) {
		uint64_t twice = ((uint64_t)cnt[b]) << 1;
		uint64_t score = (twice >= total_keys) ? (twice - total_keys) : (total_keys - twice);
		bitarr[b] = {b, score};
	}

	std::sort(bitarr, bitarr + 64, [](const BitSc& a, const BitSc& b) {
		return a.sc < b.sc;
	});
	
	for (int i = 0; i < 64; ++i) {
		sorted_indices[i] = bitarr[i].b;
	}
}

template <int kMaskCand>
static void BuildMasksFromRank(const int sorted_indices[64], int num_bits, uint64_t out_masks[kMaskCand]) {
	if constexpr (kMaskCand == 1) {
		uint64_t m = 0;
		for (int i = 0; i < num_bits; ++i) {
			m |= (1ULL << sorted_indices[i]);
		}
		out_masks[0] = m;
	}
	
	else {
		for (int c = 0; c < kMaskCand; ++c) {
			uint64_t m = 0;
			for (int i = 0; i < num_bits; ++i) {
				int idx = (c + i) % 64;
				m |= (1ULL << sorted_indices[idx]);
			}
			out_masks[c] = m;
		}
	}
}

/* RankBits + BuildMasksFromRank */
template <int kMaskCand>
static void GenerateCandidateMasks(const uint32_t cnt[64], size_t total_keys, int num_bits, uint64_t out_masks[kMaskCand]) {
	struct BitSc { int b; uint64_t sc; };
	BitSc bitarr[64];

	for (int b = 0; b < 64; ++b) {
		uint64_t twice = ((uint64_t)cnt[b]) << 1;
		uint64_t score = (twice >= total_keys) ? (twice - total_keys) : (total_keys - twice);
		bitarr[b] = {b, score};
	}
	std::sort(bitarr, bitarr + 64, [](const BitSc& a, const BitSc& b) { return a.sc < b.sc; });

	for (int c = 0; c < kMaskCand; ++c) {
		uint64_t m = 0;
		for (int i = 0; i < num_bits; ++i) {
			int idx = c + i;
			if (idx >= 64) idx = 63;
			m |= (1ULL << bitarr[idx].b);
		}
		out_masks[c] = m;
	}
}

template <int kMaskCand>
int FindValidMaskForM(const std::vector<uint64_t>& keys, size_t M, uint64_t masks[kMaskCand], uint64_t num_bits) {
	const int PROBE_DIST = 16;
	const int BUCKET_CAP = kNumPairPerBucket;
	const int WINDOW_SIZE = PROBE_DIST / BUCKET_CAP;
	const int MAX_IN_WINDOW = 16;
	const int HARD_LIMIT = 17;

	std::vector<uint16_t> cnts(kMaskCand * M, 0);
	
	bool mask_failed[kMaskCand] = {false};
	int active_masks = kMaskCand;

	size_t N = keys.size();
	size_t i = 0;

	const size_t BATCH_SIZE = 64;

	while (i < N) {
		if (active_masks == 0) return -1;
		size_t batch_end = std::min(i + BATCH_SIZE, N);
		
		for (; i < batch_end; ++i) {
			uint64_t k = keys[i];
#pragma unroll
			for (int s = 0; s < kMaskCand; ++s) {

				if (mask_failed[s]) continue;
				
				uint64_t gathered = extract_bits(k, masks[s]);
				uint64_t virtual_hash = gathered << (64 - num_bits);
				size_t idx = (size_t)(((__uint128_t)virtual_hash * (__uint128_t)M) >> 64);

				uint16_t val = ++cnts[s * M + idx];

				if (val > HARD_LIMIT) {
					mask_failed[s] = true;
				}
			}
		}

		int current_active = 0;
		for (int s = 0; s < kMaskCand; ++s) {
			if (!mask_failed[s]) current_active++;
		}
		active_masks = current_active;
	}

	if (active_masks == 0) return - 1;

	int best_s = -1;
	uint64_t best_variance = UINT64_MAX;
	
	for (int s = 0; s < kMaskCand; ++s) {
		if (mask_failed[s]) continue;

		uint16_t* base = &cnts[s * M];
		int window_sum = 0;
		bool valid = true;
		uint64_t current_sumsq = 0;

		for (int j = 0; j < WINDOW_SIZE; ++j) window_sum += base[j % M];

		for (size_t j = 0; j < M; ++j) {
			if (window_sum > MAX_IN_WINDOW) { valid = false; break; }

			current_sumsq += (uint64_t)base[j] * base[j];

			window_sum -= base[j];
			window_sum += base[(j + WINDOW_SIZE) % M];
		}

		if (valid) {
			if (best_s == -1 || current_sumsq < best_variance) {
				best_s = s;
				best_variance = current_sumsq;
			}
		}
	}
	return best_s;
}

double get_tolerance(double target_LF) {
  if (target_LF <= 0.3) return target_LF;
  if (target_LF >= 0.7) return 1.0;

  double t = (target_LF - 0.3) / 0.4;

  double u = 1.0 - t;
  double u3 = u * u;

  return 0.9 * (1.0 - u3);
}

template <typename K, typename V> 
bool MESH<K, V>::Structual_Modifying_Decision(SharedAllocator* pool_addr, struct Header<K, V>* cur_hdr, struct Header<K, V>* next_hdr, uint64_t cur_seg, HashKey hash_key, K key, V value) {
	uint64_t current_M = GetBucketBit(cur_seg);
	struct Bucket* cur_buckets = (struct Bucket *)get_pointer(cur_seg);
	uint64_t local_depth = GetLocalDepth(reinterpret_cast<uint64_t>(cur_hdr->next.load()));
	uint32_t hist_Total[8][256] = {0};
	uint32_t hist_Move[8][256] = {0};

	std::vector<uint64_t> keys_Total;
	std::vector<uint64_t> keys_Move;
	keys_Total.reserve((current_M + 4) * kNumPairPerBucket);
	keys_Move.reserve((current_M + 4) * kNumPairPerBucket);

	for (int i = 0; i < current_M; ++i) {
		for (int j = 0; j < kNumPairPerBucket; ++j) {
			K k = cur_buckets[i].data[j].key;
			if (k == EMPTY) continue;
#ifndef SYNTHETIC
			k = hash_funcs[0](&cur_buckets[i].data[j].key, sizeof(HashKey), f_seed);
#endif
			keys_Total.push_back(k);
			for(int b=0; b<8; ++b) hist_Total[b][(k >> (b * 8)) & 0xFF]++;

			if ((k >> kShift) & (1 << local_depth)) {
				keys_Move.push_back(k);
				for (int b = 0; b < 8; ++b) hist_Move[b][(k >> (b*8)) & 0xFF]++;
			}
		}
	}

	keys_Total.push_back(hash_key);
	for(int b=0; b<8; ++b) hist_Total[b][(hash_key >> (b * 8)) & 0xFF]++;

	if ((hash_key >> kShift) & (1 << local_depth)) {
		keys_Move.push_back(hash_key);
		for (int b = 0; b < 8; ++b) hist_Move[b][(hash_key >> (b * 8)) & 0xFF]++;
	}

  for (int i = 0; i < kNumPairPerBucket * 4; ++i) {
    K k = cur_hdr->stash[i].key;
    if (k == EMPTY) continue;
#ifndef SYNTHETIC
		k = hash_funcs[0](&cur_hdr->stash[i].key, sizeof(HashKey), f_seed);
#endif
    keys_Total.push_back(k);
    for (int b=0; b<8; ++b) hist_Total[b][(k >> (b * 8)) & 0xFF]++;

    if ((k >> kShift) & (1 << local_depth)) {
      keys_Move.push_back(k);
      for (int b=0; b < 8; ++b) hist_Move[b][(k >> (b*8)) & 0xFF]++;
    } 
  }

	constexpr int kMaskCand = 8;
	uint32_t cnt_Total[64];
	uint32_t cnt_Move[64];
	int prev_req_bits = -1;
	uint64_t masks_Total[1] = {0};
	size_t attempt_limit = 32;
	size_t attempts = 0;

	double kTargetMaxLF = kTargetLF;
	double kTargetMinLF;

	kTargetMinLF = 1.25 * kTargetLF * kTargetLF; // 1.25 is tuning parameter

	if (kTargetMinLF < 1e-6) kTargetMinLF = 1e-6; // Just for prevent floating point exception
	
	size_t N_Total = keys_Total.size();
	size_t N_Move = keys_Move.size();

	// MaxLF and MinLF is user configuration (High MaxLF = memory efficient, Low MaxLF = performance)
	size_t start_M = (size_t)ceil((double)N_Total / (kNumPairPerBucket * kTargetMaxLF));
	size_t max_M = (size_t)ceil((double)N_Total / (kNumPairPerBucket * kTargetMinLF));

	size_t hard_max_M = 1ULL << kMaxBucketBit;
	size_t hard_min_M = 1ULL << kMinBucketBit;

	if (start_M < hard_min_M) start_M = hard_min_M; 
	if (max_M > hard_max_M) max_M = hard_max_M; 

	// Mitigate resizing frequency
	if (start_M >= current_M) {
		// GROW: margin = natural steady-state growth ratio (1/LF - 1)
		size_t margin = (size_t)(current_M * (1.0 / kTargetMaxLF - 1.0));
		if (start_M == hard_max_M || (start_M - current_M) <= margin) {
			goto SPLIT;
		}
	} else {
		// SHRINK: tight 20% to accurately reclaim over-allocated memory
		size_t margin = current_M * 0.2;
		if ((current_M - start_M) <= margin) {
			goto SPLIT;
		}
	}

	AnalyzeBitCounts(hist_Total, cnt_Total);

	int sorted_bits[64];
	RankBits(cnt_Total, N_Total, sorted_bits);

	for (size_t M = start_M; M <= max_M; ++M) {
		attempts++;
		if (attempts > attempt_limit) break;

		int req_bits = CalculateRequiredBits(M);
		if (req_bits != prev_req_bits) {
			BuildMasksFromRank<kMaskCand>(sorted_bits, req_bits, masks_Total);
			prev_req_bits = req_bits;
		}

		int best = FindValidMaskForM<kMaskCand>(keys_Total, M, masks_Total, req_bits);
		if (best != -1) {
			return SegmentResizing(pool_addr, cur_hdr, next_hdr, cur_seg, hash_key, key, value, M, masks_Total[best]);
		}
	}

SPLIT:
	AnalyzeBitCounts(hist_Move, cnt_Move);

	int sorted_bits_Split[64];
	RankBits(cnt_Move, N_Move, sorted_bits_Split);

	// In the case of Split, a certain amount of free space is left in the target load factor.
	// Normalize 0.7 - 0.3 into 1 - 0 (0.7 is ideally maximum load factor)
	double kTolerance = get_tolerance(kTargetLF);
	size_t start_M_Split = (size_t)ceil((double)N_Move / (kNumPairPerBucket * kTargetMaxLF * kTolerance)); 
	size_t max_M_Split = (size_t)ceil((double)N_Move / (kNumPairPerBucket * kTargetMinLF * kTolerance * 0.85));

	if (start_M_Split < hard_min_M) start_M_Split = hard_min_M;
	if (max_M_Split > hard_max_M) start_M_Split = hard_max_M;

	int prev_split_bits = -1;
	uint64_t smart_masks_Split[1] = {0};

	for (size_t M = start_M_Split; M <= max_M_Split; ++M) {
		int split_req_bits = CalculateRequiredBits(M);
		if (split_req_bits != prev_split_bits) {
			BuildMasksFromRank<kMaskCand>(sorted_bits_Split, split_req_bits, smart_masks_Split);
			prev_split_bits = split_req_bits;
		}

		int best = FindValidMaskForM<kMaskCand>(keys_Move, M, smart_masks_Split, split_req_bits);
		if (best != -1) {
			return SegmentSplit(pool_addr, current_M, cur_hdr, next_hdr, hash_key, key, value, smart_masks_Split[best], M);
		}
	}
	uint64_t fallback_M = current_M; // Same size with current segment
	uint64_t max_size = 1ULL << kMaxBucketBit;
	uint64_t min_size = 1ULL << kMinBucketBit;
	if (fallback_M > max_size) fallback_M = max_size;
	else if (fallback_M < min_size) fallback_M = min_size;

	int split_req_bits = CalculateRequiredBits(fallback_M);
	uint64_t masks_Split[kMaskCand];
	GenerateCandidateMasks<kMaskCand>(cnt_Move, N_Move, split_req_bits, masks_Split);

  int best = FindValidMaskForM<kMaskCand>(keys_Move, current_M, masks_Split, split_req_bits);
  if (best != -1) {
		return SegmentSplit(pool_addr, current_M, cur_hdr, next_hdr, hash_key, key, value, masks_Split[best], fallback_M);
	} else {
		return SegmentSplit(pool_addr, current_M, cur_hdr, next_hdr, hash_key, key, value, NO_MASK, fallback_M);
	}
}

template <typename K, typename V>
bool MESH<K, V>::SegmentResizing(SharedAllocator* pool_addr, struct Header<K, V>* cur_hdr, struct Header<K, V>* next_hdr, uint64_t cur_seg, HashKey hash_key, K key, V value, uint64_t resize_degree, uint64_t mask) {
	struct Bucket* cur_buckets = reinterpret_cast<struct Bucket *>(get_pointer(cur_seg));
	struct Bucket* new_buckets = nullptr;

	uint64_t cur_ptr = cur_hdr->shadow_ptr.load(std::memory_order_acquire);
	if (cur_hdr->mask_slot[cur_ptr ^ 1] != 0) {
		bool ret = cur_hdr->InsertKV(pool_addr, hash_key, key, value);
		if (!ret) {
			return SegmentSplit(pool_addr, GetBucketBit(cur_hdr->seg_slot[cur_ptr]), cur_hdr, next_hdr, hash_key, key, value, NO_MASK, 1 << kMinBucketBit);
		} else { return ret; }
	}

	uint64_t segment_length = GetBucketBit(cur_seg);
	new_buckets = (struct Bucket *)pool_addr->allocate(sizeof(struct Bucket) * resize_degree, true);
	for (int i = 0; i < resize_degree; ++i) {
		new_buckets[i].initialize();
	}
	uint64_t new_segment = packing_segment(reinterpret_cast<uintptr_t>(new_buckets), resize_degree);
	
	uint64_t next_ptr = cur_ptr ^ 1;
	uint64_t expected_mask = 0;
	uint64_t expected_seg = 0;
	if (mask == NO_MASK) {
		mask = UINT64_MAX;
	}

	if (cur_seg != cur_hdr->seg_slot[cur_ptr]) {
		return RetryInsert(pool_addr, cur_hdr, hash_key, key, value);
	}

	if (cur_hdr->mask_slot[next_ptr].compare_exchange_weak(expected_mask, mask, std::memory_order_release, std::memory_order_relaxed)) {
		cur_hdr->seg_slot[next_ptr].store(new_segment);
		cur_hdr->shadow_ptr.store(next_ptr, std::memory_order_release);
	} else{
		return RetryInsert(pool_addr, cur_hdr, hash_key, key, value);
	}
	
	pool_addr->persist((char *)cur_hdr, sizeof(struct Header <K, V>));

	/* Rehashing */
	bool ret = false;
	V expected_value = nullptr;
	int j = 0;
	for (int i = 0; i < segment_length; ++i) {
		for (j = 0; j < kNumPairPerBucket; ++j) {
			expected_value = nullptr;
			K target_key = __atomic_load_n(&(cur_buckets[i].data[j].key), __ATOMIC_RELAXED);
			if (target_key == EMPTY) { continue; }
			else {
#ifdef SYNTHETIC
				HashKey target_hash = (uint64_t)target_key;
#else
				HashKey target_hash = hash_funcs[0](&target_key, sizeof(HashKey), f_seed);
#endif
				V target_value = __atomic_load_n(&(cur_buckets[i].data[j].value), __ATOMIC_RELAXED);
				if (nullptr == target_value) {
					if (__atomic_load_n(&(cur_buckets[i].data[j].key), __ATOMIC_RELAXED) == EMPTY) {
						continue; 
					}
					if (CAS(&cur_buckets[i].data[j].value, &expected_value, REHASHED)) {
						continue;
					} else {
						j = j - 1;
						continue;
					}
				}
				ret = cur_hdr->InsertKV(pool_addr, target_hash, target_key, target_value);
				if (!ret) {
					RetryInsert(pool_addr, cur_hdr, target_hash, target_key, target_value);
				}
			}
		}
		__atomic_add_fetch(&cur_hdr->dbl_rsh_idx, 1, __ATOMIC_RELAXED);
	}

	for (int i = 0; i < kNumPairPerBucket * 4; i++) {
		expected_value = nullptr;
		K target_key = __atomic_load_n(&cur_hdr->stash[i].key, __ATOMIC_RELAXED);
		if (target_key == EMPTY) { continue; }
		else {
#ifdef SYNTHETIC
			HashKey target_hash = (uint64_t)target_key;
#else
			HashKey target_hash = hash_funcs[0](&target_key, sizeof(HashKey), f_seed);
#endif
			V target_value = __atomic_load_n(&cur_hdr->stash[i].value, __ATOMIC_RELAXED);
			if (nullptr == target_value) {
				if (__atomic_load_n(&cur_hdr->stash[i].key, __ATOMIC_RELAXED) == EMPTY) {
					continue;
				}
				if (CAS(&cur_hdr->stash[i].value, &expected_value, REHASHED)) {
					continue;
				} else {
					j = j - 1;
					continue;
				}
			}
			ret = cur_hdr->InsertKV(pool_addr, target_hash, target_key, target_value);
			if (!ret) {
				RetryInsert(pool_addr, cur_hdr, target_hash, target_key, target_value);
			}
		}
	}
	cur_hdr->seg_slot[cur_ptr].store(0ULL, std::memory_order_release);
	cur_hdr->mask_slot[cur_ptr].store(0ULL, std::memory_order_release);
	pool_addr->persist((char *)cur_hdr, sizeof(struct Header<K, V>));

	ret = cur_hdr->InsertKV(pool_addr, hash_key, key, value);
	if (!ret) {
		RetryInsert(pool_addr, cur_hdr, hash_key, key, value);
	}
	return true;
}

template <typename K, typename V>
	bool MESH<K, V>::SegmentSplit(SharedAllocator* pool_addr, uint64_t bucket_bit, struct Header<K, V>* cur_hdr, struct Header<K, V>* next_hdr, HashKey hash_key, K key, V value, uint64_t mask, uint64_t new_bucket_bit) {
		struct Header<K, V>* split_hdr = nullptr;
		uint16_t local_depth = GetLocalDepth(reinterpret_cast<uint64_t>(cur_hdr->next.load()));
		auto rehash_mask = 1 << local_depth;

		/* Split Segment initialization */
		split_hdr = (struct Header<K, V>* )pool_addr->allocate(sizeof(struct Header<K, V>), true);
		split_hdr->initialize(pool_addr, bucket_allocator, cur_hdr->segment_key | rehash_mask, local_depth + 1, new_bucket_bit, mask);
		split_hdr->next = (struct Header<K, V>* )packing(reinterpret_cast<uint64_t>(next_hdr), local_depth + 1);

		/* Update next header point and write depth atomically */
		struct Header<K, V>* expected_segment = reinterpret_cast<struct Header<K, V>* >(packing(reinterpret_cast<uint64_t>(next_hdr), local_depth));
		if (!(cur_hdr->next.compare_exchange_weak(expected_segment, 
			reinterpret_cast<struct Header<K, V> *>(packing(reinterpret_cast<uint64_t>(split_hdr), local_depth + 1)), 
			std::memory_order_release, std::memory_order_relaxed))) {
			return RetryInsert(pool_addr, cur_hdr, hash_key, key, value);
		}

		uint64_t cur_seg = cur_hdr->seg_slot[cur_hdr->shadow_ptr.load(std::memory_order_acquire)];
		struct Bucket* cur_buckets = reinterpret_cast<struct Bucket *>(get_pointer(cur_seg));
		bucket_bit = GetBucketBit(cur_seg);
		uint64_t bucket_length = bucket_bit;
		pool_addr->persist((char *)split_hdr, sizeof(struct Header<K, V>));
		pool_addr->persist((char *)cur_hdr, sizeof(struct Header<K, V>));
		rehash_mask = rehash_mask << 1;

		bool ret = false;
		V expected_value = nullptr;
		int j = 0;
		HashKey new_key = split_hdr->segment_key;
		for (int i = 0; i < bucket_length; ++i) {
			for (j = 0; j < kNumPairPerBucket; ++j) {
				expected_value = nullptr;
				K target_key = __atomic_load_n(&(cur_buckets[i].data[j].key), __ATOMIC_RELAXED);
				if (target_key == EMPTY) { continue; }
				else {
#ifdef SYNTHETIC
					HashKey target_hash = (uint64_t)target_key;
#else
					HashKey target_hash = hash_funcs[0](&target_key, sizeof(HashKey), f_seed);
#endif
					if (((target_hash >> kShift) & (rehash_mask - 1)) == new_key) {
						V target_value = __atomic_load_n(&(cur_buckets[i].data[j].value), __ATOMIC_RELAXED);
						if (nullptr == target_value) {
							if (__atomic_load_n(&(cur_buckets[i].data[j].key), __ATOMIC_RELAXED) == EMPTY) {
								continue;
							}
							if (CAS(&cur_buckets[i].data[j].value, &expected_value, REHASHED)) {
								continue;
							} else {
								j = j - 1; // Retry this entry
								continue; 
							}
						}
						ret = split_hdr->InsertKV(pool_addr, target_hash, target_key, target_value);
						if (!ret) {
							RetryInsert(pool_addr, split_hdr, target_hash, target_key, target_value);
						}
						__atomic_store_n(&cur_buckets[i].data[j].key, EMPTY, __ATOMIC_RELEASE);
						__atomic_store_n(&cur_buckets[i].data[j].value, nullptr, __ATOMIC_RELEASE);
					}
				}
			}
			__atomic_add_fetch(&cur_hdr->spl_rsh_idx, 1, __ATOMIC_RELAXED);
		}
		for (int i = 0; i < kNumPairPerBucket * 4; i++) {
			expected_value = nullptr;
			K target_key = __atomic_load_n(&cur_hdr->stash[i].key, __ATOMIC_RELAXED);
			if (target_key == EMPTY) { continue; }
			else {
#ifdef SYNTHETIC
				HashKey target_hash = (uint64_t)target_key;
#else
				HashKey target_hash = hash_funcs[0](&target_key, sizeof(HashKey), f_seed);
#endif
				if (((target_hash >> kShift) & (rehash_mask - 1)) == new_key) {
					V target_value = __atomic_load_n(&cur_hdr->stash[i].value, __ATOMIC_RELAXED);
					if (nullptr == target_value) {
						if (__atomic_load_n(&cur_hdr->stash[i].key, __ATOMIC_RELAXED) == EMPTY) {
							continue;
						}
						if (CAS(&cur_hdr->stash[i].value, &expected_value, REHASHED)) {
							continue;
						} else {
							j = j - 1;
							continue;
						}
					}
					ret = split_hdr->InsertKV(pool_addr, target_hash, target_key, target_value);
					if (!ret) {
						RetryInsert(pool_addr, split_hdr, target_hash, target_key, target_value);
					}
					__atomic_store_n(&cur_hdr->stash[i].key, EMPTY, __ATOMIC_RELEASE);
					__atomic_store_n(&cur_hdr->stash[i].value, nullptr, __ATOMIC_RELEASE);
					cur_hdr->fingerprints[i] = 0;
					// We don't need to persist invalid slot. If system crush, we can recover from rehash depth and local depth comparison
				}
			}
		}
		/* Unset Rehash Count */
		__atomic_add_fetch(&cur_hdr->rehash_depth, 1, __ATOMIC_RELAXED);
		
		if (((hash_key >> kShift) & (rehash_mask - 1)) == new_key) {
			ret = split_hdr->InsertKV(pool_addr, hash_key, key, value);
			if (!ret) { 
				RetryInsert(pool_addr, split_hdr, hash_key, key, value); 
			}
		} else {
			ret = cur_hdr->InsertKV(pool_addr, hash_key, key, value);
			if (!ret) {
				RetryInsert(pool_addr, cur_hdr, hash_key, key, value); 
			}
		}

		pool_addr->persist((char *)cur_hdr, sizeof(struct Header<K, V>));
		size_t global_depth = __atomic_load_n(&power_of_2_, __ATOMIC_RELAXED);
		Directory_Update(pool_addr, split_hdr);
		if (global_depth < (local_depth + 1)) {
			/* Need Directory Expansion (Act like doubling) */
			if (CAS(&power_of_2_, &global_depth, global_depth + 1)) {
				assert(segment_size() <= kMaxSegmentSize);
			}
		}
		return true;
	}

	template <typename K, typename V>
	void MESH<K, V>::Directory_Update(SharedAllocator* pool_addr, struct Header<K, V>* split_hdr) {
		SegmentIndex segment_index = split_hdr->segment_key;
		
		int level = 1;
		struct Directory* directories = rootDir_;
		while (level++ <= kMaxLevel - 2) {
			struct Directory& cur_directories = directories[(segment_index / static_cast<DirectoryIndex>(pow(
				kDirectorySize, kMaxLevel - level + 1))) % kDirectorySize];
			struct Directory* sub_directories = cur_directories.get_sub_directories();
			if (nullptr == sub_directories) {
				sub_directories = NewDirectories(pool_addr);
				void* expected = nullptr;
				if (!__atomic_compare_exchange_n(&cur_directories.data, &expected, sub_directories,
					false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
					sub_directories = static_cast<struct Directory *>(expected);
				}
			}
			directories = sub_directories;
		}
		struct Directory& cur_directory = directories[(segment_index / kDirectorySize) % kDirectorySize];
		Header_ptr* segments = cur_directory.get_sub_segments();
		if (nullptr == segments) {
			segments = NewHeaderPtr(pool_addr);
			void *expected = nullptr;
			if (!__atomic_compare_exchange_n(&cur_directory.data, &expected, segments, 
				false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
				segments = static_cast<Header_ptr* >(expected);
			}
		}
		void* expected = nullptr;
		__atomic_compare_exchange_n(&segments[segment_index % kDirectorySize], &expected, split_hdr, 
			false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	}

	template <typename K, typename V>
	void MESH<K, V>::FindAnyway(K search_key) {
		std::cout << "[FindAnyway]" << std::endl;
		/* Traverse from head segment to tail segment */
		int level = 1;
		struct Directory* directories = rootDir_;
		while (level++ <= kMaxLevel - 2) {
			struct Directory* sub_directories;
			sub_directories = (struct Directory *)directories[0].data;
			directories = sub_directories;
		}
		Header_ptr* header_ptr = (Header_ptr* )directories[0].data;

		struct Header<K, V>* head_segment = (struct Header<K, V> *)header_ptr[0];
		struct Header<K, V>* cur_segment = head_segment;

		while (cur_segment != nullptr) {
			uint16_t bucket_length = GetBucketBit(cur_segment->seg_slot[cur_segment->shadow_ptr]);
			struct Bucket* cur_buckets = reinterpret_cast<struct Bucket *>(get_pointer(cur_segment->seg_slot[cur_segment->shadow_ptr]));
			for (int i = 0; i < bucket_length; ++i) {
				for (int j = 0; j < kNumPairPerBucket; ++j) {
					K targetKey = __atomic_load_n(&cur_buckets[i].data[j].key, __ATOMIC_RELAXED);
					if (targetKey == search_key) {
						std::cout << "[FindAnyway] Search Key: " << std::bitset<64>(search_key) << std::endl;
						std::cout << "[FindAnyway] Segment Key: " << std::bitset<64>(cur_segment->segment_key) << std::endl;
						std::cout << "[FindAnyway] Local Depth: " << GetLocalDepth(reinterpret_cast<uint64_t>(cur_segment->next.load())) << std::endl;
						std::cout << "[FindAnyway] Bucket Index: " << i << std::endl << std::endl;
						return;
					}
				}
			}
			cur_segment = cur_segment->get_next();
		}
		std::cout << "[FindAnyway] Data Disappear" << std::endl << std::endl;
		return;
	}

template <typename K, typename V>
float MESH<K, V>::Utilization(void) {
		size_t data_count = 0;
		size_t node_count = 0;

		/* Traverse from head segment to tail segment */
		int level = 1;
		struct Directory* directories = rootDir_;
		while (level++ <= kMaxLevel - 2) {
			struct Directory* sub_directories;
			sub_directories = (struct Directory *)directories[0].data;
			directories = sub_directories;
		}
		Header_ptr* header_ptr = (Header_ptr* )directories[0].data;

		struct Header<K, V>* head_segment = (struct Header<K, V> *)header_ptr[0];
		struct Header<K, V>* cur_segment = head_segment;
		while (cur_segment != nullptr) {
			uint16_t current_M = GetBucketBit(cur_segment->seg_slot[cur_segment->shadow_ptr]);
			struct Bucket* cur_buckets = reinterpret_cast<struct Bucket *>(get_pointer(cur_segment->seg_slot[cur_segment->shadow_ptr]));
			node_count += ((current_M+4) * kNumPairPerBucket);
			for (int i = 0; i < current_M; ++i) {
				for (int j = 0; j < kNumPairPerBucket; ++j) {
					K targetKey = __atomic_load_n(&cur_buckets[i].data[j].key, __ATOMIC_RELAXED);
					if (targetKey != EMPTY) { data_count += 1; }
					else { continue; }
				}
			}
			for (int i = 0; i < 4 * kNumPairPerBucket; ++i) {
				K targetKey = __atomic_load_n(&cur_segment->stash[i].key, __ATOMIC_RELAXED);
				if (targetKey != EMPTY) { data_count += 1; }
				else { continue; }
			}
			cur_segment = cur_segment->get_next();
		}
		float LF = (double)data_count / node_count;
		return LF;
	}

template <typename K, typename V>
float MESH<K, V>::Memory_Usage(void) {
		Directory* directories = rootDir_;
		Directory* node_stack[kMaxLevel];
		int	entry_stack[kMaxLevel];

		int entry_idx = 0;
		int directory_level = 0;
		size_t total_bytes = 0;

		while (true) {
			if (entry_idx >= kDirectorySize) {
				if (directory_level == 0) break; 
				directories = node_stack[directory_level - 1];
				entry_idx   = entry_stack[directory_level - 1] + 1; 
				node_stack[directory_level - 1] = nullptr;          
				entry_stack[directory_level - 1] = 0;
				--directory_level;
				continue;
			}


			if (entry_idx == 0) {
				/* To include directory usage, enable this code */
				//total_bytes += sizeof(uintptr_t) * kDirectorySize;
				if (directory_level == kMaxLevel - 2) {
					for (int i = 0; i < kDirectorySize; ++i) {
						Header_ptr* header_ptr = (Header_ptr*)directories[i].data;
						if (header_ptr != nullptr) {
							/* To include directory usage, enable this code */
							//total_bytes += sizeof(uintptr_t) * kDirectorySize; 
						}
					}
					if (directory_level == 0) break; 
					directories = node_stack[directory_level - 1];
					entry_idx   = entry_stack[directory_level - 1] + 1;
					node_stack[directory_level - 1] = nullptr;
					entry_stack[directory_level - 1] = 0;
					--directory_level;
					continue;
				}
			}

			if (directories[entry_idx].data != nullptr) {
				Directory* sub_directories = (Directory*)directories[entry_idx].data;
				node_stack[directory_level] = directories;  // push
				entry_stack[directory_level] = entry_idx;
				directories = sub_directories;
				entry_idx   = 0;
				++directory_level;
			} else {
				++entry_idx;
			}

			if (entry_idx == kDirectorySize) {
				if (directory_level == 0) break;
				directories = node_stack[directory_level - 1];
				entry_idx = entry_stack[directory_level - 1] + 1;
				node_stack[directory_level] = nullptr;
				entry_stack[directory_level] = 0;
				--directory_level;
			}
		}

		int level = 1;
    directories = rootDir_;
    while (level++ <= kMaxLevel - 2) {
      struct Directory* sub_directories;
      sub_directories = (struct Directory *)directories[0].data;
      directories = sub_directories;
    }
    Header_ptr* header_ptr = (Header_ptr* )directories[0].data;

    struct Header<K, V>* head_segment = (struct Header<K, V> *)header_ptr[0];
    struct Header<K, V>* cur_segment = head_segment;
    while (cur_segment != nullptr) {
      uint16_t current_M = GetBucketBit(cur_segment->seg_slot[cur_segment->shadow_ptr]);
      struct Bucket* cur_buckets = reinterpret_cast<struct Bucket *>(get_pointer(cur_segment->seg_slot[cur_segment->shadow_ptr]));
#ifdef STASH
			total_bytes += (current_M + 4) * kNumPairPerBucket * sizeof(Pair);
#else
			total_bytes += current_M * kNumPairPerBucket * sizeof(Pair);
#endif
      cur_segment = cur_segment->get_next();
    }

    return total_bytes / (1024.0 * 1024.0);
}

