/*
 * libmod_3d_wldmap.h - A .wld map in memory, as the file has it: the data the editor changes and the loader builds.
 *
 * A map is a list of LAYERS (the floors of a building: Planta 0, Planta 1...). Each layer is a flat drawing, as a
 * whole DIV Games Studio 2 map is: vertices, walls between them and sectors (DIV's regions) on each side of the
 * walls, with a floor and a ceiling height. Inside a layer the walls do not cross; layers can lie over each other
 * freely. A DIV .wld is a map with one layer.
 *
 * Floors and holes: a sector with no floor graphic has no floor (a hole down to the layer below: a stairwell, a
 * shaft); with no ceiling graphic it is open upwards (the sky in DIV maps; the layer above in a building). Each
 * layer keeps to its own band of heights: the ceilings of a layer reach at most the underside of the slabs of the
 * layer above (g3d_wld_check tells when they do not). A stair climbs inside the lower layer, under an open ceiling,
 * and its last step is the edge of the slab above.
 *
 * Units: metres of the engine. x, z on the plan (z grows towards the bottom of the DIV editor), heights on y.
 * Sector heights are relative to the elevation of their layer. Textures are graphic codes (of a BennuGD FPG): one
 * texel of a graphic measures `texel` metres on the surfaces.
 *
 * Nothing here talks to the GPU or the interpreter: the editor links it as it is.
 */
#ifndef __LIBMOD_3D_WLDMAP_H
#define __LIBMOD_3D_WLDMAP_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { double x, z; } G3DWldVertex;

typedef struct {
    float floor_h, ceil_h;      /* metres, over the elevation of the layer */
    int   floor_tex, ceil_tex;  /* graphic codes; 0 = none (no ceiling graphic = open to the sky) */
    int   tag;                  /* for the scripts (DIV's tag) */
    float slab;                 /* metres: thickness of the floor as a solid slab (underside and edges drawn), 0 = none */
    int   slab_tex;             /* graphic of the underside of the slab; 0 = the floor's */
    int   move;                 /* G3D_WLD_MOVE_*: 0 = it stays still */
    float move_to;              /* lift: the height its floor goes to (over the elevation); a door opens up to ceil_h */
    float move_speed;           /* metres per second, 0 = the default (2) */
    float move_wait;            /* seconds open (door) or up (lift) before going back by itself; 0 = until used again */
    int   liquid;               /* G3D_WLD_LIQUID_*: 0 = none */
    float liquid_h;             /* metres: the surface of its liquid, over the elevation (above floor_h, or no liquid) */
    float bright;               /* 0..1: how lit the room is (its automatic lights); 0 = as always (1) */
    int   slope;                /* G3D_WLD_SLOPE_*: a ramp. 0 = flat */
    float slope_dir;            /* degrees: the way it goes up (0 = +z, 90 = +x, as the yaw of the objects) */
    float floor_to, ceil_to;    /* metres: the height of the floor / ceiling at its far end that way (at its near end
                                   they are floor_h / ceil_h) */
    int   key;                  /* a door that needs a key: G3D_WLD_KEY_* (bits; 0 = none). The game says which it
                                   holds (g3d_map_set_keys) */
} G3DWldSector;
#define G3D_WLD_KEY_BLUE   1
#define G3D_WLD_KEY_YELLOW 2
#define G3D_WLD_KEY_RED    4

/* a ramp (the slope field): the floor and/or the ceiling are a plane, from floor_h (ceil_h) at the end of the sector
   furthest back along slope_dir to floor_to (ceil_to) at its other end. A sector that moves stays flat */
#define G3D_WLD_SLOPE_FLOOR 1
#define G3D_WLD_SLOPE_CEIL  2

/* the liquid of a sector: a surface at liquid_h over its whole floor. Water and acid are swum in (the characters of the
   engine swim by themselves); lava is walked in. The game asks G3D_WLD_LIQUID_AT to hurt */
