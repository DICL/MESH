#include "race_cxl.h"
#include <cstdio>
#include <unistd.h>
#include <cstring>

int main(int argc, char **argv) {
    int numa_node = argc > 1 ? atoi(argv[1]) : 1;
    uint64_t capacity = 1ull << 30;
    RACE_CXL::CxlNode node(numa_node, capacity);
    char *p = (char *) node.translate(0);
    memset(p, 0x42, capacity);
    fprintf(stderr, "pid=%d requested_numa_node=%d touched=%luMB, sleeping 8s -- check /proc/%d/numa_maps now\n",
            getpid(), numa_node, capacity / (1024*1024), getpid());
    sleep(8);
    return 0;
}
