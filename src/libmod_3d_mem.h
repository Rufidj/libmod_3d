/*
 * libmod_3d_mem.h - Growing buffers while loading.
 *
 * `p = realloc(p, n)` loses p and leaves NULL behind when memory runs out; the
 * next write crashes far from the cause. While a model or a level is being
 * built there is no sensible way to go on, so G3D_XREALLOC stops with a clear
 * message instead. Code that can go on (instances added during the game) uses
 * a temporary and keeps the old buffer: see libmod_3d_instance.c.
 */
#ifndef LIBMOD_3D_MEM_H
#define LIBMOD_3D_MEM_H

#include <stdlib.h>

/* Out of memory in the middle of a load: says so through the log (also the last error) and ends the program, as the
   BennuGD3 runtime itself does when it runs out of memory (bgdcore nstring.c). Defined in libmod_3d_handle.c. */
void g3d_out_of_memory(unsigned long bytes, const char *file, int line);

static inline void *g3d_xrealloc(void *p, size_t n, const char *file, int line) {
    void *q = realloc(p, n);
    if (!q && n) g3d_out_of_memory((unsigned long)n, file, line);   /* no %zu: some targets (Vita) lack it */
    return q;
}

#define G3D_XREALLOC(p, n) g3d_xrealloc((p), (n), __FILE__, __LINE__)

#endif
