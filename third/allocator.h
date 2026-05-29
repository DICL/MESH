
// Copyright (c) Simon Fraser University & The Chinese University of Hong Kong.
// All rights reserved.
// Licensed under the MIT license.
#pragma once
#include <sys/mman.h>

#include "epoch/garbage_list.h"
#include "../util/allocator/SharedAllocator.h"
#include "../util/hash.h"
#include "x86intrin.h"

static const char* layout_name = "hashtable";
static const constexpr uint64_t pool_addr = 0x5f0000000000;
using Value_t = size_t;
constexpr Value_t DEFAULT = UINT64_MAX;
#define CAS(_p, _u, _v)                                             \
  (__atomic_compare_exchange_n(_p, _u, _v, false, __ATOMIC_ACQUIRE, \
                               __ATOMIC_ACQUIRE))
const size_t INVALID = -1UL;  // 11111...111
const size_t NONE = 0;
const size_t SENTINEL = -2UL;  // 11111...110
using namespace very_pm;
typedef void (*DestroyCallback)(void* callback_context, void* object);
#ifdef SYNTHETIC
static size_t hash_func(size_t k, size_t _len = 8,
                        size_t _seed = static_cast<size_t>(0xc70f6907UL)) {
	return k;
}

static size_t hash_func2(size_t k, size_t _len = 8,
                        size_t _seed = static_cast<size_t>(0xc70f6907UL)) {
  auto _ptr = reinterpret_cast<void*>(&k);
  return hash_funcs[HASH_IDX](_ptr, _len, _seed);
}
#else
static size_t hash_func(size_t k, size_t _len = 8,
                        size_t _seed = static_cast<size_t>(0xc70f6907UL)) {
  auto _ptr = reinterpret_cast<void*>(&k);
  return hash_funcs[HASH_IDX](_ptr, _len, _seed);
}
#endif
struct string_key {
  int length;
  char* key;
};
struct Allocator {
 public:
#ifdef PMEM
  static void Initialize(const char* pool_name, size_t pool_size,
                         const int *numa_nodes = nullptr, int num_nodes = 0) {
    instance_ = new Allocator(pool_name, pool_size, numa_nodes, num_nodes);
#ifdef FSDAX
    instance_->epoch_manager_.Initialize();
    instance_->garbage_list_.Initialize(&instance_->epoch_manager_,
                                        instance_->pm_pool_, 1024 * 8);
    std::cout << "pool opened at: " << std::hex << instance_->pm_pool_
              << std::dec << std::endl;
#endif
		std::cout << "instance _" << instance_ << std::endl;
  }

  static void Close_pool() {
    pmemobj_close(instance_->pm_pool_);
    // delete instance_;
  }

  static void ReInitialize_test_only(const char* pool_name, size_t pool_size) {
    pmemobj_close(instance_->pm_pool_);
    delete instance_;
    Allocator::Initialize(pool_name, pool_size);
  }

  Allocator(const char* pool_name, size_t pool_size,
            const int *numa_nodes = nullptr, int num_nodes = 0) {
#ifdef FSDAX
    if (!FileExists(pool_name)) {
      pm_pool_ = pmemobj_create_addr(pool_name, layout_name, pool_size,
                                     CREATE_MODE_RW, (void*)pool_addr);
      return;
    }
    /* Need to open an existing persistent pool */
    pm_pool_ = pmemobj_open_addr(pool_name, layout_name, (void*)pool_addr);
#elif defined(DEVDAX)
    shared_pool_ = new SharedAllocator(pool_size, numa_nodes, num_nodes);
    std::cout << "pool opened at: " << shared_pool_ << " with " << num_nodes << " numa nodes" << std::endl;
		//pmem2_persist_fn persist_fn = pmem2_get_persist_fn(shared_pool_->get_map());
		//persist_fn(shared_pool_, sizeof(SharedAllocator));
#endif
  }

  PMEMobjpool* pm_pool_{nullptr};
  static SharedAllocator* shared_pool_;
  EpochManager epoch_manager_{};
  GarbageList garbage_list_{};

  static Allocator* instance_;
  static Allocator* Get() { 
		std::cout << "GET(): " << instance_ << std::endl;
  	return instance_; }

  /* Must ensure that this pointer is in persistent memory*/
  static void Allocate(void** ptr, uint32_t alignment, size_t size,
                       int (*alloc_constr)(PMEMobjpool* pool, void* ptr,
                                           void* arg),
                       void* arg) {
    TX_BEGIN(instance_->pm_pool_) {
      pmemobj_tx_add_range_direct(ptr, sizeof(*ptr));
      *ptr = pmemobj_direct(pmemobj_tx_alloc(size, TOID_TYPE_NUM(char)));
      alloc_constr(instance_->pm_pool_, *ptr, arg);
    }
    TX_ONABORT {}
    TX_END
  }
///////////////////////////// MODIFY START ////////////////////////////
  static void Allocate(void** ptr, uint32_t alignment, size_t size,
											 int (*alloc_constr)(SharedAllocator* pool, void* ptr,
																					 void* arg),
											 void* arg) {
		*ptr = instance_->shared_pool_->allocate(size);
		alloc_constr(instance_->shared_pool_, *ptr, arg);
	}

