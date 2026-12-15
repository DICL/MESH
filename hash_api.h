#pragma once

// Hash function selector — must be included before any implementation header.
// 0=standard(default) 1=murmur2 2=jenkins 3=fnv1a_64 4=xxhash
// Override at compile time with -DHASH_IDX=N
#include "util/hash.h"

#include <string>
#include <cstdint>
#include <atomic>

struct ThreadMetrics {
    uint64_t smo_ns    = 0;
    uint64_t normal_ns = 0;
};

constexpr size_t pool_size      = 1024ul * 1024ul * 1024ul * 48ul;
std::string index_pool_name     = "/mnt/pmem/hash/";
std::string devdax_pool_name    = "/dev/dax1.0";

// ── CXL NUMA node configuration (change here to affect all implementations) ──
static const int CXL_NODES[]    = {0};
static const int CXL_NUM_NODES  = sizeof(CXL_NODES) / sizeof(CXL_NODES[0]);

/* ───────────────────────────── MESH ───────────────────────────── */
#ifdef MESHT
#include "src/MESH.cpp"
Value_t DEFAULT = reinterpret_cast<const char *>(static_cast<uintptr_t>(UINT64_MAX));

class hash_api {
public:
    MESH<Key_t, Value_t>* mesh;
    SharedAllocator* pm_pool;

    hash_api(size_t sz = 1024) {
#ifdef LOAD_FACTOR
        sz = 1024;
#endif
        pm_pool = new SharedAllocator(pool_size, CXL_NODES, CXL_NUM_NODES);
        std::cerr << "Pool Start Address: " << pm_pool
                  << " with " << CXL_NUM_NODES << " numa nodes" << std::endl;
        mesh = new MESH<size_t, const char *>();
        std::cerr << "HashTable Initializing.." << std::endl;
        mesh->initHashTable(pm_pool, sz);
        std::cerr << "HashTable Initialized" << std::endl;
    }

    ~hash_api() {}
    std::string hash_name() { return "MESH"; }

    bool find(size_t key) {
        mesh->Get(pm_pool, key);
        return true;
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
        mesh->Insert(pm_pool, key, value);
        return true;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        return true;
    }
    bool erase(size_t key, int tid = 0) {
        mesh->Delete(pm_pool, key);
        return true;
    }
    void wait() {}
    float load_factor() { return mesh->Utilization(); }
    double memory_usage() { return mesh->Memory_Usage(); }
    uint64_t total_migrations() { return 0; }
    uint64_t smo_event_count() { return 0; }
    uint64_t mask_gen_total_ns() { return 0; }
    double mask_gen_avg_ns() { return 0.0; }
};
#endif  // MESHT

/* ───────────────────────────── SEPH ───────────────────────────── */
#ifdef SEPHT
#include "third/steph/include/steph.hpp"
#include "third/steph/include/varlen_kv.hpp"

class hash_api {
public:
    steph_ns::steph<varlen_kv> *seph;
    SharedAllocator* pm_pool;

    hash_api(size_t sz = 512) {
#ifdef LOAD_FACTOR
        sz = 512;
#endif
        size_t init_depth = 8;
        pm_pool = new SharedAllocator(pool_size, CXL_NODES, CXL_NUM_NODES);
        std::cerr << "Pm Pool Start Address: " << pm_pool
                  << " with " << CXL_NUM_NODES << " numa nodes" << std::endl;
        seph = new steph_ns::steph<varlen_kv>();
        std::cerr << "HashTable Initializing.." << std::endl;
        seph->initialize(pm_pool, init_depth, pool_size, 0);
        std::cerr << "HashTable Initialized" << std::endl;
    }

    ~hash_api() {}
    std::string hash_name() { return "SEPH"; }

