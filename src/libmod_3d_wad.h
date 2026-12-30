/*
 * libmod_3d_wad.h - Doom maps (the WAD files of Doom, Doom II and their add-ons) as .wld maps.
 *
 * A WAD is opened with the game's own (the IWAD: doom.wad, doom2.wad, freedoom2.wad: its textures and palette) and,
 * if wanted, an add-on (a PWAD: its maps, and its textures if it brings any, take the place of the game's). A map of
 * it becomes a G3DWldMap with one layer: its sectors, its walls with the graphics of each side and Doom's alignment,
 * its doors and lifts (the specials of its lines), switches, lines you walk over, teleporters and exits (zones),
 * liquids (nukage, water, lava), the light of each sector, its lights and torches, and the starts as flags. The
 * engine then builds and plays it as any other .wld. The graphics are no files: their paths are "wad:T/NAME" (a
 * texture) and "wad:F/NAME" (a flat), which g3d_wad_image decodes from the WAD.
 *
 * Only Doom's own format (no Hexen's, no UDMF). The game data is never part of the engine: whoever plays brings it.
 */
#ifndef __LIBMOD_3D_WAD_H
#define __LIBMOD_3D_WAD_H

#include "libmod_3d_wldmap.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct G3DWad G3DWad;

/* iwad: the game's WAD; pwad: an add-on, or NULL / "". NULL if the files cannot be read (the reason goes to the log) */
G3DWad *g3d_wad_open(const char *iwad, const char *pwad);
void    g3d_wad_close(G3DWad *w);

/* its maps (E1M1, MAP01...): how many, and the name of map i ("" if none) */
int         g3d_wad_map_count(const G3DWad *w);
const char *g3d_wad_map_name(const G3DWad *w, int i);

/* map `name` as a .wld map with one layer; scale: metres per unit of Doom (0 = 1/32: the player, 56 high, is 1.75 m).
   NULL if there is no such map or it is not in Doom's format */
G3DWldMap *g3d_wad_map(const G3DWad *w, const char *name, double scale);

/* a graphic of a map made by g3d_wad_map ("wad:T/NAME" or "wad:F/NAME") as RGBA (malloc'd, the caller frees it):
   holes of a texture are transparent. NULL if there is no such graphic */
unsigned char *g3d_wad_image(const G3DWad *w, const char *path, int *width, int *height);

/* map `name` saved as a .wld that needs no WAD: its graphics as PNG files in the folder <dest without .wld>_tex,
   next to it. 1 = done */
int g3d_wad_export(const G3DWad *w, const char *name, double scale, const char *dest);

/* a PNG file of an RGBA image (no compression: plain and with no library). 1 = written */
int g3d_png_write(const char *path, const unsigned char *rgba, int width, int height);

#ifdef __cplusplus
}
#endif

#endif
