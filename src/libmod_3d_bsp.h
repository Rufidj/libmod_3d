/*
 * libmod_3d_bsp.h - Maps of Quake (BSP version 29) and Half-Life (version 30) as models of the engine.
 *
 * A BSP map is a true 3D map, already compiled: polygons in any direction. It is not a .wld (no sectors to edit in
 * the plan): it becomes a static model (its faces grouped by texture, solid: G3D_COLLIDER_ADD_MODEL), a model of its
 * liquids (water, slime, lava: not solid), its sky and its entities (the player starts, the lights, the doors...: a
 * class and its keys, for the game). The lights of the map ("light" entities) light it with the lights of the engine.
 *
 * The data: a .bsp file, a .pak, or a folder (its .pak files and its loose maps, also in maps/). The colours of Quake
 * are in gfx/palette.lmp (in pak0.pak) or a palette.lmp next to the map; Half-Life's textures carry their own.
 * Its doors, platforms and buttons (func_door, func_door_secret, func_plat, func_button, and Half-Life's
 * func_door_rotating) are models of their own that
 * move as in Quake (g3d_bsp_movers_spawn): a door opens to whoever comes near, a platform rises when stepped on, a
 * button is pressed by touching it; "target" / "targetname" link them with the triggers (trigger_once, _multiple,
 * _relay, _counter, _teleport). Without weapons, what Quake opens by shooting opens by touching. The brush models of
 * the triggers are not drawn. The game data is never part of the engine: whoever plays brings it.
 */
#ifndef __LIBMOD_3D_BSP_H
#define __LIBMOD_3D_BSP_H

#include "libmod_3d_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct G3DBsp G3DBsp;

/* data: a .bsp, a .pak or a folder. NULL if nothing can be read (the reason goes to the log) */
G3DBsp *g3d_bsp_open(const char *data);
void    g3d_bsp_close(G3DBsp *b);
/* only textures: the .wad files of folders or files separated by ';' (and a palette.lmp: Quake's .wad have none) */
G3DBsp *g3d_bsp_open_wads(const char *list);
int     g3d_bsp_has_palette(const G3DBsp *b);           /* 0: Quake's colours were not found (grey shades) */

/* its maps ("e1m1"...): how many, the name of map i ("" if none) */
int         g3d_bsp_map_count(const G3DBsp *b);
const char *g3d_bsp_map_name(const G3DBsp *b, int i);

/* What a map becomes, without the GPU. Positions in metres of the engine (y up); scale: metres per unit (0 = 1/32:
   Quake's player, 56 units, is 1.75 m; 1/40 for Half-Life's, 72 units: 1.8 m). Half-Life's textures that a map does
   not carry come from the .wad files of the data */
enum { G3D_BSP_SOLID = 0, G3D_BSP_LIQUID = 1, G3D_BSP_SKY = 2 };
typedef struct { int tex; int kind; G3DVertex *v; int n; int mover; float alpha; float *lm; } G3DBspPart;  /* triangles of one
                                                       texture; of the world (mover -1) or of mover `mover`; alpha: see-through
                                                       (Half-Life's glass: a "rendermode" with a "renderamt"), 0 opaque */
typedef struct { char key[32]; char *value; } G3DBspPair;
typedef struct { G3DBspPair *kv; int n; float pos[3]; float yaw; } G3DBspEntity;
/* what moves (or fires): a brush entity. Its offset from where the map draws it: base at rest, then along seg[0] and
   seg[1] when it opens (a platform rests down: base is its drop) */
enum { G3D_BSP_DOOR = 1, G3D_BSP_SECRET, G3D_BSP_PLAT, G3D_BSP_BUTTON, G3D_BSP_TRIGGER, G3D_BSP_TELEPORT, G3D_BSP_ROTATE, G3D_BSP_CHANGE,
       G3D_BSP_TRAIN, G3D_BSP_TRACKTRAIN };
/* G3D_BSP_TRAIN (func_train) goes from path_corner to path_corner without turning; base is its point that goes onto
   them (Quake: its lowest corner; Half-Life: its middle). G3D_BSP_TRACKTRAIN (Half-Life's func_tracktrain) follows its
   path_track turning to face the way it goes; base is its origin. speed: metres a second */
/* G3D_BSP_ROTATE (func_door_rotating): it turns round a vertical axis through base, seg[0][0] degrees (speed: degrees
   a second), away from whoever opens it */
typedef struct {
    int ent, model, kind;
    float mn[3], mx[3];                                 /* its box where the map draws it */
    float base[3], seg[2][3]; int nseg;
    float speed, wait;                                  /* metres a second; seconds open (-1: it stays) */
    int group;                                          /* doors that touch open together: the first of them */
} G3DBspMover;
typedef struct {
    G3DBspPart *part; int npart;
    G3DBspMover *mov; int nmov;
    G3DBspEntity *ent; int nent;
    int ntex;                                           /* its textures: 0 .. ntex - 1 */
    int sky;                                            /* the texture of the sky, -1 none */
    double scale;
    float feet;                                         /* from a player's origin down to its feet, in metres */
    char (*texname)[16];                                /* a .map's: the names of its textures */
    void *vol;                                          /* where its liquids are (for g3d_bsp_map_liquid) */
    int halflife;                                       /* Half-Life's (BSP 30, Valve's .map): its flags mean other things */
    unsigned char *lmap; int lmw, lmh;                  /* its baked light (RGBA, the parts' lm: 2 per vertex), NULL none */
    float lmscale;                                      /* how bright its texels are drawn */
} G3DBspMap;