    bool find(size_t key) {
        return seph->search(std::to_string(key));
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
        std::string key_str = std::to_string(key);
        unsigned key_len = key_str.length() + 1;
        varlen_kv *kv = (varlen_kv *)r;
        new (kv) varlen_kv(key_len, key_str, value_len, std::string_view(value, value_len));
        size_t offset = reinterpret_cast<uintptr_t>(kv) - steph_ns::kv_ptr<varlen_kv>::pool_uuid_lo;
        steph_ns::kv_ptr<varlen_kv> pkv(offset, 0, 0, 0);
#ifdef BREAKDOWN
        seph->insert(key_str, key, std::string_view(value, value_len), pkv, false, metric);
#else
        seph->insert(key_str, key, std::string_view(value, value_len), pkv, false, nullptr);
#endif
        return true;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        std::string key_str = std::to_string(key);
        unsigned key_len = key_str.length() + 1;
        varlen_kv *kv = (varlen_kv *)r;
        new (kv) varlen_kv(key_len, key_str, value_len, std::string_view(value, value_len));
        size_t offset = reinterpret_cast<uintptr_t>(kv) - steph_ns::kv_ptr<varlen_kv>::pool_uuid_lo;
        steph_ns::kv_ptr<varlen_kv> pkv(offset, 0, 0, 0);
        seph->update(key_str, std::string_view(value, value_len), pkv);
        return true;
    }
    bool erase(size_t key, int tid = 0) {
        return seph->search(std::to_string(key));
    }
    void wait() {}
    float load_factor() { return seph->getNumber(); }
    double memory_usage() { return 0.0; } // not implemented for SEPH
};
#endif  // SEPHT

/* ───────────────────────────── CCEH ───────────────────────────── */
#ifdef CCEHT
#include "third/CCEH/CCEH_baseline.h"

class hash_api {
public:
    cceh::CCEH<size_t> *cceh;

    hash_api(size_t sz = 2 * 1024) {
#ifdef LOAD_FACTOR
        sz = 2 * 1024;
#endif
        bool file_exist = false;
        index_pool_name += "CCEH.dat";
        if (FileExists(index_pool_name.c_str())) file_exist = true;
#ifdef FSDAX
        Allocator::Initialize(index_pool_name.c_str(), pool_size);
#elif defined(DEVDAX)
        Allocator::Initialize(devdax_pool_name.c_str(), pool_size, CXL_NODES, CXL_NUM_NODES);
#endif
        cceh = reinterpret_cast<cceh::CCEH<size_t> *>(
            Allocator::GetRoot(sizeof(cceh::CCEH<size_t>)));
        if (!file_exist) {
#ifdef FSDAX
            new (cceh) cceh::CCEH<size_t>(sz, Allocator::Get()->pm_pool_);
#elif defined(DEVDAX)
            new (cceh) cceh::CCEH<size_t>(sz, Allocator::Get()->shared_pool_);
#endif
        } else {
            new (cceh) cceh::CCEH<size_t>();
        }
    }

    ~hash_api() {}
    std::string hash_name() { return "CCEH"; }

    bool find(size_t key) {
        cceh->Get(key, false);
        return true;
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metrics = nullptr) {
#ifdef BREAKDOWN
        cceh->Insert(key, DEFAULT, metrics);
#else
        cceh->Insert(key, DEFAULT);
#endif
        return true;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        cceh->Insert(key, DEFAULT);
        return false;
    }
    bool erase(size_t key, int tid = 0) {
        cceh->Get(key, false);
        return true;
    }
    void wait() {}
    float load_factor() { return cceh->getNumber(); }
    double memory_usage() { return 0.0; } // not implemented for CCEH
};
#endif  // CCEHT

/* ───────────────────────────── Dash ───────────────────────────── */
#ifdef DASHT
#include "third/Dash/ex_finger.h"

class hash_api {
public:
    extendible::Finger_EH<size_t> *dash;

