#ifndef MESH_EPOCH_GC_HPP
#define MESH_EPOCH_GC_HPP

/* Only compiled in when -DMESH_EPOCH_GC is passed at build time.
 * Wraps third/epoch's EpochManager/EpochGuard to safely recycle the old
 * Bucket arrays that SegmentResizing() would otherwise abandon forever.
 *
 * Protocol: every top-level MESH operation (Insert/Get/Delete) holds an
 * EpochGuard for its whole duration (including any internal retries), so a
 * thread can never still be dereferencing a Bucket array after it has been
 * retired and reused. Retired arrays are only handed back out once
 * IsSafeToReclaim() confirms no such thread can still be in flight.
 *
 * Free lists are keyed by the exact bucket count a block was allocated
 * with (never a log2 size class: SegmentResizing()'s resize-search picks
 * any integer bucket count in [start_M, max_M], not just powers of two, so
 * a log2-based class could hand back a smaller array than requested -
 * heap overflow). TryReuse() does best-fit: the smallest retired block
 * whose capacity is >= the request. Handing back a bigger-than-needed
 * block is safe because every access to a segment's bucket array is
 * bounds-checked against its own logical bucket count (never the block's
 * true capacity), so the unused tail is simply left untouched. The block
 * is later re-retired under whatever (smaller-or-equal) size it was last
 * handed out as, so its tracked capacity can only shrink over repeated
 * reuse cycles - wasteful in the limit, but never unsafe.
 *
 * Limitation: EpochManager's thread table has a fixed 128-slot capacity
 * (see third/epoch/epoch_manager.h); running with more than 128 concurrent
 * threads will spin forever on Protect(). */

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

	/* Hand back a Bucket array of exactly `num_buckets` buckets that is no
	 * longer reachable from the directory; it becomes reusable once safe. */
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

	/* Returns a previously retired Bucket array with capacity >= `num_buckets`
	 * (the smallest one available) if any is already safe to reuse, otherwise
	 * nullptr (caller falls back to a fresh allocation). The caller must
	 * still re-initialize every bucket, exactly as it would for a freshly
	 * allocated array, and must only index the first `num_buckets` of it. */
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

	/* For diagnostics: how many old Bucket arrays have been retired/reused
	 * so far. Reused bucket arrays are memory that did NOT need a fresh
	 * bump-pointer allocation from the pool. */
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
