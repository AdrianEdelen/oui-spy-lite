#pragma once
#include <stddef.h>
#include <stdint.h>

// A run owns all engine allocations, including temporary buffers abandoned by
// an engine error. Unlink normal frees in O(1). Drain only after workers stop.
struct GameAlloc {
    struct alignas(max_align_t) Block { Block *prev, *next; };
    Block *head;
    void *take(size_t bytes, uint32_t caps) {
        if (!bytes || bytes > SIZE_MAX - sizeof(Block)) return nullptr;
        auto *b = static_cast<Block *>(heap_caps_malloc(bytes + sizeof(Block), caps));
        if (!b) return nullptr;
        b->prev = nullptr;
        b->next = head;
        if (head) head->prev = b;
        head = b;
        return b + 1;
    }
    void drop(void *ptr) {
        if (!ptr) return;
        auto *b = static_cast<Block *>(ptr) - 1;
        if (b->prev) b->prev->next = b->next;
        else head = b->next;
        if (b->next) b->next->prev = b->prev;
        heap_caps_free(b);
    }
    void drain() { while (head) drop(head + 1); }
};
