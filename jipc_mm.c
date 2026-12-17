#include "jipc_mm.h"
#include <stdlib.h>

/* ==========================================================
 * Default memory manager: plain calloc/free, no collection.
 * ========================================================== */

static void *default_alloc(jipc_mm_t *mm, size_t size) {
    (void)mm;
    if (size == 0) size = 1;
    return calloc(1, size);
}

static void default_free(jipc_mm_t *mm, void *ptr) {
    (void)mm;
    free(ptr);
}

static void default_collect(jipc_mm_t *mm) {
    (void)mm;   /* no-op: naive allocator has no collector */
}

static void default_destroy(jipc_mm_t *mm) {
    if (!mm) return;
    free(mm);
}

static const jipc_mm_vtable_t default_mm_vtable = {
    default_alloc,
    default_free,
    default_collect,
    default_destroy,
    NULL   /* scan_roots — not needed by the naive allocator */
};

jipc_mm_t *jipc_mm_create_default(void) {
    jipc_mm_t *mm = calloc(1, sizeof(jipc_mm_t));
    if (!mm) return NULL;
    mm->vtable = &default_mm_vtable;
    mm->state  = NULL;
    return mm;
}

void jipc_mm_destroy(jipc_mm_t *mm) {
    if (!mm) return;
    if (mm->vtable && mm->vtable->destroy) mm->vtable->destroy(mm);
}
