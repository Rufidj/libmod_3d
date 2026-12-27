/* libmod_3d_host.h - the little the module (libmod_3d.c) uses from the host: BennuGD2 or BennuGD3.
 *
 * The engine (g3d.h, g3d_api.c and the other .c files) knows neither. Only the module talks to the
 * interpreter, and it does so with the same names in both: here the BennuGD2 names are translated to the
 * public API of libbgd3core (bgc_*). Nothing of BennuGD3's core is touched: the module is built separately
 * as libmod3_3d (bgdmodules/libmod_3d/CMakeLists.txt of the BennuGD3 fork).
 */
#ifndef LIBMOD_3D_HOST_H
#define LIBMOD_3D_HOST_H

#ifdef G3D_NATIVE
/* BennuGD3 in native C (bgd3c -t c): no interpreter. The wrappers of libmod_3d.c are compiled as they are
   against libbgd3core: INSTANCE is bgc_instance and strings are pointers (bgdcore/native_compat.h).
   The offsets of the locals are filled by the manifest's @init with $loc() (bgd3/gen_native.py). */
#ifndef __BGD3__
#define __BGD3__ 1
#endif
#include <bgdcore/native_compat.h>
#define __bgdexport( m, a )   m##_##a
#define BGD_ABI_EXPORT_EXACT
typedef struct { char * var; void * data_offset; int64_t size; int64_t elements; } DLVARFIXUP;
#define LOCADDR(m,a,b)    ((uint8_t *)((a)->h) + (uint64_t)(intptr_t)m##_locals_fixup[b].data_offset)
#define LOCQWORD(m,a,b)   (*(uint64_t *)LOCADDR(m,a,b))
#define LOCBYTE(m,a,b)    (*(uint8_t  *)LOCADDR(m,a,b))
#define LOCINT64(m,a,b)   (*(int64_t  *)LOCADDR(m,a,b))
#define LOCINT32(m,a,b)   (*(int32_t  *)LOCADDR(m,a,b))
#define LOCFLOAT(m,a,b)   (*(float    *)LOCADDR(m,a,b))
#define LOCDOUBLE(m,a,b)  (*(double   *)LOCADDR(m,a,b))
#else
#include "bgddl.h"
#include "dlvaracc.h"
#include "xstrings.h"
#endif

#ifdef __BGD3__

#include <bgdcore/gfx.h>

typedef bgc_graph  GRAPH;
typedef bgc_region REGION;

#define bitmap_get                      bgc_gfx_bitmap_get
#define gr_new_object                   bgc_gfx_new_object
#define gr_destroy_object               bgc_gfx_destroy_object
#define gr_register_instance_ctype_hook bgc_gfx_register_instance_ctype_hook
#define renderer_scaled_width           bgc_gfx_renderer_scaled_width
#define renderer_scaled_height          bgc_gfx_renderer_scaled_height
#define renderer_offset_x               bgc_gfx_renderer_offset_x
#define renderer_offset_y               bgc_gfx_renderer_offset_y
#define CPOINT_UNDEFINED                BGC_CPOINT_UNDEFINED

/* The 3D draws with OpenGL in SDL_gpu's context. BennuGD3 starts with Vulkan if it can, and its
   Vulkan SDL_gpu exposes neither the device nor the render pass: there the 3D cannot draw. */
#define G3D_HOST_RENDERER()             bgc_gfx_get_renderer()

/* The deferred clear (PS5/Vita) is a BennuGD2 addition: it does not exist in BennuGD3. */
#define G3D_HOST_NO_DEFERRED_CLEAR      1

#else   /* BennuGD2 */

#include "libbggfx.h"
#define G3D_HOST_RENDERER()             "opengl"

#endif

#endif /* LIBMOD_3D_HOST_H */
