/*
 * libmod_3d_lvl.h - binary level format (.lvl) of the Platforms / Corridor mode.
 *
 * A file stores the WHOLE level: all its planes (playable plane, background planes...) with their tile layers, and leaves
 * room for what comes next (objects, lights, zones, triggers) in blocks of their own. The editor and the game both read
 * and write it.
 *
 * Format (little endian):
 *   header   : "BLVL" | u16 version | u16 reserved
 *   blocks   : { char tag[4] | u32 size | data[size] } ... up to the end of the file
 *              a reader IGNORES the blocks it does not know (so types can be added without breaking old versions)
 *   "PLAN"   : u16 plane index | u16 width | u16 height | u8 layers | layers * (width*height) bytes (row 0 = TOP row of the map)
 *              layers 0..2 = R, G, B of the old PNG; 3..5 = <level>.capas.png
 */
#ifndef LIBMOD_3D_LVL_H
#define LIBMOD_3D_LVL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_LVL_MAX_PLANES 8
#define G3D_LVL_LAYERS     8
#define G3D_LVL_VERSION    1

typedef struct G3DLvl G3DLvl;

G3DLvl *g3d_lvl_new(void);
void    g3d_lvl_free(G3DLvl *l);
G3DLvl *g3d_lvl_load(const char *path);                 /* NULL if it does not exist or is not valid */
int     g3d_lvl_save(const G3DLvl *l, const char *path); /* 1 = bien */

int     g3d_lvl_plane_count(const G3DLvl *l);            /* there are planes 0..count-1 */
int     g3d_lvl_plane_exists(const G3DLvl *l, int plane);
int     g3d_lvl_width(const G3DLvl *l, int plane);
int     g3d_lvl_height(const G3DLvl *l, int plane);
/* creates (or resizes, emptying) a plane */
int     g3d_lvl_plane_alloc(G3DLvl *l, int plane, int w, int h);
void    g3d_lvl_plane_remove(G3DLvl *l, int plane);
/* pointer to the cells of a layer (w*h bytes) for bulk editing; NULL if it does not exist */
uint8_t *g3d_lvl_layer(G3DLvl *l, int plane, int layer);
int     g3d_lvl_cell(const G3DLvl *l, int plane, int layer, int x, int y);   /* 0 if outside */

/* Links between objects (LNKS block): text, one line per object  plane|x|y|name|targets  (targets separated by commas).
   Doors, buttons, targets and portals are named and linked by their name. Empty string = none. */
const char *g3d_lvl_links(const G3DLvl *l);
void        g3d_lvl_set_links(G3DLvl *l, const char *text);

#ifdef __cplusplus
}
#endif
#endif
