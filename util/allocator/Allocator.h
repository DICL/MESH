#ifndef ALLOCATOR_H
#define	ALLOCATOR_H

#define kCacheLineSize (64)

#ifdef UTILIZATION
inline thread_local uint64_t g_cl_write_count = 0;  // non-SMO persist() CL writes
inline thread_local uint64_t g_cl_write_smo   = 0;  // SMO persist() CL writes
inline thread_local bool     g_in_smo          = false;
inline thread_local uint64_t g_cl_probe_count  = 0;  // CL reads during probe-for-empty-slot
struct SmoGuard {
	SmoGuard()  { g_in_smo = true;  }
	~SmoGuard() { g_in_smo = false; }
};
#endif

#include <string>
#include <stdexcept>
#include <numa.h>
#include <atomic>
#include <sys/mman.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
class UserAllocator {
public:
	UserAllocator(size_t pool_size, const int* numa_nodes, int num_nodes);
	virtual ~UserAllocator();

	virtual void* allocate(size_t size, bool pool) = 0;
	virtual void* allocate(size_t size) = 0;
	virtual void deallocate(void* ptr, size_t size) = 0;
	void persist(char* addr, size_t size, bool fence = true);
	void* get_base() { return mem_pool; }

protected:
	size_t pool_size;
	void* mem_pool;
	struct bitmask* nodes_mask;
};
#endif

UserAllocator::UserAllocator(size_t pool_size, const int* numa_nodes, int num_nodes)
: pool_size(pool_size), mem_pool(nullptr) {
	if (numa_available() == -1) {
		throw std::runtime_error("NUMA is not supported on this system");
	}

	nodes_mask = numa_allocate_nodemask();
	for (int i = 0; i < num_nodes; ++i) {
		numa_bitmask_setbit(nodes_mask, numa_nodes[i]);
	}

	numa_set_interleave_mask(nodes_mask);
	std::cout << "NUMA Interleaved Policy Enabled" << std::endl;
	std::cout << "Memory Pool Allocation on going.." << std::endl;

	mem_pool = numa_alloc_interleaved_subset(pool_size, nodes_mask);

	std::cout << "Memory Pool Allocation Done" << std::endl;
	if (!mem_pool) {
		numa_set_localalloc();
		numa_free_nodemask(nodes_mask);
		throw std::runtime_error("Failed to allocate interleaved memory pool");
	}
	numa_set_localalloc();

}

UserAllocator::~UserAllocator() {
	numa_set_localalloc();
	numa_free_nodemask(nodes_mask);
	if (mem_pool) {
		numa_free(mem_pool, pool_size);
	}
}

void UserAllocator::persist(char* addr, size_t size, bool fence) {
	volatile char* ptr = (char *)((unsigned long)addr & (~(kCacheLineSize - 1)));
#ifdef UTILIZATION
	{
		uint64_t cls = ((char*)(addr + size) - (char*)ptr + kCacheLineSize - 1) / kCacheLineSize;
		if (g_in_smo) g_cl_write_smo   += cls;
		else          g_cl_write_count  += cls;
	}
#endif
	if (fence) asm volatile ("mfence":::"memory");
	for (; ptr < addr + size; ptr += kCacheLineSize) {
		asm volatile("clflush %0" : "=m"(*(volatile char*)ptr));
	}
	if (fence) asm volatile ("mfence":::"memory");
}