    // sz is the number of segments
    hash_api(size_t sz = 512) {
#ifdef LOAD_FACTOR
        sz = 512;
#endif
        bool file_exist = false;
        index_pool_name += "DASH.data";
        if (FileExists(index_pool_name.c_str())) file_exist = true;
#ifdef FSDAX
        Allocator::Initialize(index_pool_name.c_str(), pool_size);
#elif defined(DEVDAX)
        Allocator::Initialize(devdax_pool_name.c_str(), pool_size, CXL_NODES, CXL_NUM_NODES);
#endif
        dash = reinterpret_cast<extendible::Finger_EH<size_t> *>(
            Allocator::GetRoot(sizeof(extendible::Finger_EH<size_t>)));
        if (!file_exist) {
#ifdef FSDAX
            new (dash) extendible::Finger_EH<size_t>(sz, Allocator::Get()->pm_pool_);
#elif defined(DEVDAX)
            new (dash) extendible::Finger_EH<size_t>(sz, Allocator::Get()->shared_pool_);
#endif
        } else {
            new (dash) extendible::Finger_EH<size_t>();
        }
    }

    ~hash_api() {}
    std::string hash_name() { return "Dash"; }

    bool find(size_t key) {
        dash->Get(key);
        return true;
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
#ifdef BREAKDOWN
        dash->Insert(key, DEFAULT, metric);
#else
        dash->Insert(key, DEFAULT);
#endif
        return true;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        dash->Insert(key, DEFAULT);
        return false;
    }
    bool erase(size_t key, int tid = 0) {
        dash->Get(key);
        return true;
    }
    void wait() {}
    float load_factor() { return dash->getNumber(); }
    double memory_usage() { return 0.0; } // not implemented for Dash
};
#endif  // DASHT

/* ───────────────────────────── PEA ────────────────────────────── */
#ifdef PEAT
#include "third/peahash/pea_hash.h"
#include "third/peahash/space_manager.h"
Value_t DEFAULT = reinterpret_cast<const char *>(static_cast<uintptr_t>(UINT64_MAX));

class hash_api {
public:
    pea::PeaHashing<size_t> *pea;

    hash_api(size_t thread_num = 1) {
        index_pool_name += "PEA.data";
        constexpr size_t pea_lock_pool_size = 8UL * 1024 * 1024 * 1024;
        pea::PeaHashing<size_t>::InitAllocator(pea_lock_pool_size, CXL_NODES, CXL_NUM_NODES);
        SpaceManager::Initialize(index_pool_name.c_str(), pool_size, thread_num, CXL_NODES, CXL_NUM_NODES);
        pea = new pea::PeaHashing<size_t>(8, thread_num);
    }

    ~hash_api() {
        delete pea;
        SpaceManager::Get()->Close_pool(pool_size);
    }
    std::string hash_name() { return "Pea"; }

    bool find(size_t key) {
        pea->Get(key, true);
        return true;
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
#ifdef BREAKDOWN
        pea->Insert(key, value, true, metric);
#else
        pea->Insert(key, value, true);
#endif
        return true;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        pea->Insert(key, value);
        return true;
    }
    bool erase(size_t key, int tid = 0) {
        pea->Get(key, true);
        return true;
    }
    void wait() {}
    float load_factor() { return pea->getNumber(); }
    double memory_usage() { return 0.0; } // not implemented for Pea
};
#endif  // PEAT

/* ─────────────────────────── CLevel ───────────────────────────── */
#ifdef CLEVELT
#include <filesystem>
// clang-format off
#include "third/CLevel/libpmemobj++/make_persistent.hpp"
#include "third/CLevel/libpmemobj++/p.hpp"
#include "third/CLevel/libpmemobj++/persistent_ptr.hpp"
#include "third/CLevel/libpmemobj++/pool.hpp"
#include "third/CLevel/src/libpmemobj_cpp_examples_common.hpp"
#include "third/CLevel/libpmemobj++/experimental/clevel_hash.hpp"
// clang-format on
#define LAYOUT "clevel_hash"
namespace nvobj = pmem::obj;

