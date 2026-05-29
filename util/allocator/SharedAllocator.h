#ifndef SHAREDALLOCATOR_H
#define SHAREDALLOCATOR_H

#include "Allocator.h"
#include <atomic>

class SharedAllocator : public UserAllocator {
public:
	SharedAllocator(size_t pool_size, const int* numa_nodes, int num_nodes);
	~SharedAllocator() override;

	void* allocate(size_t size, bool pool) override;
	void* allocate(size_t size) override;
	void deallocate(void* ptr, size_t size) override;

	void set_offset(size_t);

private:
	std::atomic<size_t> offset;
	// added for per-thread pool allocation
	struct ThreadPoolCache {
		char* base = nullptr;
		size_t capacity = 0;
		size_t local_offset = 0;
	};

	static thread_local ThreadPoolCache thread_pool_cache_;
	static constexpr size_t kThreadPoolChunkSize = 64 * 1024; // 64KB

	static inline size_t align_up(size_t v, size_t alignment) {
		return (v + alignment - 1) & ~(alignment - 1);
	}

	void refill_thread_pool(size_t chunk_size);

public:
	void* allocate_thread_pool(size_t size, bool pool);
};
#endif
SharedAllocator::SharedAllocator(size_t pool_size, const int* numa_nodes, int num_nodes) 
: UserAllocator(pool_size, numa_nodes, num_nodes), offset(0) {
//	memset(mem_pool, 0, pool_size);
}

SharedAllocator::~SharedAllocator() {}
thread_local SharedAllocator::ThreadPoolCache SharedAllocator::thread_pool_cache_;

void SharedAllocator::set_offset(size_t new_offset) {
	offset.store(new_offset);
}

void SharedAllocator::refill_thread_pool(size_t chunk_size) {
	size_t current_offset, aligned_offset, new_offset;
	const size_t alignment = 8;

	chunk_size = align_up(chunk_size, alignment);

	do {
		current_offset = offset.load(std::memory_order_relaxed);
		aligned_offset = align_up(current_offset, alignment);
		new_offset = aligned_offset + chunk_size;

		if (new_offset > pool_size) {
			throw std::runtime_error("Out of memory in shared thread pool");
		}
	} while (!offset.compare_exchange_weak(
		current_offset, new_offset,
		std::memory_order_acq_rel,
		std::memory_order_relaxed));

	thread_pool_cache_.base = (char*)mem_pool + aligned_offset;
	thread_pool_cache_.capacity = chunk_size;
	thread_pool_cache_.local_offset = 0;
}

void* SharedAllocator::allocate(size_t size, bool pool) {
	size_t current_offset, new_offset;
	const size_t alignment = 8;

	do {
		current_offset = offset.load();
		size_t aligned_offset = (current_offset + alignment - 1) & ~(alignment - 1);
		new_offset = aligned_offset + size;

		if (new_offset > pool_size) {
			throw std::runtime_error("Out of memory in shared pool");
		}
	} while (!offset.compare_exchange_weak(current_offset, new_offset));
	//std::cout << (uintptr_t)mem_pool << " " << ((uintptr_t)mem_pool + current_offset) << std::endl;
	return (void *)((uintptr_t)mem_pool + current_offset);
}

void* SharedAllocator::allocate_thread_pool(size_t size, bool pool) {
	if (size == 0) {
		throw std::runtime_error("Invalid allocation size");
	}

	const size_t alignment = 8;
	size = align_up(size, alignment);

	// fast path: allocate from this thread's local chunk
	size_t aligned_local_offset =
		align_up(thread_pool_cache_.local_offset, alignment);

	if (thread_pool_cache_.base != nullptr &&
		aligned_local_offset + size <= thread_pool_cache_.capacity) {
		void* ret = (void*)(thread_pool_cache_.base + aligned_local_offset);
		thread_pool_cache_.local_offset = aligned_local_offset + size;
		return ret;
	}

	// slow path: get a new chunk from the original shared pool
	refill_thread_pool(std::max(kThreadPoolChunkSize, size));

	aligned_local_offset =
		align_up(thread_pool_cache_.local_offset, alignment);

	if (aligned_local_offset + size > thread_pool_cache_.capacity) {
		throw std::runtime_error("Thread pool allocation failed");
	}

	void* ret = (void*)(thread_pool_cache_.base + aligned_local_offset);
	thread_pool_cache_.local_offset = aligned_local_offset + size;
	return ret;
}

void* SharedAllocator::allocate(size_t size) {
	if (size == 0 || size > pool_size) {
		throw std::runtime_error("Invalid allocation size");
	}

	void* ptr = numa_alloc_interleaved_subset(size, nodes_mask);
	if (!ptr) {
		throw std::runtime_error("Failed to allocate interleaved numa memory");
	}
	
	return ptr;
}

void SharedAllocator::deallocate(void* ptr, size_t size) {
	if (ptr) {
		numa_free(ptr, size);
	}
}