/* map `name` (or the path of a .bsp); NULL if there is no such map or it is not of version 29 / 30 */
G3DBspMap  *g3d_bsp_map(const G3DBsp *b, const char *name, double scale);
void        g3d_bsp_map_free(G3DBspMap *m);
const char *g3d_bsp_entity_value(const G3DBspEntity *e, const char *key);   /* "" if it has no such key */
/* texture t of map `map` as RGBA (malloc'd), and its name; the sky: its back layer with its clouds over it. A masked
   texture ('{') has holes. NULL if the map does not carry it (Half-Life's textures in WAD files) */
unsigned char *g3d_bsp_image(const G3DBsp *b, const char *map, int t, int *width, int *height, char name[16]);

/* the liquid a point (metres of the engine) is in: G3D_BSP_WATER, _LAVA, _ACID or 0 (the values of the .wld's) */
enum { G3D_BSP_WATER = 1, G3D_BSP_LAVA = 2, G3D_BSP_ACID = 3 };
int g3d_bsp_map_liquid(const G3DBspMap *m, float x, float y, float z);

/* A .map (the source of a map: Quake's, or Valve's 220 of Half-Life, as J.A.C.K., Hammer or TrenchBroom save it), with
   the textures of the .wad files of b (b may be NULL: a check of a colour of its own for each texture). scale 0: 1/32,
   or 1/40 for Valve's (Half-Life's player, 72 units, is 1.8 m). Then everything of the BSP's below works on it */
G3DBspMap *g3d_qmap(const G3DBsp *b, const char *file, double scale);

/* ---- loaded in the engine (needs the GPU): the last map loaded ---- */
G3DModel *g3d_bsp_load(G3DBsp *b, const char *name, double scale);   /* the solid model; NULL on failure */
G3DModel *g3d_qmap_load(G3DBsp *b, const char *file, double scale);   /* the same of a .map */
float     g3d_bsp_feet(void);                          /* from a player's origin to its feet, metres */
G3DModel *g3d_bsp_liquids(void);                       /* its liquids, NULL if none */
void     *g3d_bsp_sky_texture(void);                   /* its sky (a G3DTexture), NULL if none */
int       g3d_bsp_entity_count(void);
const G3DBspEntity *g3d_bsp_entity(int i);
int       g3d_bsp_entity_find(const char *classname, int from);   /* the next with that class from `from`; -1 */
void      g3d_bsp_set_lights(float strength);         /* its "light" entities as lights (0 = off, the default) */
int       g3d_bsp_light_count(void);
void      g3d_bsp_frame_lights(Vec3 cam);              /* for g3d_frame_lights_build */
/* its doors, platforms, buttons and triggers in scene `scene` (those of before go): how many move */
int       g3d_bsp_movers_spawn(int scene);
void      g3d_bsp_movers_clear(void);
void      g3d_bsp_frame_movers(double seconds);        /* each frame: they open, close, carry and fire */
int       g3d_bsp_mover_count(void);
int       g3d_bsp_mover_state(int i);                  /* 0 at rest, 1 opening, 2 open, 3 closing; -1 none */
int       g3d_bsp_fire(const char *targetname);        /* uses what has that name, as a button: how many */
/* changing map (trigger_changelevel): the map somebody went into ("" none). Once the game has loaded it,
   g3d_bsp_arrive puts that character where it comes in (Half-Life: at the same place from its info_landmark): 1, or 0
   if the new map has no such landmark (Quake: at the start) */
const char *g3d_bsp_next_map(void);
int       g3d_bsp_arrive(int char_id);
/* its trains carry who rides them (in them or on them): the degrees one turned character char_id since this was last
   asked, to turn its view with it (as also on arriving in the train of the next map: Half-Life's "globalname") */
float     g3d_bsp_ride_turn(int char_id);
/* the liquid of the last map a point is in (0 none), and the height of its surface over the point (-1e9 if it is in
   none). Characters swim in its water and acid once it covers them to the chest, as in a .wld */
int       g3d_bsp_liquid_at(float x, float y, float z);
float     g3d_bsp_liquid_surface(float x, float y, float z);
/* the last map out of memory (its models, textures, sky, movers): the game destroys its entities first */
void      g3d_bsp_unload(void);
/* the baked light of the maps loaded from now on (a BSP's lightmaps): its brightness, 1 as in the games, 0 none (lit by
   the engine's lights: G3D_BSP_LIGHTS). With it, the map's lights (g3d_bsp_set_lights) are not drawn on the map */
void      g3d_bsp_set_lightmaps(float brightness);

#ifdef __cplusplus
}
#endif

#endif
