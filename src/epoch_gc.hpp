#ifndef MESH_EPOCH_GC_HPP
#define MESH_EPOCH_GC_HPP

#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "../third/epoch/epoch_manager.h"

class BucketGarbageCollector {
public:
	void Initialize(void) { epoch_manager_.Initialize(); }

	EpochGuard AcquireGuard(void) { return EpochGuard(&epoch_manager_); }

	void Retire(void* buckets, uint64_t num_buckets) {
		Epoch epoch = epoch_manager_.GetCurrentEpoch();
		{
			std::lock_guard<std::mutex> lock(mutex_);
			retired_[num_buckets].push_back({buckets, epoch});
		}
		epoch_manager_.BumpCurrentEpoch();
		retired_count_.fetch_add(1, std::memory_order_relaxed);
		Reclaim();
	}

	void* TryReuse(uint64_t num_buckets) {
		Reclaim();
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = free_.lower_bound(num_buckets);
		if (it == free_.end()) return nullptr;
		void* ptr = it->second.back();
		it->second.pop_back();
		if (it->second.empty()) free_.erase(it);
		reused_count_.fetch_add(1, std::memory_order_relaxed);
		return ptr;
	}

	size_t retired_count(void) const { return retired_count_.load(std::memory_order_relaxed); }
	size_t reused_count(void) const { return reused_count_.load(std::memory_order_relaxed); }

private:
	struct RetiredItem { void* ptr; Epoch epoch; };

	void Reclaim(void) {
		std::lock_guard<std::mutex> lock(mutex_);
		for (auto& entry : retired_) {
			auto& list = entry.second;
			size_t i = 0;
			while (i < list.size()) {
				if (epoch_manager_.IsSafeToReclaim(list[i].epoch)) {
					free_[entry.first].push_back(list[i].ptr);
					list[i] = list.back();
					list.pop_back();
				} else {
					++i;
				}
			}
		}
	}

	EpochManager epoch_manager_;
	std::mutex mutex_;
	std::unordered_map<uint64_t, std::vector<RetiredItem>> retired_;
	std::map<uint64_t, std::vector<void*>> free_;
	std::atomic<size_t> retired_count_{0};
	std::atomic<size_t> reused_count_{0};
};

#endif // MESH_EPOCH_GC_HPP
