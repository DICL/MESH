#ifndef RSOH_OBJECT_HPP
#define RSOH_OPJECT_HPP

#include <array>
#include <cmath>
#include <cstring>
#include "../util/allocator/SharedAllocator.h"
#include "../util/memory_pool.h"
#include "config.hpp"

template <typename T>
struct object_allocator {
	using object_queue = LockFreeQueue<T*>;

	static constexpr size_t kPoolMapSize = (1 << kMaxBucketBit);
	std::array<object_queue, kPoolMapSize> pool_map;
	SharedAllocator* pool_allocator;

	explicit object_allocator(SharedAllocator* allocator = nullptr) 
		: pool_allocator(nullptr) {}
	

	void initialize (SharedAllocator* allocator) {
		pool_allocator = nullptr;
		pool_allocator = allocator;

		for (uint16_t type = kMinBucketBit; type <= kMaxBucketBit; ++type) {

			size_t object_count = pow(2, type);
			for (size_t i = 0; i < kMaxCapacity; ++i) {
				T* persist_object = reinterpret_cast<T*>(
					pool_allocator->allocate(sizeof(T) * object_count)
				);

				for (size_t j = 0; j < object_count; ++j) {
					if constexpr (requires { persist_object[j].initialize(); }) {
						persist_object[j].initialize();
					} else {
						memset(&persist_object[j], 0, sizeof(T));
					}
				}
				pool_map[type].Enqueue(persist_object);
			}
		}

	}

	T* allocate(uint16_t type) {
		T* ptr = nullptr;
		bool exists = pool_map[type].Dequeue(ptr);

		if (!exists) {
			size_t object_count = pow(2, type);
			ptr = reinterpret_cast<T*>(
				pool_allocator->allocate(sizeof(T) * object_count, true)
			);

			T* persist_objects = reinterpret_cast<T*>(ptr);
			for (size_t i = 0; i < object_count; ++i) {
				if constexpr (requires { persist_objects[i].initialize(); }) {
					//persist_objects[i].initialize();
					memset(&persist_objects[i], 0, sizeof(T));
				} else {
					memset(&persist_objects[i], 0, sizeof(T));
				}
			}
		}
		return ptr;
	}

	bool Free(uint16_t type, T* ptr) {
		if (type < pool_map.size()) {
			pool_map[type].Enqueue(ptr);
			return true;
		}
		return false;
	}
};
#endif // RSOH_OBJCET_HPP
