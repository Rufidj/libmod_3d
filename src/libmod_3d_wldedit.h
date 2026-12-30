/*
 * libmod_3d_wldedit.h - changing a .wld map with layers: what the plan mode of editor3d does. It lives in the engine
 * so the editor and the game share it, and what the editor shows is what the game loads.
 *
 * A layer is a planar graph of walls; each wall names the sector on each of its sides (-1 = nothing). These
 * operations keep that true: drawing a sector splits the walls it crosses and gives each piece of its outline the
 * right sectors; deleting and joining sectors remove the walls that no longer divide anything. Coordinates in metres.
 */
#ifndef __LIBMOD_3D_WLDEDIT_H
#define __LIBMOD_3D_WLDEDIT_H

#include "libmod_3d_wldmap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define G3D_WLDEDIT_EPS 1e-4    /* metres: points closer than this are the same point */

/* results below 0 */
enum {
    G3D_WLDEDIT_BAD_ARGS   = -1,    /* no map, no such layer, sector or vertex, a number that is not finite */
    G3D_WLDEDIT_TOO_SMALL  = -2,    /* fewer than three different points, or no area */
    G3D_WLDEDIT_SELF_CROSS = -3,    /* the outline crosses itself */
    G3D_WLDEDIT_CROSSES    = -4,    /* moving the vertex would make its walls cross others */
    G3D_WLDEDIT_NO_LAYER   = -5     /* a stair or a hole needs a layer above (below) that there is not */
};

/* a copy of the whole map (for undo); NULL if map is NULL */
G3DWldMap *g3d_wldmap_copy(const G3DWldMap *map);

/* ---- finding things in a layer ---- */
/* the vertex nearest to (x, z) within r, -1 if none */
int g3d_wldedit_find_vertex(const G3DWldLayer *l, double x, double z, double r);
/* the wall nearest to (x, z) within r, -1 if none; *px, *pz = the nearest point on it (may be NULL) */
int g3d_wldedit_find_wall(const G3DWldLayer *l, double x, double z, double r, double *px, double *pz);
/* the walls that name sector s on a side (an array to free(), NULL if none); returns how many */
int g3d_wldedit_sector_walls(const G3DWldLayer *l, int s, int **walls);

/* ---- changing a layer ---- */
/* the vertex at (x, z): an existing one, a new one splitting the wall it lies on, or a new loose one */
int g3d_wldedit_vertex_at(G3DWldLayer *l, double x, double z);
/* split wall w at its point nearest to (x, z); returns the new vertex (or an end of the wall if the point is one) */
int g3d_wldedit_split_wall(G3DWldLayer *l, int w, double x, double z);

/* Draw a sector: the closed outline xz (x, z pairs, n points, either way round). Inside it the new sector takes the
   place of whatever touched the outline from inside (a room drawn in a yard cuts it out of the yard; a pillar inside
   the room that the outline does not touch stays). The sector is a copy of `like` (NULL: a copy of the sector the
   outline was drawn in, or a 3 m room if there is none); new walls are copies of `wall_like` (NULL: graphic 1).
   Returns the new sector, or a G3D_WLDEDIT_* error (the layer is then unchanged). */
int g3d_wldedit_draw_sector(G3DWldMap *map, int layer, const double *xz, int n,
                            const G3DWldSector *like, const G3DWldWall *wall_like);

/* Move vertex v to (x, z). On another vertex they become one. Refused (G3D_WLDEDIT_CROSSES, nothing changed) if its
   walls would cross other walls. Returns the vertex (its index may change if it was joined), or an error. */
int g3d_wldedit_move_vertex(G3DWldMap *map, int layer, int v, double x, double z);

/* Delete sector s: its area becomes nothing (closed in by other sectors, nothing is a solid block, as in DIV).
   Sectors after it move down one place. 0 or an error. */
int g3d_wldedit_delete_sector(G3DWldMap *map, int layer, int s);
/* Join sector s into sector `into` (the walls between them go). Returns the index `into` has afterwards, or an error. */
int g3d_wldedit_merge_sector(G3DWldMap *map, int layer, int s, int into);

/* Rename the sectors walls name to what the builder sees on their sides (what is built does not change). The
   operations above end with it; call it on a map from elsewhere before editing it. Returns how many walls changed. */
int g3d_wldedit_resync(G3DWldMap *map, int layer);

/* Clean a layer: walls with no length, the same sector on both sides or repeated; vertices without walls; sectors
   without walls. remap (may be NULL): filled with the new index of every old sector (-1 = gone); it needs room for
   l->nsector entries as they were before. */
void g3d_wldedit_tidy(G3DWldLayer *l, int *remap);

/* ---- tools that build several pieces at once (all or nothing: on an error the map is unchanged) ---- */
/* The way a stair climbs */
enum { G3D_WLDEDIT_UP_PZ = 0, G3D_WLDEDIT_UP_NZ, G3D_WLDEDIT_UP_PX, G3D_WLDEDIT_UP_NX };
/* A stair in the rectangle (x0, z0)-(x1, z1) of layer `layer`, climbing towards `dir`, up to the floor of the layer just
   above: steps of at most 35 cm, the last riser is the edge of the slab above. The steps copy `like` (their ceiling
   open; on an upper floor solid down to the slab), and in the layer above the rectangle becomes a hole (a copy of the
   sector there, without floor). Returns the number of steps, or an error. */
int g3d_wldedit_stair(G3DWldMap *map, int layer, double x0, double z0, double x1, double z1, int dir,
                      const G3DWldSector *like, const G3DWldWall *wall_like);
/* A closed lift: a shaft (x0, z0)-(x1, z1) from layer `layer` up to layer `top` (-1: the highest), walled on every layer
   (20 cm) with a sliding landing door of 1 m (two leaves) on side `side` (0: -z, 1: +z, 2: -x, 3: +x), the cabin (2.5 m high) at the bottom and
   a hole above it on the other layers; all with tag `tag`, which joins the cabin to its doors. tex: graphics of the cabin
   floor, its ceiling, its walls and of the landing doors (0: the wall's). 0 or an error. */
int g3d_wldedit_lift(G3DWldMap *map, int layer, int top, double x0, double z0, double x1, double z1, int side, int tag,
                     const int tex[4], const G3DWldWall *wall_like);
/* A hole through the floor of layer `layer`: there the sector becomes floorless, and in the layer just below the
   ceiling opens (if there is one). 0 or an error. */
int g3d_wldedit_hole(G3DWldMap *map, int layer, const double *xz, int n, const G3DWldWall *wall_like);

/* ---- layers ---- */
/* a new layer at the end, a copy of layer `from` (its vertices, walls, sectors and flags) at `elevation`; returns its
   index or an error */
int g3d_wldedit_copy_layer(G3DWldMap *map, int from, const char *name, float elevation);
/* remove a layer; 0 or an error */
int g3d_wldedit_remove_layer(G3DWldMap *map, int layer);
/* move layer `layer` to place `to` in the list; 0 or an error */
int g3d_wldedit_move_layer(G3DWldMap *map, int layer, int to);

#ifdef __cplusplus
}
#endif

#endif
