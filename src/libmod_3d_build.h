/*
 * libmod_3d_build.h - Maps of the Build engine (Duke Nukem 3D and the maps made for it with Mapster32/Build) as .wld
 * maps.
 *
 * The game's data is a GRP file (DUKE3D.GRP) or a folder with its files loose: the graphics (TILES000.ART...) and the
 * palette (PALETTE.DAT); a folder can hold both (the loose files win), and its own .MAP files. A map (MAP version 7,
 * 8 or 9) becomes a G3DWldMap with one layer: its sectors (slopes as ramps, parallax ceilings open to the sky, the shade
 * of each sector as its light, water), its walls with the graphics of each side, their stretch (xrepeat, yrepeat),
 * panning and Build's anchors, masked walls (grilles, glass), the doors and lifts of the sector lotags (ceiling doors,
 * sliding doors, platforms, elevators), switches and touchplates (started by their channel, as Duke's activators),
 * secret places and exits (zones) and the starts as flags. The engine then builds and plays it as any other .wld.
 * The graphics are no files: their paths are "art:N" (tile N), which g3d_build_image decodes.
 *
 * Only the maps: no sprites of decoration, no actors, no sector effectors beyond the doors. The game data is never
 * part of the engine: whoever plays brings it.
 */
#ifndef __LIBMOD_3D_BUILD_H
#define __LIBMOD_3D_BUILD_H

#include "libmod_3d_wldmap.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct G3DBuild G3DBuild;

/* data: a .GRP, a folder (its loose .ART, PALETTE.DAT and .MAP files, and the first .GRP in it) or a .MAP file (its
   folder). NULL if there are no graphics in it (the reason goes to the log) */
G3DBuild *g3d_build_open(const char *data);
void      g3d_build_close(G3DBuild *b);

/* its maps ("E1L1"...: those of the GRP and those of the folder): how many, and the name of map i ("" if none) */
int         g3d_build_map_count(const G3DBuild *b);
const char *g3d_build_map_name(const G3DBuild *b, int i);

/* map `name` ("E1L1", "E1L1.MAP", or the path of a .MAP file) as a .wld map with one layer; scale: metres per unit of
   Build across (0 = 1/320: a corridor of 1024 is 3.2 m; heights, 16 times finer, alike). NULL if there is no such map */
G3DWldMap *g3d_build_map(const G3DBuild *b, const char *name, double scale);

/* a graphic of a map made by g3d_build_map ("art:N") as RGBA (malloc'd, the caller frees it); colour 255 of the
   palette is transparent. NULL if there is no such tile or it is empty */
unsigned char *g3d_build_image(const G3DBuild *b, const char *path, int *width, int *height);

/* map `name` saved as a .wld that needs no GRP: its graphics as PNG files in the folder <dest without .wld>_tex, next
   to it. 1 = done */
int g3d_build_export(const G3DBuild *b, const char *name, double scale, const char *dest);

#ifdef __cplusplus
}
#endif

#endif
