/* libmod_3d_host.h - lo poco que el modulo (libmod_3d.c) usa del anfitrion: BennuGD2 o BennuGD3.
 *
 * El motor (g3d.h, g3d_api.c y el resto de .c) no conoce a ninguno de los dos. Solo el modulo
 * habla con el interprete, y lo hace con los mismos nombres en los dos: aqui se traducen los de
 * BennuGD2 a la API publica de libbgd3core (bgc_*). En BennuGD3 no se toca nada de su nucleo:
 * el modulo se compila aparte como libmod3_3d (bgdmodules/libmod_3d/CMakeLists.txt del fork de BennuGD3).
 */
#ifndef LIBMOD_3D_HOST_H
#define LIBMOD_3D_HOST_H

#ifdef G3D_NATIVE
/* BennuGD3 en C nativo (bgd3c -t c): sin interprete. Los envoltorios de libmod_3d.c se compilan tal cual
   contra libbgd3core: INSTANCE es bgc_instance y las cadenas son punteros (bgdcore/native_compat.h).
   Los desplazamientos de las locales los rellena el @init del manifiesto con $loc() (bgd3/gen_native.py). */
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

/* El 3D dibuja con OpenGL en el contexto de SDL_gpu. BennuGD3 arranca con Vulkan si puede, y su
   SDL_gpu Vulkan no expone el dispositivo ni la pasada de dibujo: ahi el 3D no puede dibujar. */
#define G3D_HOST_RENDERER()             bgc_gfx_get_renderer()

/* El borrado aplazado (PS5/Vita) es un anadido de BennuGD2: en BennuGD3 no existe. */
#define G3D_HOST_NO_DEFERRED_CLEAR      1

#else   /* BennuGD2 */

#include "libbggfx.h"
#define G3D_HOST_RENDERER()             "opengl"

#endif

#endif /* LIBMOD_3D_HOST_H */
