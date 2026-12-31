#include <cassert>
#include <cstdlib>
#include <cstdint>
static size_t blocks;
static void *heap_caps_malloc(size_t n, uint32_t) {
    auto *p=malloc(n);
    if (p) ++blocks;
    return p;
}
static void heap_caps_free(void *p) { --blocks; free(p); }
#include "game_alloc.h"
int main() {
    for (int run=0;run<1000;run++) {
        GameAlloc mem{};
        void *p[64];
        for (unsigned i=0;i<64;i++) {
            p[i]=mem.take(8+i,0);
            assert(p[i] && (uintptr_t)p[i]%alignof(max_align_t)==0);
            static_cast<uint8_t*>(p[i])[7+i]=i;
        }
        for(int i=63;i>=0;i-=3) mem.drop(p[i]);
        assert(!mem.take(SIZE_MAX,0));
        mem.drain();
        mem.drain();
        assert(!blocks && !mem.head);
    }
}