class hash_api {
    typedef nvobj::experimental::clevel_hash<nvobj::p<uint64_t>, nvobj::p<uint64_t>>
        persistent_map_type;
    struct root { nvobj::persistent_ptr<persistent_map_type> cons; };
    nvobj::pool<root> pop;
    nvobj::persistent_ptr<persistent_map_type> map;

public:
    hash_api(size_t sz = 1024 * 4, int tnum = 32) {
#ifdef LOAD_FACTOR
        sz = 2;
#endif
        const char *path = "/mnt/pmem/hash/CLEVEL.dat";
        if (!std::filesystem::exists(path))
            pop = nvobj::pool<root>::create(path, LAYOUT, pool_size, S_IWUSR | S_IRUSR);
        else
            pop = nvobj::pool<root>::open(path, LAYOUT);
        auto proot = pop.root();
        nvobj::transaction::manual tx(pop);
        proot->cons = nvobj::make_persistent<persistent_map_type>();
        proot->cons->set_thread_num(tnum);
        map = proot->cons;
        nvobj::transaction::commit();
    }

    ~hash_api() { pop.close(); }
    std::string hash_name() { return "CLevel"; }

    static inline uint64_t clevel_hash_key(size_t key) {
#ifdef SYNTHETIC
        return key;
#else
        return hash_funcs[HASH_IDX](&key, sizeof(key), 0xc70f6907UL);
#endif
    }

    bool find(size_t key) {
        pmem::obj::p<uint64_t> k = clevel_hash_key(key);
        map->search(persistent_map_type::key_type(k));
        return true;
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
        uint64_t hk = clevel_hash_key(key);
        map->insert(persistent_map_type::value_type(hk, hk), tid);
        return true;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        uint64_t hk = clevel_hash_key(key);
        map->update(persistent_map_type::value_type(hk, hk + 1), tid);
        return true;
    }
    bool erase(size_t key, int tid) {
        map->erase(persistent_map_type::key_type(clevel_hash_key(key)), tid);
        return true;
    }
    void wait() {}
    double load_factor() { map->capacity(); return 0.0; }
    double memory_usage() { return 0.0; } // not implemented for CLevel
};
#endif  // CLEVELT

/* ───────────────────────────── RSOH ───────────────────────────── */
#ifdef RSOH
#include "third/RSOH/recursive_ordered_hash.h"

class hash_api {
public:
    LockFreeHashTable<size_t, const char *> *rsoh;
    SharedAllocator* pm_pool;
    size_t init_level = 1;

    hash_api(size_t thread_num = 1) {
        pm_pool = new SharedAllocator(pool_size, CXL_NODES, CXL_NUM_NODES);
        std::cerr << "Pool Start Address: " << pm_pool
                  << " with " << CXL_NUM_NODES << " numa nodes" << std::endl;
        rsoh = new LockFreeHashTable<size_t, const char *>(pm_pool, init_level);
    }

    ~hash_api() {}
    std::string hash_name() { return "RSOH"; }

    bool find(size_t key) {
        const char *value;
        return rsoh->Find(key, value);
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metrics = nullptr) {
        return rsoh->Insert(key, value);
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {}
    bool erase(size_t key, int tid = 0) {
        return rsoh->Delete(key);
    }
    void wait() {}
    float load_factor() { return 0.0f; }
    double memory_usage() { return 0.0; } // not implemented for RSOH
};
#endif  // RSOH

/* ───────────────────────────── SHARD (CXL port) ─────────────────────────── */
#ifdef SHARDT
#define SDS_USE_CXL
#include "third/SHARD/shard.cpp"

class hash_api {
public:
    RemoteShard *shard;

