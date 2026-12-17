#ifndef JIPC_MM_H
#define JIPC_MM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================
 * Pluggable memory manager / GC interface
 *
 * This layer is independent of any VM. Any interpreter can
 * allocate through it (see joy.c for an example).
 * ========================================================== */

typedef struct jipc_mm jipc_mm_t;

/* Mark callback: a client calls this to report a live pointer */
typedef void (*jipc_mark_fn)(void *ptr, void *ctx);

/* Root scanner: a client supplies this to enumerate its roots */
typedef void (*jipc_scan_roots_fn)(jipc_mm_t *mm, jipc_mark_fn mark, void *ctx);

typedef struct jipc_mm_vtable {
    void *(*alloc)(jipc_mm_t *mm, size_t size);
    void  (*free)(jipc_mm_t *mm, void *ptr);
    void  (*collect)(jipc_mm_t *mm);
    void  (*destroy)(jipc_mm_t *mm);

    /* Reserved for external collectors (e.g. Boehm adapter).
     * NULL means "this MM does not need root scanning". */
    void  (*scan_roots)(jipc_mm_t *mm, jipc_scan_roots_fn scanner, void *ctx);
} jipc_mm_vtable_t;

struct jipc_mm {
    const jipc_mm_vtable_t *vtable;
    void                   *state;
};

jipc_mm_t *jipc_mm_create_default(void);
void       jipc_mm_destroy(jipc_mm_t *mm);

#ifdef __cplusplus
}
#endif
#endif /* JIPC_MM_H */