#define G3D_WLD_LIQUID_WATER 1
#define G3D_WLD_LIQUID_LAVA  2
#define G3D_WLD_LIQUID_ACID  3
#define G3D_WLD_LIQUIDS      3

/* sectors that move (the move field): a door is its ceiling, coming down to the floor (closed) and back up to ceil_h; a
   lift is its floor, going between floor_h and move_to; a cabin is a whole closed lift (see G3D_WLD_MOVE_CABIN). They are triggered by use (G3D_WLD_USE), by tag
   (G3D_WLD_MOVER_START) or, with G3D_WLD_MOVE_AUTO, by a character walking up to (door) or onto (lift) them. */
#define G3D_WLD_MOVE_DOOR  1
#define G3D_WLD_MOVE_LIFT  2
#define G3D_WLD_MOVE_CABIN 3    /* a closed lift: floor and ceiling go together (and its walls with them), stopping at the
                                   floor of every layer up to move_to; its landing doors are the doors with its tag */
#define G3D_WLD_MOVE_SLIDE 4    /* a sliding door: its leaf (a little thinner than the wall) slides along the doorway into
                                   the wall beside it; two leaves from the middle, or one to a side (the flags below) */
#define G3D_WLD_MOVE_KIND  0xff
#define G3D_WLD_MOVE_AUTO  0x100
#define G3D_WLD_MOVE_SLIDE_NEG 0x200   /* a sliding door with one leaf, going to the lower x (or z) end of its doorway */
#define G3D_WLD_MOVE_SLIDE_POS 0x400   /* ... to the higher end. Neither (or both): two leaves, from the middle */

typedef struct {
    int   v0, v1;               /* vertices of its layer */
    int   front, back;          /* sectors on each side, -1 = none */
    int   top, mid, bot;        /* graphic codes: over a lower ceiling, the wall itself / a window, under a step */
    float tex_x, tex_y;         /* texture offset, in texels */
    int   tag;
    int   flags;                /* G3D_WLD_WALL_*; 0 = as in DIV */
    int   btop, bmid, bbot;     /* seen from its back sector: its own graphics (0 = the same as the front; Doom's left side) */
    float btex_x, btex_y;       /* and their offset */
    float scale_x, scale_y;     /* how many texels of its graphics for each texel of the map (texel metres) across and
                                   down: 2 = the graphic half the size; 0 = 1 (Build stretches each wall its own way) */
    float bscale_x, bscale_y;   /* the same for its back graphics; 0 = 1 */
} G3DWldWall;

/* flags of a wall */
#define G3D_WLD_WALL_PANE 1     /* between two sectors: its middle graphic fills the opening (glass, a grille) */
#define G3D_WLD_WALL_SWITCH 2   /* using it (G3D_WLD_USE) starts everything with its tag, as G3D_WLD_MOVER_START */
#define G3D_WLD_WALL_ONCE   4   /* a switch that works only once */
#define G3D_WLD_WALL_UPPER_LOW 16   /* the graphic over a lower ceiling hangs from that ceiling (it moves with a door: Doom) */
#define G3D_WLD_WALL_LOWER_CEIL 32  /* the graphic under a higher floor is aligned from the ceiling (Doom's lower unpegged) */
#define G3D_WLD_WALL_MID_FLOOR 64   /* the middle graphic stands on the floor instead of hanging from the ceiling */
#define G3D_WLD_WALL_PANE_ONCE 128  /* a pane drawn once, its graphic's height, not repeated up and down (Doom's grilles) */

typedef struct {
    double x, z;                /* metres */
    int    number;              /* the number the map gives it (DIV's flags) */
} G3DWldFlag;

/* An object the map places: a model, a light, a fire, smoke, a zone. Every field at 0 means its usual value. */
#define G3D_WLD_OBJ_MODEL 1     /* path: a .glb/.gltf/.obj/.fbx, relative to the map; sx,sy,sz its scale (only sx:
                                   the three); r,g,b its tint (0 = none) */
