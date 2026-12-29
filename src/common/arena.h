#ifndef CZ_COMMON_ARENA_H
#define CZ_COMMON_ARENA_H

#include <stddef.h>
#include <stdint.h>

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t cap;
    size_t used;
    size_t reserved_align; /* Keeps data[] 16-byte aligned on both 32-bit and 64-bit targets. */
    unsigned char data[];
} ArenaBlock;

_Static_assert(offsetof(ArenaBlock, data) % 16u == 0u, "ArenaBlock.data must be 16-byte aligned");

typedef struct Arena {
    ArenaBlock *head;
    ArenaBlock *current;
    size_t default_block_size;
    size_t total_allocated;
} Arena;

void arena_init(Arena *arena, size_t initial_block_size);
void *arena_alloc(Arena *arena, size_t size, size_t align);
void *arena_alloc_zero(Arena *arena, size_t size, size_t align);
char *arena_memdup(Arena *arena, const char *src, size_t len);
char *arena_cstrdup(Arena *arena, const char *src, size_t len);
void arena_reset(Arena *arena);
void arena_destroy(Arena *arena);

#endif /* CZ_COMMON_ARENA_H */
