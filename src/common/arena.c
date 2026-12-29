#include "arena.h"

#include <stdlib.h>
#include <string.h>

#define CZ_ARENA_DEFAULT_BLOCK (64u * 1024u)
#define CZ_ARENA_MIN_ALIGN 16u

static size_t align_up(size_t value, size_t align, int *overflow) {
    if (align == 0) {
        align = CZ_ARENA_MIN_ALIGN;
    }
    size_t mask = align - 1u;
    if (value > SIZE_MAX - mask) {
        *overflow = 1;
        return 0;
    }
    return (value + mask) & ~mask;
}

static ArenaBlock *arena_new_block(size_t cap) {
    if (cap > SIZE_MAX - sizeof(ArenaBlock)) {
        return NULL;
    }
    ArenaBlock *blk = (ArenaBlock *)malloc(sizeof(ArenaBlock) + cap);
    if (!blk) {
        return NULL;
    }
    blk->next = NULL;
    blk->cap = cap;
    blk->used = 0;
    return blk;
}

void arena_init(Arena *arena, size_t initial_block_size) {
    arena->head = NULL;
    arena->current = NULL;
    arena->default_block_size = initial_block_size ? initial_block_size : CZ_ARENA_DEFAULT_BLOCK;
    arena->total_allocated = 0;
}

void *arena_alloc(Arena *arena, size_t size, size_t align) {
    if (!arena) {
        return NULL;
    }
    if (align == 0) {
        align = CZ_ARENA_MIN_ALIGN;
    }
    /* Alignment must be a power of two and at most 16 bytes (ArenaBlock guarantee). */
    if ((align & (align - 1u)) != 0 || align > CZ_ARENA_MIN_ALIGN) {
        return NULL;
    }

    int overflow = 0;
    size_t alloc_size = size ? size : 1u;

    if (arena->current) {
        size_t aligned_used = align_up(arena->current->used, align, &overflow);
        if (!overflow && aligned_used <= arena->current->cap &&
            alloc_size <= arena->current->cap - aligned_used) {
            void *ptr = arena->current->data + aligned_used;
            arena->current->used = aligned_used + alloc_size;
            return ptr;
        }
    }

    /* Reuse already-allocated subsequent blocks after arena_reset(). */
    ArenaBlock *blk = arena->current ? arena->current->next : arena->head;
    while (blk) {
        if (blk->cap >= alloc_size) {
            blk->used = alloc_size;
            arena->current = blk;
            return blk->data;
        }
        blk = blk->next;
    }

    size_t new_cap = arena->default_block_size;
    if (alloc_size > new_cap) {
        new_cap = alloc_size;
    }
    ArenaBlock *created = arena_new_block(new_cap);
    if (!created) {
        return NULL;
    }
    created->used = alloc_size;

    if (!arena->head) {
        arena->head = created;
    } else {
        ArenaBlock *tail = arena->current ? arena->current : arena->head;
        while (tail->next) {
            tail = tail->next;
        }
        tail->next = created;
    }
    arena->current = created;
    arena->total_allocated += new_cap;
    return created->data;
}

void *arena_alloc_zero(Arena *arena, size_t size, size_t align) {
    void *ptr = arena_alloc(arena, size, align);
    if (ptr && size > 0) {
        memset(ptr, 0, size);
    }
    return ptr;
}

char *arena_memdup(Arena *arena, const char *src, size_t len) {
    char *dst = (char *)arena_alloc(arena, len ? len : 1u, 1u);
    if (!dst) {
        return NULL;
    }
    if (len > 0 && src) {
        memcpy(dst, src, len);
    } else {
        dst[0] = '\0';
    }
    return dst;
}

char *arena_cstrdup(Arena *arena, const char *src, size_t len) {
    if (len > SIZE_MAX - 1u) {
        return NULL;
    }
    char *dst = (char *)arena_alloc(arena, len + 1u, 1u);
    if (!dst) {
        return NULL;
    }
    if (len > 0 && src) {
        memcpy(dst, src, len);
    }
    dst[len] = '\0';
    return dst;
}

void arena_reset(Arena *arena) {
    if (!arena) {
        return;
    }
    for (ArenaBlock *blk = arena->head; blk; blk = blk->next) {
        blk->used = 0;
    }
    arena->current = arena->head;
}

void arena_destroy(Arena *arena) {
    if (!arena) {
        return;
    }
    ArenaBlock *blk = arena->head;
    while (blk) {
        ArenaBlock *next = blk->next;
        free(blk);
        blk = next;
    }
    arena->head = NULL;
    arena->current = NULL;
    arena->total_allocated = 0;
}