#define G3D_WLD_OBJ_LIGHT 2     /* r,g,b colour (0 = warm white); p0 intensity (0 = 1); p1 range in metres (0 = 8) */
#define G3D_WLD_OBJ_FIRE  3     /* p0 size (0 = 1): flames, their light, smoke and embers */
#define G3D_WLD_OBJ_SMOKE 4     /* p0 size (0 = 1), p1 how much: 0..1 (0 = 1); r,g,b: light = white, dark = soot
                                   (0 = grey) */
#define G3D_WLD_OBJ_ZONE  5     /* an invisible box: sx wide, sy tall, sz deep (0 = 2 m), turned yaw; the game asks
                                   G3D_WLD_ZONE_AT where the player is. action: what happens when someone comes in */
#define G3D_WLD_OBJ_DOOR  6     /* a door made of a model (path, yaw, scale as MODEL) that turns on its left edge (its
                                   -x side; G3D_WLD_OBJ_HINGE_R: the right one): p0 how far it opens in degrees (0 =
                                   90; less than 0 = the other way), p1 its speed in degrees a second (0 = 120). Used
                                   as the other doors (G3D_WLD_USE, the tag with G3D_WLD_MOVER_START) */
#define G3D_WLD_OBJ_SOUND 7     /* a sound (path: a .wav or .ogg, relative to the map) the engine places and the game plays:
                                   p0 how far it is heard in metres (0 = 15), p1 its volume 0..1 (0 = 1). With
                                   G3D_WLD_OBJ_LOOP it loops: always (tag 0) or while something with its tag moves. Without:
                                   once each time something with its tag starts to move (or a zone starts its tag), or when
                                   the game asks (G3D_WLD_SOUND_PLAY). See G3D_WLD_SOUND_GAIN */
#define G3D_WLD_OBJ_KINDS 7
/* flags of an object */
#define G3D_WLD_OBJ_SOLID  1    /* a model: nothing goes through it (a box around it) */
#define G3D_WLD_OBJ_SHADOW 2    /* a light: it casts shadows */
#define G3D_WLD_OBJ_SPOT   4    /* a light: a cone towards yaw, pitch (p1 range; the cone 45 degrees) */
#define G3D_WLD_OBJ_HINGE_R 8   /* a door: it turns on its right edge */
#define G3D_WLD_OBJ_AUTO   16   /* a door: it opens to whoever comes up to it and closes 3 s after */
#define G3D_WLD_OBJ_ONCE   32   /* a zone: its action only the first time */
#define G3D_WLD_OBJ_LOOP   64   /* a sound: it loops */
/* what a zone does when someone comes in (action) */
#define G3D_WLD_ZONE_START    1 /* uses everything with tag `target` (doors, lifts, platforms), as G3D_WLD_MOVER_START */
#define G3D_WLD_ZONE_MESSAGE  2 /* its text is for the game to show while someone is in (G3D_WLD_OBJECT_TEXT) */
#define G3D_WLD_ZONE_TELEPORT 3 /* who comes in goes to flag number `target` */
#define G3D_WLD_ZONE_EXIT     4 /* who comes in leaves for map `path` (a .wld of the map's folder, or a map of the same
                                   data: "E1M2", "MAP02", "E1L2.MAP"; "" the game decides), to its flag `target` (0 =
                                   the start): G3D_WLD_NEXT_MAP, then G3D_WLD_ARRIVE */
typedef struct {
    int    kind;                /* G3D_WLD_OBJ_* */
    double x, z;                /* metres */
    float  y;                   /* over the floor under it */
    float  yaw, pitch, roll;    /* degrees */
    float  sx, sy, sz;
    float  r, g, b;             /* 0..1 */
    float  p0, p1;              /* what they mean depends on the kind */
    int    tag;                 /* for the game */
    int    flags;               /* G3D_WLD_OBJ_SOLID ... */
    char   name[32];            /* for the game: G3D_WLD_OBJECT_FIND */
    char   path[128];
    int    action;              /* a zone: G3D_WLD_ZONE_* (0 = nothing) */
    int    target;              /* the tag or the flag of the action */
    char   text[64];            /* a zone: its message */
} G3DWldObject;

