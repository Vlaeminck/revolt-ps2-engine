#ifndef RV_ARENA_H
#define RV_ARENA_H

#include "rv_types.h"

typedef struct {
    uint8_t *base;
    size_t   capacity;
    size_t   used;
    size_t   peak;
} rv_arena_t;

void   rv_arena_init(rv_arena_t *a, void *backing_mem, size_t capacity);
void  *rv_arena_alloc_aligned(rv_arena_t *a, size_t size, size_t align);
void  *rv_arena_alloc(rv_arena_t *a, size_t size);
void  *rv_arena_calloc(rv_arena_t *a, size_t count, size_t elem_size);
void   rv_arena_reset(rv_arena_t *a);
size_t rv_arena_remaining(const rv_arena_t *a);

#endif /* RV_ARENA_H */