	static void Allocate(void** ptr, uint32_t alignment, size_t size,
                       int (*alloc_constr)(SharedAllocator* pool, void* ptr,
                                           void* arg),
                       void* arg, bool pool) {
    *ptr = instance_->shared_pool_->allocate(size, pool);
    alloc_constr(instance_->shared_pool_, *ptr, arg);
  }
///////////////////////////// MODIFY END //////////////////////////////

  static void Allocate(PMEMoid* pm_ptr, uint32_t alignment, size_t size,
                       int (*alloc_constr)(PMEMobjpool* pool, void* ptr,
                                           void* arg),
                       void* arg) {
    auto ret = pmemobj_alloc(instance_->pm_pool_, pm_ptr, size,
                             TOID_TYPE_NUM(char), alloc_constr, arg);
  }

  static void* GetRoot(size_t size) {
#ifdef FSDAX
    return pmemobj_direct(pmemobj_root(instance_->pm_pool_, size));
#elif defined(DEVDAX)
		return shared_pool_->get_base();
#endif
		return nullptr;
  }

  static void Persist(void* ptr, size_t size) {
#ifdef FSDAX
    pmemobj_persist(instance_->pm_pool_, ptr, size);
#elif DEVDAX
		shared_pool_->persist((char *)ptr, size);
#endif
  }

  static void NTWrite64(uint64_t* ptr, uint64_t val) {
    _mm_stream_si64((long long*)ptr, val);
  }

  static void NTWrite32(uint32_t* ptr, uint32_t val) {
    _mm_stream_si32((int*)ptr, val);
  }

  static PMEMobjpool* GetPool() { return instance_->pm_pool_; }

#endif
////////////////////////// MODIFY END //////////////////i/////////

  static void Allocate(void** ptr, uint32_t alignment, size_t size) {
    posix_memalign(ptr, alignment, size);
  }

  /*Must ensure that this pointer is in persistent memory*/
  static void ZAllocate(void** ptr, uint32_t alignment, size_t size) {
#ifdef PMEM
	#ifdef FSDAX
    TX_BEGIN(instance_->pm_pool_) {
      pmemobj_tx_add_range_direct(ptr, sizeof(*ptr));
      *ptr = pmemobj_direct(pmemobj_tx_zalloc(size, TOID_TYPE_NUM(char)));
    }
    TX_ONABORT {}
    TX_END
	#else
    posix_memalign(ptr, alignment, size);
		memset(*ptr, 0, size);
	#endif
#endif
  }

  static void ZAllocate(PMEMoid* pm_ptr, uint32_t alignment, size_t size) {
    auto ret =
        pmemobj_zalloc(instance_->pm_pool_, pm_ptr, size, TOID_TYPE_NUM(char));

    if (ret) {
      std::cout << "Allocation size = " << size << std::endl;
    }
  }

  static void DefaultCallback(void* callback_context, void* ptr) {
#ifdef PMEM
	#ifdef FSDAX
    auto oid_ptr = pmemobj_oid(ptr);
    TOID(char) ptr_cpy;
    TOID_ASSIGN(ptr_cpy, oid_ptr);
    POBJ_FREE(&ptr_cpy);
	#else
    free(ptr);
	#endif
#endif
  }

  static void Free(void* ptr, DestroyCallback callback = DefaultCallback,
                   void* context = nullptr) {
    instance_->garbage_list_.Push(ptr, callback, context);
  }

  static void Free(GarbageList::Item* item, void* ptr,
                   DestroyCallback callback = DefaultCallback,
                   void* context = nullptr) {
    item->SetValue(ptr, instance_->epoch_manager_.GetCurrentEpoch(), callback,
                   context);
  }

  static EpochGuard AquireEpochGuard() {
    return EpochGuard{&instance_->epoch_manager_};
  }

  static void Protect() { instance_->epoch_manager_.Protect(); }

  static void Unprotect() { instance_->epoch_manager_.Unprotect(); }

  static GarbageList::Item* ReserveItem() {
    return instance_->garbage_list_.ReserveItem();
  }

  static void ResetItem(GarbageList::Item* mem) {
    instance_->garbage_list_.ResetItem(mem);
  }

  static void EpochRecovery() {
    instance_->garbage_list_.Recovery(&instance_->epoch_manager_,
                                      instance_->pm_pool_);
  }
};

#ifdef PMEM
Allocator* Allocator::instance_ = nullptr;
SharedAllocator* Allocator::shared_pool_ = nullptr;
#endif