    hash_api(size_t thread_num = 1) {
        JsonConfig config = JsonConfig::empty_dict("<hash_api SHARDT config>");
        JsonConfig servers = JsonConfig::empty_array("<memory_servers>");
        JsonConfig entry = JsonConfig::empty_dict("<memory_servers[0]>");
        entry.insert_int64("numa_node", CXL_NODES[0]);
        servers.push_back_dict(entry);
        config.insert_array("memory_servers", servers);
        config.insert_uint64("capacity", pool_size / (1024 * 1024)); // MB
        config.insert_uint64("client_num", 1);
        config.insert_uint64("nr_threads", thread_num);
        config.insert_uint64("tasks_per_thread", 1);
        config.insert_int64("total_tasks", (int64_t) thread_num);

        CxlNode &node = CxlRegistry::Get().get_or_create((node_t) 0, CXL_NODES[0], pool_size);
        int rc = RemoteShard::Setup(config, node);
        assert(!rc);
        std::cerr << "Pool Start Address (node " << CXL_NODES[0] << ")" << std::endl;

        shard = new RemoteShard(config, (int) thread_num);
        std::cerr << "HashTable Initialized" << std::endl;
    }

    ~hash_api() {}
    std::string hash_name() { return "SHARD"; }

    static std::string raw_key(size_t key) {
        return std::string(reinterpret_cast<const char *>(&key), sizeof(key));
    }

    bool find(size_t key) {
        std::string value;
        return shard->search(raw_key(key), value) == 0;
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
        return shard->insert(raw_key(key), std::string(value, value_len)) == 0;
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        return shard->update(raw_key(key), std::string(value, value_len)) == 0;
    }
    bool erase(size_t key, int tid = 0) {
        shard->remove(raw_key(key));
        return true;
    }
    void wait() {}
    float load_factor() { return (float) shard->load_factor(); }
    double memory_usage() { return shard->memory_usage(); }
};
#endif  // SHARDT

/* ───────────────────────────── RACE (CXL port) ──────────────────────────── */
#ifdef RACET
#include "third/RACE/hash.cc"
#include "third/RACE/race_cxl.cc"

class hash_api {
public:
    RACE_CXL::CxlNode *node;
    uint64_t capacity;
    uint64_t num_threads;
    std::atomic<uint64_t> next_tid{0};

    hash_api(size_t thread_num = 1) {
        capacity = pool_size;
        num_threads = thread_num;
        node = new RACE_CXL::CxlNode(CXL_NODES[0], capacity);
        RACE_CXL::Client::Init(*node, 0);
        std::cerr << "Pool Start Address (node " << CXL_NODES[0] << ")" << std::endl;
        std::cerr << "HashTable Initialized" << std::endl;
    }

    ~hash_api() {}
    std::string hash_name() { return "RACE"; }

    static constexpr uint64_t kSlotMultiplier = 4;
    RACE_CXL::Client *get_client() {
        thread_local RACE_CXL::Client *cli = nullptr;
        if (!cli) {
            uint64_t my_tid = next_tid.fetch_add(1);
            uint64_t slots = kSlotMultiplier * num_threads;
            assert(my_tid < slots);
            cli = new RACE_CXL::Client(*node, 0, capacity, slots, my_tid);
        }
        return cli;
    }

    bool find(size_t key) {
        char vbuf[64];
        RACE_CXL::Slice k{sizeof(key), (char *) &key};
        RACE_CXL::Slice v{0, vbuf};
        return get_client()->search(&k, &v);
    }
    bool insert(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr, ThreadMetrics *metric = nullptr) {
        RACE_CXL::Slice k{sizeof(key), (char *) &key};
        RACE_CXL::Slice v{value_len, value};
        return get_client()->insert(&k, &v);
    }
    bool update(size_t key, size_t value_len, char *value, int tid = 0,
                int *r = nullptr) {
        RACE_CXL::Slice k{sizeof(key), (char *) &key};
        RACE_CXL::Slice v{value_len, value};
        return get_client()->update(&k, &v);
    }
    bool erase(size_t key, int tid = 0) {
        RACE_CXL::Slice k{sizeof(key), (char *) &key};
        return get_client()->remove(&k);
    }
    void wait() {}
    float load_factor() { return get_client()->Utilization(); }
    double memory_usage() { return get_client()->Memory_Usage(); }
};
#endif  // RACET
