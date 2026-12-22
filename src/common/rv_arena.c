#include "rv_arena.h"
#include <string.h>

void rv_arena_init(rv_arena_t *a, void *backing_mem, size_t capacity) {
    a->base     = (uint8_t *)backing_mem;
    a->capacity = capacity;
    a->used     = 0;
    a->peak     = 0;
}

void *rv_arena_alloc_aligned(rv_arena_t *a, size_t size, size_t align) {
    if (!a || !a->base || size == 0) {
        return NULL;
    }
    if (align < 16) {
        align = 16; /* Always keep at least 16-byte EE/DMA alignment */
    }
    uintptr_t cur     = (uintptr_t)(a->base + a->used);
    uintptr_t aligned = (cur + (align - 1u)) & ~(uintptr_t)(align - 1u);
    size_t    new_used = (size_t)(aligned - (uintptr_t)a->base) + size;

    if (new_used > a->capacity) {
        return NULL;
    }
    a->used = new_used;
    if (a->used > a->peak) {
        a->peak = a->used;
    }
    return (void *)aligned;
}

void *rv_arena_alloc(rv_arena_t *a, size_t size) {
    return rv_arena_alloc_aligned(a, size, 16);
}

void *rv_arena_calloc(rv_arena_t *a, size_t count, size_t elem_size) {
    size_t total = count * elem_size;
    void *ptr = rv_arena_alloc_aligned(a, total, 16);
    if (ptr) {
        memset(ptr, 0, total);
    }
    return ptr;
}

void rv_arena_reset(rv_arena_t *a) {
    if (a) {
        a->used = 0;
    }
}

size_t rv_arena_remaining(const rv_arena_t *a) {
    if (!a || a->used >= a->capacity) {
        return 0;
    }
    return a->capacity - a->used;
}
