/*
 * libmod_3d_wld.h - DIV Games Studio 2 "mode 8" maps (.wld) as a modern 3D level.
 *
 * A .wld is a 2D map of regions (sectors): each region has a floor height, a ceiling height and
 * textures, and walls separate one region from another (or from the void). The new .wld can stack several of
 * those drawings (layers: the floors of a building); see libmod_3d_wldmap.h. The loader rebuilds it as
 * real geometry (floors, ceilings, walls and steps) in a static G3DModel, so the level gets the
 * lighting, shadows, collision and the rest of the engine. Written from the file format; no DIV code.
 *
 * Coordinates: map x -> world X, map y (as the DIV editor shows it, y down) -> world Z, heights -> Y.
 * Everything is multiplied by `scale` (map units -> world units; 0 = 1/40, so a 64-unit DIV character is 1.6 m).
 */
#ifndef __LIBMOD_3D_WLD_H
#define __LIBMOD_3D_WLD_H

#include "libmod_3d_mesh.h"
#include "libmod_3d_wldmap.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Gives the texture of graphic `code` (a G3DTexture*, already on the GPU) and its size in pixels, or
   NULL if there is none. The host takes it from wherever the graphics are (a BennuGD FPG). It is asked
   once per code. */
typedef void *(*g3d_wld_texture_fn)(void *user, int code, int *width, int *height);

/* The image files of a map (its textures of kind G3D_WLD_TEX_PNG): the module sets a loader that gives a texture
   (G3DTexture*) and its size; with none those textures are missing. */
typedef void *(*g3d_wld_file_fn)(const char *path, int *width, int *height);
void g3d_wld_set_file_loader(g3d_wld_file_fn fn);

/* Each frame: shows the frame of the moment of the animated textures of the maps built (seconds: any clock) */
void g3d_wld_frame_anim(double seconds);

/* Load a .wld into a static model (one submesh per texture). NULL on failure. The map is remembered
   as "the last .wld" for the queries below. */
G3DModel *g3d_wld_load(const char *path, float scale, g3d_wld_texture_fn tex, void *user);

/* The same from a map in memory (the editor builds the one it is changing). The map is not kept: it can be changed
   or freed afterwards. name: for the log and the model (NULL = the map's title). */
G3DModel *g3d_wld_build(const G3DWldMap *map, g3d_wld_texture_fn tex, void *user, const char *name);

/* The geometry of a map without the GPU: for each graphic, its triangles (n vertices, three per triangle). It also
   becomes "the last .wld" for the queries below. Returns how many parts (-1 if map is NULL). */
typedef struct { int code; void *tex; G3DVertex *v; int n; float alpha; } G3DWldPart;   /* alpha: 0 = opaque, else glass */
int  g3d_wld_geometry(const G3DWldMap *map, g3d_wld_texture_fn tex, void *user, G3DWldPart **parts);
void g3d_wld_geometry_free(G3DWldPart *parts, int n);

/* Problems of a map, for the editor (and G3D_WLD_CHECK). Layers over layers are compared by sampling points of their
   sectors. Returns how many; *issues is an array to free() (NULL = only count them). */
enum {
    G3D_WLD_ISSUE_BAD_VERTEX = 1,   /* a wall names a vertex that does not exist         (other_sector = the wall) */
    G3D_WLD_ISSUE_ZERO_WALL,        /* a wall with both ends at the same place            (other_sector = the wall) */
    G3D_WLD_ISSUE_CROSSING,         /* two walls of a layer cross, overlap or touch away from their ends */
    G3D_WLD_ISSUE_LAYERS_CROSS,     /* a sector is under one of a higher layer but stands higher than its slab */
    G3D_WLD_ISSUE_CEIL_IN_SLAB,     /* a ceiling goes into the slab of the layer above */
    G3D_WLD_ISSUE_GAP_UNDER_SLAB,   /* a gap between a ceiling and the slab above (only a warning) */
    G3D_WLD_ISSUE_FLAG_OUTSIDE      /* a flag outside every sector of its layer           (other_sector = its number) */
};
typedef struct {
    int    kind;                    /* G3D_WLD_ISSUE_* */
    int    level;                   /* G3D_LOG_ERROR or G3D_LOG_WARN */
    int    layer, sector;           /* where (-1 = no sector) */
    int    other_layer, other_sector;
    double x, z;                    /* a point of the plan to show */
    char   text[160];               /* in English, for the log */
} G3DWldIssue;
int g3d_wld_check(const G3DWldMap *map, G3DWldIssue **issues);

/* One layer as the builder sees it, for the editor: which sector is at a point of the plan (the same answer the
   built map gives) and the floor of every sector as triangles, to fill them in a plan view. It is a copy: the map can
   change afterwards (build a new one). */
typedef struct G3DWldPlan G3DWldPlan;
G3DWldPlan *g3d_wld_plan(const G3DWldMap *map, int layer);       /* NULL if there is no such layer */
void        g3d_wld_plan_free(G3DWldPlan *plan);
int         g3d_wld_plan_sector_at(const G3DWldPlan *plan, double x, double z);   /* -1 = none */
/* the sectors on the two sides of the wall from (ax, az) to (bx, bz) (its ends exactly as in the layer), as the builder
   sees them: no sampling, so a sliver between two walls cannot fool it. 0 if there is no such wall. */
int         g3d_wld_plan_wall_sides(const G3DWldPlan *plan, double ax, double az, double bx, double bz, int *s1, int *s2);
/* triangles of the faces: *xz holds x, z of the three corners (6 doubles a triangle), *sector the sector of each one.
   Returns how many triangles. Both arrays belong to the plan. */
int         g3d_wld_plan_triangles(const G3DWldPlan *plan, const double **xz, const int **sector);

/* Of the last loaded .wld: */
int   g3d_wld_flag_count(void);
/* Position of flag `number` (the number given in the DIV editor), on the floor of its region.
   0 if there is no such flag. */
int   g3d_wld_flag(int number, float *x, float *y, float *z);
/* Floor and ceiling height (world units) at world (x, z) in the first layer; 0 if outside the map. */
int   g3d_wld_heights(float x, float z, float *floor_y, float *ceil_y);
/* With a height, for maps with several floors over the same point (world x, y, z):
   - the floor a point stands on (the highest one not above it), -G3D_WLD_NONE if there is none;
   - the ceiling over it (a ceiling, or the underside of a floor of a higher layer), G3D_WLD_NONE if open;
   - the tag of the sector it stands in, -1 if none. */
#define G3D_WLD_NONE 1000000.0f
float g3d_wld_floor_at(float x, float y, float z);
float g3d_wld_ceil_at(float x, float y, float z);
int   g3d_wld_tag_at(float x, float y, float z);
/* Code of the background (sky) graphic of the map, 0 if none. */
int   g3d_wld_sky_code(void);

/* Lights of the covered rooms (regions with a ceiling texture: the sun does not reach them): one point light in a
   small room, a grid of them in a big one, just under the ceiling. Off (strength 0) until asked for; r,g,b = 0 keeps
   the colour (warm white). They assume the model was placed at the origin without scaling. */
void  g3d_wld_set_lights(float strength, float r, float g, float b);
int   g3d_wld_light_count(void);
/* called while the frame's lights are built (libmod_3d_light.c) */
void  g3d_wld_frame_lights(Vec3 cam);

#ifdef __cplusplus
}
#endif

#endif
