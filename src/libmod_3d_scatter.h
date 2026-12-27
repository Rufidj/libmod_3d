/*
 * libmod_3d_scatter.h - Scattered vegetation and props
 *
 * What stops a terrain looking generated is rarely the terrain: it is what
 * grows on it. A slope with grass in the flats, rocks where it steepens and
 * nothing below the waterline reads as a place; the same slope bare reads as a
 * mesh.
 *
 * Scattering means thousands of copies, so each kind becomes ONE instance group
 * (see libmod_3d_instance.h) drawn in a single call with distance and frustum
 * culling. Placing them as ordinary entities would mean thousands of draw calls
 * and a scene file to match.
 *
 * The placements live in their own file next to the scene, not in the scene
 * text: ten thousand trees would drown it, and a game only needs one line to
 * load them back.
 */

#ifndef __LIBMOD_3D_SCATTER_H
#define __LIBMOD_3D_SCATTER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Folder from which asset paths are resolved. What is SAVED is always
   a path relative to the project ("Assets/pino.glb"), which is what a
   game needs: it runs from the project folder. The editor does not -- it runs from
   its own directory -- so it tells here where the project is. With that
   the same file works for both. */
void g3d_scatter_set_base(const char *dir);

/* Drop everything scattered (and its instance groups). */
void g3d_scatter_clear(void);

/* Record one placement of `asset` (a path relative to the project, e.g.
   "Assets/tree.glb"). Returns the index within its kind, or -1.
   This only stores it -- nothing is drawn until g3d_scatter_build(). */
int g3d_scatter_add(const char *asset, float x, float y, float z,
                    float yaw_deg, float scale);

/* Sway of a SPECIES. A pine sways; a rock does not. Applying it to the whole
   scatter equally is what left stones swaying. */
void  g3d_scatter_set_kind_wind(const char *asset, float wind);
float g3d_scatter_get_kind_wind(int kind);

/* Distance at which a species stops being drawn (0 = engine default,
   250 units). Together with g3d_instances_set_lod_distance -- which switches to a
   low-poly mesh in the distance and comes OFF by default -- it is what sustains a
   forest of thousands of copies. */
/* Whether a species blocks the way. The engine's static colliders are a
   bounded array (512 boxes), so this is for trunks and big rocks, not
   for grass: g3d_scatter_solid_placed() tells how many actually fitted. */
/* Index of a species by its asset (creates it if needed). This is what ties a
   BennuGD PROCESS to its forest: it is stored in the `entity` local. */
int  g3d_scatter_group(const char *asset);

/* Dumps the settings of a species by index. Used by the process hook
   every frame, with the wind / draw_dist / solid locals. */
void g3d_scatter_kind_apply(int kind, float wind, float dist, int solid);

void g3d_scatter_set_kind_solid(const char *asset, int solid);
int  g3d_scatter_get_kind_solid(int kind);
int  g3d_scatter_solid_placed(void);

/* Edit an already scattered instance: move it, rotate it, resize it or
   remove it. `g3d_scatter_pick` gives the one nearest to a ground point, which is
   how one is selected with the mouse. After editing, call
   g3d_scatter_build() again. */
int g3d_scatter_set(int kind, int index, float x, float y, float z,
                    float yaw_deg, float scale);
int g3d_scatter_remove(int kind, int index);
int g3d_scatter_pick(float x, float z, float radius, int *out_kind, int *out_index);

void  g3d_scatter_set_kind_distance(const char *asset, float dist);
float g3d_scatter_get_kind_distance(int kind);

/* Build (or rebuild) the instance groups from what has been recorded. Loads
   each asset once. `wind_scale` multiplies the sway each kind was authored with
   (1 = as authored). Devuelve cuantas ESPECIES se montaron -- cada una puede
   ocupar varios grupos, uno por pieza del modelo. */
int g3d_scatter_build(float wind_scale);

/* Everything recorded, and how many kinds. */
int g3d_scatter_count(void);
int g3d_scatter_kinds(void);

/* Read what was scattered: species by species and placement by placement. It exists
   so one can CHECK that what was saved comes back exact -- a correct count with
   wrong positions is the bug that goes unseen until the work is already lost.
   `out5` receives { x, y, z, yaw, scale }. */
const char *g3d_scatter_kind_asset(int kind);
int  g3d_scatter_kind_count(int kind);
int  g3d_scatter_get(int kind, int index, float *out5);

/* How many instance groups a species takes: one per model piece
   (trunk, leaves...), skipping outline shells. */
int  g3d_scatter_kind_groups(int kind);

/* The placements file. Binary, one block per kind. Saving with nothing
   scattered removes the file, so a scene that no longer has vegetation does not
   keep loading yesterday's. */
int g3d_scatter_save(const char *path);

/* Load and build in one go -- this is what a generated game calls. Returns the
   number of placements loaded, or 0 (no file is not an error: it just means
   this scene has nothing scattered). */
int g3d_scatter_load(const char *path, float wind);

void g3d_scatter_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* __LIBMOD_3D_SCATTER_H */
