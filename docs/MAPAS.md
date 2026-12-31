# Mapas: los tuyos y los de otros juegos

*English version: [MAPS.md](MAPS.md).*

libmod_3d no solo carga modelos: también carga niveles hechos como mapas. Lee tus propios mapas `.wld` (hechos en
el modo Planta de editor3d), los mapas del modo 8 de DIV Games Studio 2 y los mapas de Doom, Duke Nukem 3D, Quake y
Half-Life. También carga mapas fuente `.map`, los de Hammer, J.A.C.K. y TrenchBroom (un editor gratuito), así que
puedes hacer tus mapas con ellos. **Solo se carga el mapa**: paredes, suelos, texturas, luces, puertas, ascensores,
botones y disparadores. No se crean monstruos, armas, objetos ni sprites de decoración: pones los tuyos con las
funciones del motor (modelos, sprites, procesos).

> **Los archivos de los juegos los pones tú.** libmod_3d no incluye ningún contenido de otros juegos: ni mapas, ni
> texturas, ni sonidos, ni otros datos de Doom, Duke Nukem 3D, Quake, Half-Life o DIV2. Solo sabe leer sus formatos
> de archivo. Para cargar esos mapas necesitas tu propia copia del juego (comprada en Steam, GOG, en CD...). Esos
> archivos son de sus dueños: úsalos en privado, y no los pongas, ni lo que se haga con ellos (mapas `.wld`
> convertidos, texturas en PNG), en un juego, un repositorio o una descarga que compartas. Para un juego tuyo, haz
> tus propios mapas (con editor3d, TrenchBroom, J.A.C.K., Ultimate Doom Builder, Mapster32...) y tus propias
> texturas, o usa contenido libre como [Freedoom](https://freedoom.github.io/) y
> [LibreQuake](https://github.com/lavenderdotpet/LibreQuake). Los nombres de esos juegos se usan aquí solo para decir
> qué archivos se leen; son marcas de sus dueños, y libmod_3d no tiene relación con ellos.

La referencia de cada función (su firma y todos los detalles) está en [GUIDE.md](GUIDE.md), sección 6.4, y en
[API.md](API.md). Esta página explica cómo usarlas juntas.

## 1. Qué mapa, qué función

| Lo que tienes | Función | Se convierte en | Unidades | Se edita en editor3d |
|---|---|---|---|---|
| Un `.wld` tuyo (con capas) | `G3D_LOAD_WLD(fichero, 0, 0)` | `.wld` | metros | sí |
| Un `.wld` del modo 8 de DIV2 + su `.fpg` | `G3D_LOAD_WLD(fichero, fpg, 0)` | `.wld` | 1/40 m | sí (lo guarda como `.wld` nuevo) |
| Doom: `doom.wad`, `doom2.wad` (+ un añadido) | `G3D_LOAD_WAD(iwad, pwad, "MAP01")` | `.wld` | 1/32 m | sí (abre `.wad`) |
| Duke Nukem 3D: `DUKE3D.GRP` o un `.MAP` de Build | `G3D_LOAD_BUILD(grp, "E1L1")` | `.wld` | 1/320 m en planta | sí (abre `.grp` y `.map`) |
| Quake: `pak0.pak`, una carpeta, un `.bsp` | `G3D_LOAD_BSP(datos, "e1m1")` | un modelo | 1/32 m | no |
| Half-Life: su carpeta `valve`, un `.bsp` | `G3D_LOAD_BSP(valve, "c1a0")` | un modelo | 1/40 m | no |
| Un `.map` fuente (Hammer, J.A.C.K., TrenchBroom) | `G3D_LOAD_MAP(fichero, wads)` | un modelo | 1/40 m (Valve 220), 1/32 m (Quake) | no (usa TrenchBroom) |

Hay dos familias:

- **Mapas `.wld`** (DIV, Doom, Duke y los tuyos): se construyen como el `.wld` con capas del motor. Les funciona
  todo lo de `G3D_WLD_*`: banderas, suelos, puertas que se abren a mano (`G3D_WLD_USE`), ascensores con cabina,
  objetos, líquidos, zonas y sonidos. Se pueden abrir, cambiar y guardar en editor3d.
- **Mapas BSP** (Quake, Half-Life, `.map` fuente): son mapas 3D de verdad, ya hechos de polígonos. Se convierten en
  un modelo con sus entidades. Les funciona todo lo de `G3D_BSP_*`: entidades, luces, puertas, plataformas, botones,
  disparadores y cambio de mapa.

Todos los cargadores devuelven un modelo: lo pones en la escena con `G3D_MODEL_SPAWN` y lo haces sólido con
`G3D_COLLIDER_ADD_MODEL`.

## 2. Un mapa `.wld` (tuyo, DIV, Doom, Duke)

```
level = g3d_load_wld("casa.wld", 0, 0.0);             // o g3d_load_wad("doom2.wad", "", "MAP01")
                                                       // o g3d_load_build("DUKE3D.GRP", "E1L1")
g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
g3d_wld_objects(scene);                                // sus modelos, luces, fuegos, humo, zonas
g3d_wld_lights(4.0, 0.0, 0.0, 0.0);                    // una luz en cada habitación cubierta
sky = g3d_wld_sky_texture(fpg);                        // su cielo, si tiene
IF (sky > 0) g3d_sky_set_texture(sky); END

// salir en la bandera 0 (Doom: la 1, Duke: la 0)
player = g3d_char_create(g3d_wld_flag_x(0), g3d_wld_flag_y(0) + 0.05, g3d_wld_flag_z(0), 0.30, 1.75);

LOOP
    IF (key(_E)) g3d_wld_use(x, y, z, 1.5); END        // abrir una puerta, llamar al ascensor, pulsar un interruptor
    ...
    FRAME;
END
```

Las puertas, los ascensores y los líquidos funcionan solos en cada fotograma: los personajes nadan en el agua y el
ácido que les cubre hasta el pecho. `G3D_WLD_USABLE` te dice qué haría `G3D_WLD_USE` en ese sitio (para mostrar
«E: abrir» en pantalla; `G3D_WLD_USABLE_LOCKED`: una puerta cuya llave no tiene el jugador). `G3D_WLD_ZONE_AT` te
dice en qué zona está un personaje: un disparador, el nombre de una habitación, una zona `salida` (ver 2.1),
`secreto` o `llave_azul`, `llave_amarilla`, `llave_roja` (donde el mapa tenía una llave: ver sección 4).

- **Tus mapas:** hazlos en editor3d, modo Planta. Cada piso es una capa. Dibuja los sectores, ponles puertas,
  ascensores, líquidos, objetos y zonas, y pulsa *Jugar* para probarlo.
- **DIV2:** necesitas su `.fpg` (`fpg_load`). `G3D_WLD_CONVERT` lo guarda como `.wld` nuevo.
- **Doom:** los gráficos salen del WAD. Las salidas del jugador son las banderas 1-4; las de deathmatch, de la 11
  en adelante. Los teletransportes son zonas hacia las banderas 1000 y siguientes. El ácido, el limo, el agua y la
  lava son líquidos. No se leen mapas de Hexen ni UDMF. `G3D_WAD_MAP_COUNT` / `G3D_WAD_MAP_NAME` listan los mapas;
  `G3D_WAD_CONVERT` guarda uno como `.wld` con sus gráficos en PNG.
- **Duke Nukem 3D:** los gráficos salen de los `.ART` del GRP. Los sectores que se solapan en planta (una
  habitación encima de otra) van a capas propias. Funcionan puertas, puertas correderas, ascensores, agua, secretos
  y el final del nivel. Los transportadores aéreos (las caídas de un nivel) son zonas TELEPORT hacia las banderas
  2000 y siguientes. `G3D_BUILD_MAP_COUNT` / `G3D_BUILD_MAP_NAME` / `G3D_BUILD_CONVERT` como los de Doom.

### 2.1 Cambiar de mapa

Una salida es una zona con la acción `G3D_WLD_ZONE_EXIT`: su `path` es el mapa siguiente y su objetivo, la bandera
a la que se llega (0: la de inicio). Las salidas de Doom llevan al mapa siguiente (E1M1 a E1M2, MAP01 a MAP02) y
las secretas a los mapas secretos (E1M3 a E1M9, MAP15 a MAP31) y de vuelta; tras el último mapa de un episodio la
salida no nombra ninguno. Los botones del final de Duke llevan al nivel siguiente (E1L1 a E1L2), y los que tienen
número de nivel, a ese (E1L4 a E1L6, el secreto). En tus mapas, ponle a la zona «Ir a otro mapa» en editor3d: otro
`.wld` de la misma carpeta.

Cuando un personaje entra, `G3D_WLD_LEAVING()` vale 1 y `G3D_WLD_NEXT_MAP()` dice a qué mapa (`""`: la zona no
nombra ninguno, decide el juego). Libera el mapa viejo, carga el nuevo y llama a `G3D_WLD_ARRIVE(jugador)`:

```
IF (g3d_wld_leaving())
    name = g3d_wld_next_map();
    IF (name == "") g3d_wld_arrive(0);                     // el final: olvida la salida (decide tu juego)
    ELSE
        // un .wld tuyo: de la carpeta de este (el Jugar de editor3d lo da con la ruta entera)
        IF (find(name, "/") != 0) name = g3d_wld_dir() + name; END
        g3d_rigidbody_destroy(level_body);
        g3d_model_despawn(level_ent);
        g3d_wld_unload(level);                             // el mapa viejo fuera de memoria: modelo, texturas, objetos
        level = g3d_load_wld(name, fpg, 0.0);              // o g3d_load_wad(iwad, pwad, name), g3d_load_build(grp, name)
        level_ent = g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
        level_body = g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
        g3d_wld_objects(scene);
        g3d_wld_arrive(player);                            // en su bandera (o en la de inicio)
    END
END
```

`G3D_WLD_UNLOAD(modelo)` libera el modelo del último mapa y todo lo que el motor hizo para él. Destruye antes sus
entidades, y llámala antes de cargar el mapa siguiente.

## 3. Un mapa BSP (Quake, Half-Life, `.map` fuente)

```
level = g3d_load_bsp("/juegos/Half-Life/valve", "c1a0");   // o g3d_load_bsp("pak0.pak", "e1m1")
                                                           // o g3d_load_map("mimapa.map", "/juegos/Half-Life/valve")
level_ent = g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
level_body = g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
IF (g3d_bsp_liquids() > 0)                                 // agua, limo, lava: se dibujan, no son sólidos
    g3d_model_spawn(scene, g3d_bsp_liquids(), 0.0, 0.0, 0.0, 0.0, 0.0);
END
g3d_bsp_movers(scene);                                     // sus puertas, plataformas, botones, disparadores
g3d_bsp_lights(3.0);                                       // (solo con G3D_BSP_LIGHTMAPS(0.0): sus luces)
sky = g3d_bsp_sky_texture();                               // el cielo de Quake, o el de Half-Life
IF (sky > 0) g3d_sky_set_texture(sky); END

i = g3d_bsp_entity_find("info_player_start", 0);
IF (i < 0) i = g3d_bsp_entity_find("info_player_deathmatch", 0); END
player = g3d_char_create(g3d_bsp_entity_x(i), g3d_bsp_entity_y(i) - g3d_bsp_feet() + 0.05,
                         g3d_bsp_entity_z(i), 0.30, 1.75);
yaw = g3d_bsp_entity_yaw(i);
```

Qué pueden ser los datos:

- **Quake:** un `.pak` (`pak0.pak` lleva la paleta y el primer episodio; `pak1.pak`, el resto), una carpeta con sus
  paks y mapas sueltos (también en `maps/`), o un fichero `.bsp` (con nombre de mapa `""`). Los colores salen de
  `gfx/palette.lmp` (dentro de pak0.pak) o de un `palette.lmp` junto al mapa; sin él, el mapa se ve en grises.
- **Half-Life:** la carpeta `valve` del juego (en Steam: `steamapps/common/Half-Life/valve`). Los mapas están en
  `maps/`, y las texturas que un mapa no lleva dentro salen de los `.wad` de la carpeta (`halflife.wad`,
  `xeno.wad`, `liquids.wad`...). Algunos bloques de Half-Life son invisibles (un modo de render sin cantidad): no
  se dibujan.
- **`.map` fuente** (`G3D_LOAD_MAP(fichero, wads)`): formato 220 de Valve (Half-Life, J.A.C.K., Hammer, el formato
  «Valve» de TrenchBroom) o el de Quake. `wads` es una carpeta, o ficheros `.wad` y carpetas separados por `;`
  (`""` = la carpeta del mapa). Cada bloque se corta en sus caras y se quitan las que quedan dentro de otros
  bloques. El agua y los bloques de colisión invisibles no tapan nada. Una textura que no se encuentra sale como un
  cuadriculado de un color propio, así que un mapa se puede probar sin sus texturas.

Se ve como en los juegos:

- **Su luz precalculada** (lightmaps): la luz que dejó el compilador del juego en cada cara, con sus sombras. Lo que
  añades tú (tus modelos, sprites) lo iluminan las luces y el cielo del motor, no ella.
  `G3D_BSP_LIGHTMAPS(brillo)`, antes de cargar el mapa: 1.0 como en el juego (lo normal), más o menos a tu gusto,
  0.0 ninguna: entonces sus entidades de luz son luces del motor (`G3D_BSP_LIGHTS`).
- **El cielo de Half-Life:** las seis imágenes de su `skyname` (`gfx/env/desertup.tga`...) pasan a ser el cielo
  del motor.
- **Texturas animadas** (`+0nombre`, `+1nombre`...: pantallas, luces, botones): cambian diez veces por segundo.
- **Los líquidos ondulan** como en el juego: la lava, el agua, el ácido y los teletransportes (`*nombre`, y `!nombre` en Half-Life) se mueven sin parar.
- **El cristal de Half-Life:** un bloque con modo de dibujo (color, textura, aditivo) y una cantidad se ve a través.

Los personajes nadan en su agua y su limo (como en un `.wld`: cubiertos hasta el pecho), sea el agua del mundo o
la de un `func_water` (Half-Life). El agua pintada en un `func_wall`, una puerta o un tren no es agua, como en el
juego. `G3D_BSP_LIQUID_AT(x, y, z)` dice en qué está un punto (`G3D_WLD_LIQUID_WATER`, `_LAVA`, `_ACID` para el
limo, 0) y `G3D_BSP_LIQUID_SURFACE(x, y, z)` la altura de su superficie encima: la lava solo quema si tu juego lo
dice.

`G3D_BSP_MAP_COUNT(datos)` / `G3D_BSP_MAP_NAME(datos, i)` listan los mapas de un pak o de una carpeta.
`G3D_BSP_ENTITY_COUNT`, `G3D_BSP_ENTITY_FIND(clase, desde)`, `G3D_BSP_ENTITY_VALUE(i, clave)` y
`G3D_BSP_ENTITY_X/Y/Z/YAW(i)` leen todas las entidades del mapa: pon tus enemigos donde están sus `monster_*`, tus
objetos en sus `item_*` o `weapon_*`, tus sonidos en sus `ambient_*`.

### 3.1 Lo que se mueve solo

`G3D_BSP_MOVERS(escena)` convierte cada entidad de bloques en un modelo propio con su caja de colisión. Se mueven
como en Quake y Half-Life, solos, en cada fotograma:

| Entidad | Qué hace |
|---|---|
| `func_door` | Se desliza según su `angle` (-1 arriba, -2 abajo) cuando un personaje se acerca (60 unidades). Las puertas que se tocan se abren juntas. Funcionan `START_OPEN` y `TOGGLE`. Con `targetname` espera a que la activen. No se cierra encima de nadie. Las puertas de llave de oro y de plata de Quake necesitan su llave (sección 4). |
| `func_door_secret` | Se mete hacia dentro y luego se aparta (o baja). |
| `func_door_rotating` | (Half-Life) Gira alrededor de su bloque de origen, `distance` grados, hacia el lado contrario de quien se acerca a menos de un metro. |
| `func_plat` | Espera abajo; sube cuando alguien se pone encima y lo lleva; arriba espera mientras siga alguien encima. |
| `func_button` | Se pulsa al tocarlo; activa su `target`. |
| `trigger_once` / `trigger_multiple` | Activan su `target` cuando un personaje entra. |
| `trigger_teleport` | Lleva al personaje a su `info_teleport_destination`. |
| `trigger_relay`, `trigger_counter` | Pasan la activación (el contador, tras `count` usos). |
| `trigger_auto`, `multi_manager` | (Half-Life) El primero se activa al empezar el mapa; el segundo activa varios nombres, cada uno pasados sus segundos. |
| `trigger_changelevel` | Pide otro mapa (ver 3.2). |
| `func_train` | Va de `path_corner` en `path_corner` (en círculo si el último lleva al primero), esperando el `wait` de cada uno. Con `targetname` espera a que lo activen. |
| `func_tracktrain` | (Half-Life) Sigue sus `path_track` girando hacia donde va, a su `speed`; se para al final. Al activarlo arranca o se para. Sus `path_track` activan su `message` al pasar. |

Los trenes y las plataformas llevan a quien va dentro o encima. Un tren además lo gira: suma
`G3D_BSP_RIDE_TURN(jugador)` a tu ángulo en cada fotograma para que la vista gire con él.

Cualquiera de ellos espera su `delay` antes de activar. Lo que Quake y Half-Life abren disparando (una puerta con
`health`) aquí se abre tocándolo, porque no hay con qué disparar. `G3D_BSP_FIRE("nombre")` activa desde tu código lo
que tenga ese `targetname`, como haría un botón. Las puertas que abre un personaje del juego con una animación
(`scripted_sequence`) no se abren: no hay personajes.

### 3.2 Cambiar de mapa

Cuando un personaje entra en un `trigger_changelevel`, `G3D_BSP_NEXT_MAP()` dice a qué mapa ir. Libera el viejo,
cárgalo en la misma escena y llama a `G3D_BSP_ARRIVE(jugador)`. En Half-Life lo coloca en el mismo sitio respecto al `info_landmark` de
los dos mapas. Los de Quake no tienen ese punto: devuelve 0 y pones al jugador en la salida:

```
IF (g3d_bsp_next_map() != "")
    name = g3d_bsp_next_map();
    g3d_rigidbody_destroy(level_body);                     // su colisión
    g3d_model_despawn(level_ent);                          // (y la entidad de sus líquidos, si la creaste)
    g3d_bsp_unload();                                      // el mapa viejo fuera de memoria: modelos, texturas, puertas
    level = g3d_load_bsp(data, name);
    level_ent = g3d_model_spawn(scene, level, 0.0, 0.0, 0.0, 0.0, 0.0);
    level_body = g3d_collider_add_model(level, 0.0, 0.0, 0.0, 1.0);
    g3d_bsp_movers(scene);
    IF (NOT g3d_bsp_arrive(player))                        // Quake: en su salida
        i = g3d_bsp_entity_find("info_player_start", 0);
        g3d_char_set_position(player, g3d_bsp_entity_x(i), g3d_bsp_entity_y(i) - g3d_bsp_feet() + 0.05, g3d_bsp_entity_z(i));
    END
END
```

Los disparadores no se activan durante el primer segundo de un mapa, porque llegas dentro del que te devuelve al
anterior. Un mapa al que vuelves empieza de cero (con sus puertas cerradas). Si vas en un tren de Half-Life con
`globalname` (el tren de la intro), `G3D_BSP_ARRIVE` te pone en el mismo sitio del tren de ese nombre del mapa nuevo,
que sigue en marcha: el viaje no se corta entre mapas.

## 4. Llaves

El motor sabe qué puertas piden llave; quién la tiene lo decide el juego. Tres llaves, como bits: `G3D_KEY_BLUE`
(1), `G3D_KEY_YELLOW` (2), `G3D_KEY_RED` (4). Cada vez que el jugador coge una, dile al motor todas las que tiene;
una puerta que pide otra no se abre, y `G3D_MAP_LOCKED()` dice (una vez) qué llave quería:

```
g3d_map_keys(G3D_KEY_BLUE | G3D_KEY_RED);                 // las que tiene ahora el jugador
...
IF (g3d_wld_usable(x, y, z, 1.5) == G3D_WLD_USABLE_LOCKED OR key(_E))
    k = g3d_map_locked();                                  // la puerta quería k (0: ninguna)
    IF (k & G3D_KEY_RED) say("Te falta la llave roja"); END
END
```

- **Doom:** las puertas e interruptores de un color (tarjetas y calaveras por igual). Donde estaban sus llaves hay
  zonas `llave_azul`, `llave_amarilla` y `llave_roja` (su etiqueta: la llave): pon allí tu propia llave
  (`G3D_WLD_OBJECT_FIND`, `G3D_WLD_OBJECT_X/Y/Z`) y dásela al jugador cuando llegue (`G3D_WLD_ZONE_AT`).
- **Duke Nukem 3D:** lo que abre un interruptor de acceso pide la tarjeta de su color; sus tarjetas son esas mismas
  zonas.
- **Quake:** las puertas de llave de oro piden `G3D_KEY_YELLOW`; las de plata, `G3D_KEY_BLUE`. Sus llaves son sus
  entidades `item_key2` (oro) e `item_key1` (plata): `G3D_BSP_ENTITY_FIND`. Las puertas de Half-Life no tienen
  llave.
- **Tus mapas:** en editor3d, el sector de una puerta tiene *Llave*. En *Jugar*, la K da todas las llaves.

## 5. Tamaño del jugador

Cada juego tiene sus unidades. Usa estas medidas para el personaje, así encajan los escalones y las puertas:

| Mapa | Pies bajo la salida | Escalón (`G3D_CHAR_SET_TUNING`) | Ojos |
|---|---|---|---|
| `.wld` tuyo | (las banderas están en el suelo) | el que quieras | 1,6 m |
| DIV2 | — | — | 1,6 m (un personaje de 64 unidades) |
| Doom | — | 0,76 (24 unidades) | 1,28 m |
| Duke Nukem 3D | — | 0,65 | 1,6 m |
| Quake | `G3D_BSP_FEET()` = 0,75 | 0,56 (18 unidades) | 1,40 m |
| Half-Life, `.map` de Valve | `G3D_BSP_FEET()` = 0,9 | 0,45 (18 unidades) | 1,6 m |

## 6. Hacer tus propios mapas

- **editor3d, modo Planta:** el `.wld` con capas: sectores, varios pisos, rampas, puertas, ascensores, líquidos,
  objetos, zonas y sonidos, salidas a otros mapas y puertas con llave. También abre los `.wad` de Doom y los
  `.grp` / `.map` de Duke para cambiarlos y guardarlos como `.wld`. *Jugar* prueba el mapa sin necesidad de un juego
  propio, de mapa en mapa.
- **TrenchBroom** (gratuito): elige el juego Half-Life (o Quake), dibuja con bloques, guarda el `.map` y cárgalo con
  `G3D_LOAD_MAP`. Las puertas, plataformas, botones y disparadores son sus entidades (sección 3.1). Sin ficheros
  `.wad`, cada textura es un cuadriculado de su color; con ellos (tuyos o de un juego), sus dibujos.

## 7. Lo que no se hace

- Monstruos, armas, objetos y sprites de decoración (a propósito: pones los tuyos).
- Que lo que añades tome la luz precalculada del mapa (sondas de luz): tus modelos los iluminan las luces del motor.
- `scripted_sequence`, `func_rotating`, las puertas que abre un `multisource` en Half-Life (se abren sin él), sus
  cambios de vía (`func_trackchange`, `func_trackautochange`) y que los trenes se inclinen en las cuestas (solo giran).
- Lo que pasa en la lava o el ácido (en el ácido solo se nada): lo decide tu juego (`G3D_WLD_LIQUID_AT`,
  `G3D_BSP_LIQUID_AT`).

## 8. Los datos del juego no son tuyos

El motor lee los ficheros del juego que trae quien juega: `.wad`, `.grp`, `.pak`, `.bsp`, `.fpg`. No los pongas, ni
los `.wld` o PNG convertidos a partir de ellos, en tu repositorio ni en tu juego. Tus propios mapas, y los hechos con
texturas libres, sí son tuyos.
