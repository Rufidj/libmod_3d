# Maps: your own and those of other games

*Versión en español: [MAPAS.md](MAPAS.md).*

libmod_3d loads levels made as maps, not only models: your own `.wld` maps (made in editor3d's Plan mode), the
mode 8 maps of DIV Games Studio 2, and the maps of Doom, Duke Nukem 3D, Quake and Half-Life. It also loads `.map`
sources: the maps of Hammer, J.A.C.K. and TrenchBroom (a free editor), so you can make your own maps with them.
**Only the map comes in**: walls, floors, textures, lights, doors, lifts, buttons and triggers. Monsters,
weapons, items and decoration sprites are not made: you put your own with the functions of the engine (models,
sprites, processes).

> **Bring your own game files.** libmod_3d includes no content from other games: no maps, textures, sounds or
> other data of Doom, Duke Nukem 3D, Quake, Half-Life or DIV2. It only knows how to read their file formats. To
> load those maps you need your own copy of the game (bought on Steam, GOG, a CD...). Those files belong to their
> owners: use them in private, and do not put them, nor what is made from them (converted `.wld` maps, textures as
> PNG), in a game, a repository or a download you share. For a game of your own, make your own maps (with
> editor3d, TrenchBroom, J.A.C.K., Ultimate Doom Builder, Mapster32...) and your own textures, or use free content
> such as [Freedoom](https://freedoom.github.io/) and [LibreQuake](https://github.com/lavenderdotpet/LibreQuake).
> The names of those games are used here only to say which files are read; they are trademarks of their owners,
> and libmod_3d has nothing to do with them.

The reference of each function (its signature and every detail) is in [GUIDE.md](GUIDE.md), section 6.4, and in
[API.md](API.md). This page says how to use them together.

## 1. Which map, which function

| What you have | Function | Becomes | Units | Edit it in editor3d |
|---|---|---|---|---|
| A `.wld` of your own (with layers) | `G3D_LOAD_WLD(file, 0, 0)` | `.wld` | metres | yes |
| A DIV2 mode 8 `.wld` + its `.fpg` | `G3D_LOAD_WLD(file, fpg, 0)` | `.wld` | 1/40 m | yes (it saves it as a new `.wld`) |
| Doom: `doom.wad`, `doom2.wad` (+ an add-on) | `G3D_LOAD_WAD(iwad, pwad, "MAP01")` | `.wld` | 1/32 m | yes (it opens `.wad`) |
| Duke Nukem 3D: `DUKE3D.GRP` or a Build `.MAP` | `G3D_LOAD_BUILD(grp, "E1L1")` | `.wld` | 1/320 m across | yes (it opens `.grp` and `.map`) |
| Quake: `pak0.pak`, a folder, a `.bsp` | `G3D_LOAD_BSP(data, "e1m1")` | a model | 1/32 m | no |
| Half-Life: its `valve` folder, a `.bsp` | `G3D_LOAD_BSP(valve, "c1a0")` | a model | 1/40 m | no |
| A `.map` source (Hammer, J.A.C.K., TrenchBroom) | `G3D_LOAD_MAP(file, wads)` | a model | 1/40 m (Valve 220), 1/32 m (Quake) | no (use TrenchBroom) |

There are two families:

- **`.wld` maps** (DIV, Doom, Duke and your own): they are built into the engine's `.wld` with layers. Everything
  of `G3D_WLD_*` works on them: flags, floors, doors used by hand (`G3D_WLD_USE`), lifts with cabins, objects,
  liquids, zones, sounds. They can be opened, changed and saved in editor3d.
- **BSP maps** (Quake, Half-Life, `.map` sources): they are true 3D maps, already made of polygons. They become a
  model with its entities. Everything of `G3D_BSP_*` works on them: entities, lights, doors, platforms, buttons,
  triggers, changing map.

All loaders return a model: spawn it with `G3D_MODEL_SPAWN` and make it solid with `G3D_COLLIDER_ADD_MODEL`.

## 2. A `.wld` map (your own, DIV, Doom, Duke)

```
level = g3d_load_wld("casa.wld", 0, 0.0);             // or g3d_load_wad("doom2.wad", "", "MAP01")
                                                       // or g3d_load_build("DUKE3D.GRP", "E1L1")
g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
g3d_wld_objects(scene);                                // its models, lights, fires, smoke, zones
g3d_wld_lights(4.0, 0.0, 0.0, 0.0);                    // a light in each covered room
sky = g3d_wld_sky_texture(fpg);                        // its sky, if it has one
IF (sky > 0) g3d_sky_set_texture(sky); END

// start at flag 0 (Doom: 1, Duke: 0)
player = g3d_char_create(g3d_wld_flag_x(0), g3d_wld_flag_y(0) + 0.05, g3d_wld_flag_z(0), 0.30, 1.75);

LOOP
    IF (key(_E)) g3d_wld_use(x, y, z, 1.5); END        // open a door, call a lift, press a switch
    ...
    FRAME;
END
```

The doors, lifts and liquids work by themselves each frame: characters swim in water and acid that covers them to
the chest. `G3D_WLD_USABLE` tells you what `G3D_WLD_USE` would do there (to show "E: open" on the screen;
`G3D_WLD_USABLE_LOCKED`: a door whose key the player lacks). `G3D_WLD_ZONE_AT` tells you which zone a character is
in: a trigger, the name of a room, a zone `salida` (an exit: see 2.1), `secreto` (a secret) or `llave_azul`,
`llave_amarilla`, `llave_roja` (where the map had a key: see section 4).

- **Your own maps:** make them in editor3d, Plan mode. Each floor is a layer. Draw the sectors, give them doors,
  lifts, liquids, objects and zones, and press *Jugar* to play.
- **DIV2:** you need its `.fpg` (`fpg_load`). `G3D_WLD_CONVERT` saves it as a new `.wld`.
- **Doom:** the graphics come from the WAD. Player starts are flags 1-4, deathmatch starts are 11 and up.
  Teleporters are zones to flags 1000 and up. Nukage, slime, water and lava are liquids. Hexen and UDMF maps are
  not read. `G3D_WAD_MAP_COUNT` / `G3D_WAD_MAP_NAME` list the maps; `G3D_WAD_CONVERT` saves one as a `.wld` with its
  graphics as PNG files.
- **Duke Nukem 3D:** the graphics come from the `.ART` files of the GRP. Sectors that overlap on the plan (a room
  over another) go to layers of their own. Doors, sliding doors, elevators, water, secrets and the end of the level
  work. Air transporters (the falls of a level) are TELEPORT zones to flags 2000 and up. `G3D_BUILD_MAP_COUNT` /
  `G3D_BUILD_MAP_NAME` / `G3D_BUILD_CONVERT` as Doom's.

### 2.1 Changing map

An exit is a zone of action `G3D_WLD_ZONE_EXIT`: its `path` is the next map and its target the flag to arrive at
(0: the start). Doom's exits lead to the next map (E1M1 to E1M2, MAP01 to MAP02) and their secret exits to the
secret maps (E1M3 to E1M9, MAP15 to MAP31) and back; after the last map of an episode the exit names none. Duke's
end buttons lead to the next level (E1L1 to E1L2) and those with a level number to that one (E1L4 to E1L6, the
secret one). In your own maps, give the zone "Go to another map" in editor3d: another `.wld` of the same folder.

When a character goes in, `G3D_WLD_LEAVING()` is 1 and `G3D_WLD_NEXT_MAP()` says which map (`""`: the zone names
none, the game decides). Free the old map, load the new one, then `G3D_WLD_ARRIVE(player)`:

```
IF (g3d_wld_leaving())
    name = g3d_wld_next_map();
    IF (name == "") g3d_wld_arrive(0);                     // the end: forget the exit (your game decides)
    ELSE
        // a .wld of your own: of the folder of this one (editor3d's Jugar gives it whole)
        IF (find(name, "/") != 0) name = g3d_wld_dir() + name; END
        g3d_rigidbody_destroy(level_body);
        g3d_model_despawn(level_ent);
        g3d_wld_unload(level);                             // the old map out of memory: model, textures, objects
        level = g3d_load_wld(name, fpg, 0.0);              // or g3d_load_wad(iwad, pwad, name), g3d_load_build(grp, name)
        level_ent = g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
        level_body = g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
        g3d_wld_objects(scene);
        g3d_wld_arrive(player);                            // on its flag (or the start)
    END
END
```

`G3D_WLD_UNLOAD(model)` frees the model of the last map and everything the engine made for it. Destroy its entities
first, and call it before loading the next map.

## 3. A BSP map (Quake, Half-Life, `.map` sources)

```
level = g3d_load_bsp("/games/Half-Life/valve", "c1a0");   // or g3d_load_bsp("pak0.pak", "e1m1")
                                                           // or g3d_load_map("mimapa.map", "/games/Half-Life/valve")
level_ent = g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
level_body = g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
IF (g3d_bsp_liquids() > 0)                                 // water, slime, lava: drawn, not solid
    g3d_model_spawn(scene, g3d_bsp_liquids(), 0.0, 0.0, 0.0, 0.0, 0.0);
END
g3d_bsp_movers(scene);                                     // its doors, platforms, buttons, triggers
g3d_bsp_lights(3.0);                                       // (only with G3D_BSP_LIGHTMAPS(0.0): its lights)
sky = g3d_bsp_sky_texture();                               // Quake's sky, or Half-Life's sky box
IF (sky > 0) g3d_sky_set_texture(sky); END

i = g3d_bsp_entity_find("info_player_start", 0);
IF (i < 0) i = g3d_bsp_entity_find("info_player_deathmatch", 0); END
player = g3d_char_create(g3d_bsp_entity_x(i), g3d_bsp_entity_y(i) - g3d_bsp_feet() + 0.05,
                         g3d_bsp_entity_z(i), 0.30, 1.75);
yaw = g3d_bsp_entity_yaw(i);
```

What the data can be:

- **Quake:** a `.pak` (`pak0.pak` holds the palette and the first episode; `pak1.pak` the rest), a folder with its
  paks and loose maps (also in `maps/`), or a `.bsp` file (the map name `""`). The colours come from
  `gfx/palette.lmp` (inside pak0.pak) or a `palette.lmp` next to the map; without it the map is grey.
- **Half-Life:** the `valve` folder of the game (Steam: `steamapps/common/Half-Life/valve`). The maps are in
  `maps/`, and the textures a map does not carry come from the `.wad` files of the folder (`halflife.wad`,
  `xeno.wad`, `liquids.wad`...). Some brushes are invisible in Half-Life (a render mode with no amount); they are left out.
- **`.map` sources** (`G3D_LOAD_MAP(file, wads)`): Valve's 220 format (Half-Life, J.A.C.K., Hammer, TrenchBroom's
  "Valve" format) or Quake's. `wads` is a folder, or `.wad` files and folders separated by `;` (`""` = the folder of
  the map). Each brush is cut into its faces and those hidden inside other brushes go. Water and clip brushes hide
  nothing. A texture not found gets a check of a colour of its own, so a map can be tried without its textures.