typedef struct {
    char   name[32];
    float  elevation;           /* metres: the base of its sector heights */
    G3DWldVertex *vert;   int nvert,   capvert;
    G3DWldWall   *wall;   int nwall,   capwall;
    G3DWldSector *sector; int nsector, capsector;
    G3DWldFlag   *flag;   int nflag,   capflag;
    G3DWldObject *obj;    int nobj,    capobj;
} G3DWldLayer;

/* A texture of the map: what a graphic code means when it is not simply that graphic of the FPG. Codes the map
   does not list are the graphics of the FPG, as always. */
#define G3D_WLD_TEX_GRAPH 0     /* a graphic of the FPG (first; 0 = the same code), with the properties below */
#define G3D_WLD_TEX_PNG   1     /* an image file: path, relative to the map */
#define G3D_WLD_TEX_ANIM  2     /* graphics first .. first + count - 1 of the FPG, fps frames per second */
typedef struct {
    int   code;                 /* the code sectors and walls use */
    int   kind;                 /* G3D_WLD_TEX_* */
    int   first, count;
    float fps;
    float alpha;                /* 0 (or 1) = opaque; between 0 and 1: glass, drawn blended with this opacity */
    char  path[128];
} G3DWldTex;

typedef struct {
    G3DWldLayer *layer; int nlayer, caplayer;
    G3DWldTex   *tex;   int ntex,   captex;
    float texel;                /* metres per texel of the graphics */
    int   sky;                  /* graphic code of the sky, 0 = none */
    char  title[32];
    char  fpg[128];             /* the graphics the editor shows: a file next to the map ("" = none given) */
    char  dir[256];             /* not saved: the folder of the file, for the paths of the textures ("" = current) */
} G3DWldMap;

G3DWldMap   *g3d_wldmap_new(float texel);
void         g3d_wldmap_free(G3DWldMap *map);
G3DWldLayer *g3d_wldmap_add_layer(G3DWldMap *map, const char *name, float elevation);

/* each returns the index of what it added */
int g3d_wldmap_add_vertex(G3DWldLayer *l, double x, double z);
int g3d_wldmap_add_sector(G3DWldLayer *l, const G3DWldSector *s);
int g3d_wldmap_add_wall(G3DWldLayer *l, const G3DWldWall *w);
int g3d_wldmap_add_flag(G3DWldLayer *l, double x, double z, int number);
int g3d_wldmap_add_object(G3DWldLayer *l, const G3DWldObject *o);
int g3d_wldmap_remove_object(G3DWldLayer *l, int index);   /* 1 = removed */

/* the textures of the map: set adds or replaces the one with that code; NULL / 0 when there is none */
int              g3d_wldmap_set_tex(G3DWldMap *map, const G3DWldTex *t);
const G3DWldTex *g3d_wldmap_find_tex(const G3DWldMap *map, int code);
int              g3d_wldmap_remove_tex(G3DWldMap *map, int code);

/* Read a .wld from memory or from a file. scale: metres per DIV map unit (0 = 1/40: the 64 units of a DIV character
   are 1.6 m); it only applies to DIV maps. NULL on failure (the reason goes to the log). */
G3DWldMap *g3d_wldmap_read(const unsigned char *buf, long size, float scale);
G3DWldMap *g3d_wldmap_load(const char *path, float scale);

/* Write the map in the format with layers. g3d_wldmap_write gives a buffer to free(); g3d_wldmap_save writes a file
   (through a temporary one, so a failure never leaves it half written). 1 = done. */
int g3d_wldmap_write(const G3DWldMap *map, unsigned char **buf, long *size);
int g3d_wldmap_save(const G3DWldMap *map, const char *path);

#ifdef __cplusplus
}
#endif

#endif