How it looks, as in the games:

- **Its baked light** (lightmaps): the light the game's compiler left on every face, with its shadows. Things you
  add (your models, sprites) are lit by the engine's lights and sky, not by it. `G3D_BSP_LIGHTMAPS(brightness)`,
  before loading the map: 1.0 as in the game (the default), more or less to taste, 0.0 none: then its light entities
  are lights of the engine (`G3D_BSP_LIGHTS`).
- **Half-Life's sky box:** the six pictures of its `skyname` (`gfx/env/desertup.tga`...) become the engine's sky.
- **Animated textures** (`+0name`, `+1name`...: screens, lights, buttons) change ten times a second.
- **Liquids ripple** as in the game: lava, water, slime and teleports (`*name`, Half-Life's `!name`) wave all the time.
- **Half-Life's glass:** a brush with a render mode (colour, texture, additive) and an amount is see-through.

Characters swim in its water and slime (as in a `.wld`: covered to the chest), whether they are in the world's
water or in a `func_water` (Half-Life). Water drawn on a `func_wall`, a door or a train is not water, as in the
game. `G3D_BSP_LIQUID_AT(x, y, z)` says what a point is in (`G3D_WLD_LIQUID_WATER`, `_LAVA`, `_ACID` for slime, 0)
and `G3D_BSP_LIQUID_SURFACE(x, y, z)` the height of its surface over it: lava burns only if your game says so.

`G3D_BSP_MAP_COUNT(data)` / `G3D_BSP_MAP_NAME(data, i)` list the maps of a pak or folder.
`G3D_BSP_ENTITY_COUNT`, `G3D_BSP_ENTITY_FIND(class, from)`, `G3D_BSP_ENTITY_VALUE(i, key)` and
`G3D_BSP_ENTITY_X/Y/Z/YAW(i)` read every entity of the map: put your own enemies at its `monster_*`, your items at
its `item_*` or `weapon_*`, your sounds at its `ambient_*`.

### 3.1 What moves, by itself

`G3D_BSP_MOVERS(scene)` makes each brush entity a model of its own with a collision box. They move as in Quake and
Half-Life, by themselves, each frame:

| Entity | What it does |
|---|---|
| `func_door` | Slides along its `angle` (-1 up, -2 down) when a character comes near (60 units). Doors that touch open together. `START_OPEN` and `TOGGLE` work. With a `targetname` it waits to be fired. It does not close on a character. Quake's gold and silver key doors need their key (section 4). |
| `func_door_secret` | Moves in, then aside (or down). |
| `func_door_rotating` | (Half-Life) Turns round its origin brush, `distance` degrees, away from whoever comes within a metre. |
| `func_plat` | Rests down; rises when someone steps on it and carries them; waits on top while someone is there. |
| `func_button` | Pressed by touching it; fires its `target`. |
| `trigger_once` / `trigger_multiple` | Fire their `target` when a character goes in. |
| `trigger_teleport` | Takes the character to its `info_teleport_destination`. |
| `trigger_relay`, `trigger_counter` | Pass the fire on (the counter after `count` uses). |
| `trigger_auto`, `multi_manager` | (Half-Life) The first fires as the map starts; the second fires several names, each after its seconds. |
| `trigger_changelevel` | Asks for another map (see 3.2). |
| `func_train` | Goes from `path_corner` to `path_corner` (round, if the last leads to the first), waiting each one's `wait`. With a `targetname` it waits to be fired. |
| `func_tracktrain` | (Half-Life) Follows its `path_track` turning to face the way it goes, at their `speed`; stops at the end. Fired, it goes or stops. Its `path_track` fire their `message` as it goes by. |

Trains and platforms carry whoever is in them or on them. A train also turns them: add
`G3D_BSP_RIDE_TURN(player)` to your yaw each frame so the view turns with it.

Any of them waits its `delay` before firing. What Quake and Half-Life open by shooting (a door with `health`)
opens here by touching, as there is nothing to shoot with. `G3D_BSP_FIRE("name")` fires from your code whatever has
that `targetname`, as a button would. Doors that a character of the game opens with an animation
(`scripted_sequence`) do not open: there are no characters.

### 3.2 Changing map

When a character goes into a `trigger_changelevel`, `G3D_BSP_NEXT_MAP()` says which map. Free the old one, load it
in the same scene, then call `G3D_BSP_ARRIVE(player)`. Half-Life puts it at the same place from the
`info_landmark` of both maps. Quake's have no landmark: it returns 0 and you put the player at the start:

```
IF (g3d_bsp_next_map() != "")
    name = g3d_bsp_next_map();
    g3d_rigidbody_destroy(level_body);                     // its collision
    g3d_model_despawn(level_ent);                          // (and its liquids' entity, if you spawned it)
    g3d_bsp_unload();                                      // the old map out of memory: models, textures, doors
    level = g3d_load_bsp(data, name);
    level_ent = g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
    level_body = g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
    g3d_bsp_movers(scene);
    IF (NOT g3d_bsp_arrive(player))                        // Quake: at its start
        i = g3d_bsp_entity_find("info_player_start", 0);
        g3d_char_set_position(player, g3d_bsp_entity_x(i), g3d_bsp_entity_y(i) - g3d_bsp_feet() + 0.05, g3d_bsp_entity_z(i));
    END
END
```

Triggers do not fire in the first second of a map, as you arrive inside the one that takes you back. A map you go
back to starts again from the beginning (its doors closed). Riding a Half-Life train with a `globalname` (the
tram of its intro), `G3D_BSP_ARRIVE` puts you in the same place of the train of that name in the new map, which goes
on running: the ride does not stop between maps.

## 4. Keys

The engine knows which doors need a key; the game decides who has it. Three keys, as bits:
`G3D_KEY_BLUE` (1), `G3D_KEY_YELLOW` (2), `G3D_KEY_RED` (4). Each time the player picks one, tell the engine all it
holds; a door that needs another stays shut, and `G3D_MAP_LOCKED()` says (once) which key it wanted:

```
g3d_map_keys(G3D_KEY_BLUE | G3D_KEY_RED);                 // what the player holds now
...
IF (g3d_wld_usable(x, y, z, 1.5) == G3D_WLD_USABLE_LOCKED OR key(_E))
    k = g3d_map_locked();                                  // the door wanted k (0: none)
    IF (k & G3D_KEY_RED) say("You need the red key"); END
END
```

- **Doom:** the doors and switches of a colour (cards and skulls alike). Where its keys were there are zones
  `llave_azul`, `llave_amarilla` and `llave_roja` (their tag: the key): put your own key there
  (`G3D_WLD_OBJECT_FIND`, `G3D_WLD_OBJECT_X/Y/Z`) and give it when the player reaches it (`G3D_WLD_ZONE_AT`).
- **Duke Nukem 3D:** what an access switch opens needs the card of its colour; its cards become the same zones.
- **Quake:** the gold key doors need `G3D_KEY_YELLOW`, the silver ones `G3D_KEY_BLUE`. Its keys are its entities
  `item_key2` (gold) and `item_key1` (silver): `G3D_BSP_ENTITY_FIND`. Half-Life's doors have no keys.
- **Your own maps:** in editor3d, the sector of a door has a *Key*. In *Jugar*, K gives all the keys.

## 5. Sizes of the player

Each game has its own units. Use these for the character so that steps and doors fit:

| Map | Feet under the start | Step (`G3D_CHAR_SET_TUNING`) | Eyes |
|---|---|---|---|
| `.wld` of your own | (flags are on the floor) | as you like | 1.6 m |
| DIV2 | — | — | 1.6 m (a character of 64 units) |
| Doom | — | 0.76 (24 units) | 1.28 m |
| Duke Nukem 3D | — | 0.65 | 1.6 m |
| Quake | `G3D_BSP_FEET()` = 0.75 | 0.56 (18 units) | 1.40 m |
| Half-Life, Valve `.map` | `G3D_BSP_FEET()` = 0.9 | 0.45 (18 units) | 1.6 m |

## 6. Making your own maps

- **editor3d, Plan mode:** the `.wld` with layers: sectors, several floors, ramps, doors, lifts, liquids, objects,
  zones and sounds, exits to other maps and doors with keys. It also opens Doom's `.wad` and Duke's `.grp` / `.map`
  to change them and save them as `.wld`. *Jugar* plays the map without a game of its own, from map to map.
- **TrenchBroom** (free): choose the Half-Life game (or Quake's), draw with brushes, save the `.map` and load it with
  `G3D_LOAD_MAP`. Doors, platforms, buttons and triggers are its entities (section 3.1). Without `.wad` files each
  texture is a check of its own colour; with them (yours, or a game's), its pictures.

## 7. What is not done

- Monsters, weapons, items, decoration sprites (on purpose: you add your own).
- Light for what you add from the map's baked light (light probes): your models are lit by the engine's lights.
- Half-Life's `scripted_sequence`, `func_rotating`, its doors opened by a `multisource` (they open without it), its
  track switches (`func_trackchange`, `func_trackautochange`) and trains tilting on slopes (they only turn).
- What happens in lava or acid (it only swims in acid): your game decides (`G3D_WLD_LIQUID_AT`, `G3D_BSP_LIQUID_AT`).

## 8. The game data is not yours

The engine reads the files of the game that whoever plays brings: `.wad`, `.grp`, `.pak`, `.bsp`, `.fpg`. Do not
put them, nor the `.wld` or PNG files converted from them, in your repository or in your game. Your own maps, and
those made with free textures, are yours.
