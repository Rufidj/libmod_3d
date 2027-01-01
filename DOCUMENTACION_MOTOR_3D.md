# libmod_3d — Documentación completa del motor 3D para BennuGD2

> Motor de renderizado 3D moderno (OpenGL 3.3+/4.0) integrado como **módulo nativo**
> de BennuGD2. Se importa desde un `.PRG` con `import "libmod_3d";` y expone ~350
> funciones `G3D_*` para escenas, modelos (glTF/OBJ/FBX/MD3/Tomb Raider), PBR,
> sombras, IBL, agua, físicas (Jolt), partículas, terreno, mundos grandes, etc.
>
> Este documento describe **qué contiene cada fichero fuente** y **qué hace cada
> función exportada**, además de **cómo compilarlo junto a BennuGD2**.

---

## Índice

1. [Arquitectura general](#1-arquitectura-general)
2. [Cómo se integra un módulo en BennuGD2](#2-cómo-se-integra-un-módulo-en-bennugd2)
3. [Compilación junto a BennuGD2](#3-compilación-junto-a-bennugd2)
4. [Mapa de ficheros del código fuente](#4-mapa-de-ficheros-del-código-fuente)
5. [Estructuras de datos principales](#5-estructuras-de-datos-principales)
6. [Referencia de la API por subsistemas](#6-referencia-de-la-api-por-subsistemas)

Cómo usar los mapas (tus `.wld`, DIV2, Doom, Duke Nukem 3D, Quake, Half-Life, `.map` fuente): [docs/MAPAS.md](docs/MAPAS.md)
(in English: [docs/MAPS.md](docs/MAPS.md)).

---

## 1. Arquitectura general

El motor es un **pipeline de renderizado forward** con:

- **Forward+ con sombras**: shadow mapping (CSM), PBR Cook‑Torrance GGX.
- **IBL real** generado desde el propio cielo (cubemap de irradiancia + prefiltrado + BRDF LUT).
- **Post‑proceso**: HDR, tonemapping, bloom, SSAO, SMAA (antialias), FSR 1 (reescalado).
- **Culling**: frustum + occlusion queries por hardware + LOD por distancia.
- **Físicas**: backend **Jolt Physics** (por defecto) o un fallback cinemático propio.
- **Contenido**: cargadores glTF/GLB, OBJ, FBX (ufbx), MD3 y niveles nativos de Tomb Raider (TR1–TR5).
- **Mundos grandes**: instancing GPU, streaming por tiles, generación procedural, *world rebase* (precisión).
- **Herramientas de mundo**: terreno esculpible, pintura de texturas, prefabs, ficheros `.scene`.

Plataforma principal: **PC (Linux/Windows/macOS), OpenGL 3.3+/4.0**. Hay ganchos
previstos para VITA/Android con degradación (renderer alternativo aún no incluido).

Estado global en `g_3d_engine` (ver [`libmod_3d.h`](libmod_3d.h)): límites fijos de
4096 entidades, 16 escenas, 16 cámaras, 1024 luces, 256 materiales, 512 modelos, 1024 texturas.

---

## 2. Cómo se integra un módulo en BennuGD2

BennuGD2 carga funciones nativas desde una librería dinámica (`libmod_3d.so` /
`.dll` / `.dylib`). El puente está en [`libmod_3d_exports.h`](libmod_3d_exports.h):

- **`constants_def[]`** — constantes visibles en el `.PRG`: `C_3D`,
  `G3D_LIGHT_DIRECTIONAL/POINT/SPOT`, `C3D_ENTITY/LIGHT/CAMERA`.
- **`locals_def`** — variables locales que se inyectan en **cada proceso** cuando
  se importa el módulo: `angle_x/y/z`, `size_z`, `entity`, `target_x/y/z`, `fov`,
  `intensity`, `range`, `cone_angle`.
- **`functions_exports[]`** — la tabla `FUNC(nombre, firma, tipo_retorno, wrapper)`.
- **`module_initialize` / `module_finalize`** — ganchos de carga/descarga.

### Cómo leer las firmas (importante para este documento)

Cada función se declara con `FUNC("NOMBRE", "firma", TIPO_RETORNO, wrapper_bgd)`.
La cadena de **firma** codifica los parámetros, un carácter por parámetro:

| Letra | Tipo en el `.PRG` | Significado |
|:---:|---|---|
| `I` | `INT` | entero (64 bits) |
| `F` | `FLOAT`/`DOUBLE` | real (en BennuGD2 los `FLOAT` son `double`) |
| `S` | `STRING` | cadena (ruta de fichero, nombre…) |
| `P` | puntero / variable por referencia | **parámetro de salida**: pasas una variable y la función la rellena |
| `""` | (vacío) | sin parámetros |

El tipo de retorno es `TYPE_INT` o `TYPE_FLOAT`. En este documento, junto a cada
función, se indica su firma tal cual aparece en la tabla.

> **Convención de ángulos:** muchas demos multiplican los grados por `1000`
> (p.ej. `sin(yaw * 1000)`) porque las funciones trigonométricas de BennuGD2
> trabajan en **milésimas de grado**. Las funciones que reciben rotaciones en el
> motor esperan **grados** (internamente `g3d_model_spawn` convierte con `MD2RAD`).

---

## 3. Compilación junto a BennuGD2

El módulo vive dentro del árbol de BennuGD2 en `modules/libmod_3d/` y se compila
como parte del build global. Se apoya en librerías del propio BennuGD2:
`bgdrtm` (runtime), `bggfx` (gráficos 2D/ventana) y `sdlhandler`.

### 3.1 Dependencias

- **CMake ≥ 3.5** y un compilador C/C++ (C++17 para Jolt).
- **SDL2**, **SDL2_image**, **OpenGL** (dev packages).
- **Jolt Physics**: viene *vendored* en `jolt/` (MIT). No hace falta submódulo ni
  red; un clon del repo ya compila con físicas. Con `-DUSE_JOLT=OFF` se usa el
  fallback en `libmod_3d_physics.c`.
- **cgltf.h**, **ufbx.c/.h**, **stb**‑style headers: incluidos en el módulo.

### 3.2 Build completo (recomendado)

Desde la raíz del repo BennuGD2, el script `build.sh` configura CMake y compila
todo (compilador `bgdc`, intérprete `bgdi`, y todos los módulos incluido este):

```bash
cd /home/ruben/BennuGD2
./build.sh linux            # target linux-gnu -> salida en build/linux-gnu/bin/
# opciones útiles:  debug   clean   verbose   one-job   static
# otros targets:    windows  windows32  linux32  macosx  switch  android
```

Resultado en `build/linux-gnu/bin/`: `bgdc`, `bgdi`, `libmod_3d.so` y el resto de módulos.

### 3.3 Recompilar SOLO el módulo 3D (iteración rápida)

Cuando ya existe el directorio de build y solo tocas C del motor:

```bash
cd /home/ruben/BennuGD2/build/linux-gnu
make mod_3d                 # reconstruye y enlaza libmod_3d.so en ../../bin/
```

> El *target* de CMake se llama **`mod_3d`** (no `libmod_3d`). El `.so` se deja en
> `build/linux-gnu/bin/`, que es donde `bgdi` busca los módulos.

### 3.4 Compilar y ejecutar un `.PRG`

```bash
cd /home/ruben/BennuGD2/modules/libmod_3d/TEST
bgdc TEST_TR.PRG            # compila  -> TEST_TR.dcb
bgdi TEST_TR.dcb           # ejecuta
```

Un `.PRG` mínimo importa el módulo así:

```c
import "libmod_gfx";
import "libmod_misc";
import "libmod_input";
import "libmod_3d";
```

### 3.5 Notas de plataforma (del `CMakeLists.txt`)

- `-D__LIBMOD_3D` define el módulo; en VITA se añade `-DVITA` y se excluye Jolt.
- Jolt se compila como estático con **PIC** (posición independiente) porque se
  enlaza dentro del `.so`; se desactivan sus tests/samples/viewer.
- `mod_3d` se compila como **C++17** cuando Jolt está activo (por el `.cpp`).

---

## 4. Mapa de ficheros del código fuente

Todos los `.c` listados están en el `CMakeLists.txt` (39 fuentes propias, más
`ufbx.c` y, opcionalmente, `libmod_3d_jolt.cpp`). Cada `.c` tiene su `.h` salvo donde se indica.

### 4.1 Núcleo e infraestructura

| Fichero | Contenido |
|---|---|
| [`libmod_3d.c`](libmod_3d.c) / `.h` | **Corazón del módulo.** Estado global `g_3d_engine`, ganchos `module_initialize/finalize`, y **la mayoría de wrappers `*_bgd`** que convierten los parámetros de BennuGD2 a las llamadas C. Aquí vive `g3d_model_spawn` (instancia un modelo entero con materiales PBR automáticos). Define tipos `G3D_Material/Texture/Mesh/Model/Entity/Light/Camera/Scene/Engine`. |
| [`libmod_3d_exports.h`](libmod_3d_exports.h) | Tabla de exportación a BennuGD2 (constantes, locals y `FUNC(...)`). Es el **índice de toda la API pública**. |
| [`libmod_3d_math.c`](libmod_3d_math.c) / `.h` | Matemáticas 3D sin dependencias: `Vec2/3/4`, `Quat`, `Mat4` (4x4 *column‑major*), transformaciones, proyecciones, look‑at. Base de todo lo demás. |
| [`libmod_3d_shader.c`](libmod_3d_shader.c) / `.h` | Compilación/enlazado de shaders GLSL y gestión de *uniforms*. Variantes PC (GL 3.3+) y GLES2. Contiene el código GLSL del PBR/sombras/post. |
| [`libmod_3d_texture.c`](libmod_3d_texture.c) / `.h` | Carga de imágenes (PNG/JPG/TGA… vía SDL2_image), subida a GPU y caché de texturas. Exporta `G3D_LOAD_TEXTURE`. |
| [`libmod_3d_mesh.c`](libmod_3d_mesh.c) / `.h` | Estructuras de malla y *buffers* GPU (VAO/VBO/EBO). Cálculo de AABB (`g3d_mesh_calculate_bounds`, `g3d_model_calculate_bounds`), submallas, subida de vértices. |
| [`libmod_3d_renderer.c`](libmod_3d_renderer.c) / `.h` | **Pipeline forward.** Orquesta: frustum culling → paso de sombras (depth) → paso forward con iluminación PBR → post (fog, HDR, bloom, SSAO, SMAA, FSR). Contiene casi toda la configuración de render (`g3d_set_*`). Fichero más grande junto a `libmod_3d.c`. |
| [`libmod_3d_camera.c`](libmod_3d_camera.c) / `.h` | Cámaras: matrices vista/proyección, FPS/3ª persona/ortográfica, FOV, look‑at. |
| [`libmod_3d_scene.c`](libmod_3d_scene.c) / `.h` | Gestión de escenas: colecciones de entidades, luces y cámaras. |
| [`libmod_3d_entity.c`](libmod_3d_entity.c) / `.h` | Entidades (objetos con transform + malla + material). `g3d_model_spawn` y helpers de instanciación de submallas. |
| [`libmod_3d_material.c`](libmod_3d_material.c) / `.h` | Materiales: color base, metallic, roughness, texturas y mapas PBR (normal/metal/rough). |
| [`libmod_3d_light.c`](libmod_3d_light.c) / `.h` | Luces direccional/punto/foco, con sombras y calidad de sombra. |

### 4.2 Cargadores de modelos

| Fichero | Contenido |
|---|---|
| [`libmod_3d_gltf.c`](libmod_3d_gltf.c) / `.h` | Cargador **glTF 2.0** (`.gltf`/`.glb`) vía cgltf. Convierte a `G3DModel` con mallas, materiales PBR, esqueleto y animaciones. Opciones de *recenter* y *chunking* espacial. Camino más robusto para personajes. |
| [`libmod_3d_obj.c`](libmod_3d_obj.c) / `.h` | Cargador **Wavefront .obj** (mallas estáticas + texturas base‑color desde `.mtl`). |
| [`libmod_3d_fbx.c`](libmod_3d_fbx.c) / `.h` | Cargador **FBX** vía `ufbx` (estático + *skinned* + animaciones, estilo Mixamo). Búsqueda tolerante de texturas por nombre/ruta (incluye *fallback* por nombre de material cuando el FBX no trae enlaces). |
| `ufbx.c` / `ufbx.h` | Librería *single‑file* de parseo FBX (terceros). |
| [`libmod_3d_trlevel.c`](libmod_3d_trlevel.c) / `.h` | **Cargador nativo de niveles Tomb Raider** (`.PHD`/`.TR2`/`.tr4`/`.TRC`, TR1–TR5). Lee rooms, geometría y texturas del propio nivel; detecta versión por *magic*/extensión. `G3D_LOAD_TR`, `G3D_TR_PROBE`. |
| [`libmod_3d_anim.c`](libmod_3d_anim.c) / `.h` | Reproducción de **animación esqueletal** (glTF/FBX), *skinning* en CPU. Muestreo de poses, *blending*, bloqueo de raíz (`lock_root`). |

### 4.3 Físicas y colisión

| Fichero | Contenido |
|---|---|
| [`libmod_3d_collide.c`](libmod_3d_collide.c) / `.h` | Colisión **sencilla** contra AABB de entidades marcadas como sólidas: *move‑and‑slide* de un cilindro vertical y *raycast* rayo‑vs‑cajas. Suficiente para muros/props y *picking*. |
| [`libmod_3d_physics.c`](libmod_3d_physics.c) / `.h` | Capa física **cinemática ligera** propia: *character controllers* de cápsula (andar/saltar sobre el heightmap o superficie vóxel, deslizar en pendientes, subir escalones) y cajas AABB. También contiene la implementación *fallback* de *rigid bodies* (cuando `USE_JOLT` está apagado). |
| [`libmod_3d_jolt.cpp`](libmod_3d_jolt.cpp) | Backend **Jolt Physics** (opcional, por defecto ON). Implementa la misma API `g3d_rigidbody_*`/colisión de malla que `physics.c`, alimentando el heightmap del terreno como *HeightFieldShape*. Los `.PRG` no cambian según el backend. |

### 4.4 Entorno, cielo y agua

| Fichero | Contenido |
|---|---|
| [`libmod_3d_sky.c`](libmod_3d_sky.c) / `.h` | Cielo: gradiente vertical procedural (cénit→horizonte con *glow* de sol) o panorama equirectangular. Nubes y nubes bajas. |
| [`libmod_3d_ibl.c`](libmod_3d_ibl.c) / `.h` | **Image Based Lighting real** generado desde el cielo que se está renderizando: cubemap de entorno → irradiancia (difuso) + cadena prefiltrada (especular por *roughness*) + BRDF LUT. Captura perezosa (solo al cambiar el cielo). |
| [`libmod_3d_water.c`](libmod_3d_water.c) / `.h` | **Superficie de agua animada**: plano con shader propio (olas por suma de senos, normales analíticas, Fresnel, especular de sol, transparencia, reflexión planar/SSR, océano, ripples/splashes). |
| [`libmod_3d_flow.c`](libmod_3d_flow.c) / `.h` | **Agua en movimiento** (cascadas/ríos): cintas cuya textura hace *scroll* a lo largo; verticales = cascada, inclinadas = río. |
| [`libmod_3d_watersim.c`](libmod_3d_watersim.c) / `.h` | **Simulación de agua unificada** (campo de altura *shallow‑water*, Mei et al.): el agua es un campo de PROFUNDIDAD por celda sobre el terreno; fluye cuesta abajo, y lagos/ríos/cascadas/deltas emergen de una sola superficie. Autoría = fuentes + gravedad. |
| [`libmod_3d_fluidfill.c`](libmod_3d_fluidfill.c) | **Inundación de depresiones** (*flood‑fill*): dado un terreno y una semilla, halla el nivel de desbordamiento y genera una malla plana de lago que se ajusta a la cuenca. (Sin `.h`.) |
| [`libmod_3d_fire.c`](libmod_3d_fire.c) / `.h` | **Fuego procedural** (antorchas/hogueras): *billboard* con shader de llama por ruido (HDR para que haga *bloom*) + luz de punto cálida y parpadeante. |
| [`libmod_3d_particles.c`](libmod_3d_particles.c) / `.h` | **Partículas GPU** (*point sprites*): spray de cascada, salpicaduras, niebla, fuentes. Emisor con pool de partículas actualizado en CPU. |
| [`libmod_3d_mirror.c`](libmod_3d_mirror.c) / `.h` | **Espejos planos** (varios, cada uno con su reflexión): renderiza la escena reflejada en la textura del espejo; sin asset de textura. |

### 4.5 Post‑proceso y culling

| Fichero | Contenido |
|---|---|
| [`libmod_3d_occlusion.c`](libmod_3d_occlusion.c) / `.h` | **Occlusion culling por hardware** (*GL occlusion queries*): tras el paso opaco, prueba la AABB de cada entidad contra el *depth*; si ninguna muestra pasa, se descarta el fotograma siguiente. Visibilidad con 1 frame de retardo (sin *stalls*). |
| [`libmod_3d_smaa.c`](libmod_3d_smaa.c) / `.h` | **SMAA 1x** (antialias, Jimenez et al.): 3 pasos sobre la imagen LDR (detección de bordes → pesos de mezcla con LUTs → *blending*). Prerrequisito de FSR. Fuentes vendored en `smaa/` y `smaa_shader.h`. |
| [`libmod_3d_fsr.c`](libmod_3d_fsr.c) / `.h` | **AMD FSR 1** (reescalado espacial): EASU (upsample adaptativo a bordes) + RCAS (sharpen). Renderiza a menor resolución y escala a la de pantalla. Fuentes en `fsr/` y `fsr_shader.h`. |

### 4.6 Terreno y herramientas de mundo

| Fichero | Contenido |
|---|---|
| [`libmod_3d_primitives.c`](libmod_3d_primitives.c) / `.h` | Generación de **primitivas**: cubo, esfera, plano, terreno (heightmap), acantilados, montañas. |
| [`libmod_3d_terrain.c`](libmod_3d_terrain.c) / `.h` | **Edición de terreno en runtime** (para el editor): pinceles de subir/bajar, suavizar, aplanar; recalcula normales y re‑sube la malla. |
| [`libmod_3d_paint.c`](libmod_3d_paint.c) / `.h` | **Pintura de texturas sobre terreno**: un lienzo RGBA 0..1 estirado sobre el terreno; se rellena con una base y se pintan otras texturas con pincel, horneando un único albedo. |
| [`libmod_3d_chunkterrain.c`](libmod_3d_chunkterrain.c) / `.h` | **Terreno por chunks** (mundos kilométricos): un único array de alturas compartido, renderizado como rejilla de mallas para *frustum‑cull* por chunk; bordes sin costuras (geometría y luz). El estado lo posee el llamante (editor). |
| [`libmod_3d_cave.c`](libmod_3d_cave.c) / `.h` | **Cuevas por vóxeles** (híbrido con heightmap): volúmenes de densidad subterráneos esculpidos con pincel esférico 3D, mallados con *marching cubes* (ver tablas en `libmod_3d_mctables.h`). |
| [`libmod_3d_voxterrain.c`](libmod_3d_voxterrain.c) / `.h` | **Terreno vóxel completo** (marching cubes): todo el terreno es un campo de densidad 3D por chunks; soporta cuevas/salientes/arcos y un pincel único de cavar/añadir. Superficie derivada para agua/colisión. |
| [`libmod_3d_worldgen.c`](libmod_3d_worldgen.c) / `.h` | **Terreno procedural** para mundos *streameados*: función de altura determinista (fBm *value noise*); mismas coords → mismo terreno, tiles adyacentes casan en las costuras. Biomas y texturas por altura. |
| [`libmod_3d_pick.c`](libmod_3d_pick.c) / `.h` | **Picking pantalla→mundo**: desproyecta un píxel y marcha el rayo contra el *heightfield*, dando el punto bajo el cursor (colocar cosas con el ratón). |
| [`libmod_3d_prefab.c`](libmod_3d_prefab.c) / `.h` | **Prefabs**: grupos nombrados de piezas (cajas) con transform/color/textura/collider; se guardan/cargan en texto y se instancian en la escena con posición + yaw. |
| [`libmod_3d_scenefile.c`](libmod_3d_scenefile.c) / `.h` | **Ficheros `.scene`** (mapa declarativo en texto): terreno, cielo, niebla, luces, vegetación esparcida, modelos y prefabs. El editor externo escribe, el runtime carga con una llamada. Incluye punto de aparición del jugador. |

### 4.7 Mundos grandes: instancing y streaming

| Fichero | Contenido |
|---|---|
| [`libmod_3d_instance.c`](libmod_3d_instance.c) / `.h` | **Instancing GPU** para vegetación/props: una malla dibujada muchas veces en una *draw call*, con transform por instancia, *culling* por distancia+frustum, LOD barato y *wind sway* opcional. También *scatter* (esparcir) y skinning en GPU. |
| [`libmod_3d_stream.c`](libmod_3d_stream.c) / `.h` | **Streaming por tiles** (open world): divide el mundo en rejilla; cada `update` reporta tiles que ENTRAN (poblar) y SALEN (liberar) del radio de carga. El juego decide qué vive en cada tile (sin callbacks C→script). Síncrono en esta versión. |

### 4.8 Recursos vendored

| Ruta | Contenido |
|---|---|
| `jolt/` | Jolt Physics (fuente completa, MIT). |
| `recast/` | Recast, Detour y DetourCrowd 1.6.0 (zlib): malla de navegación, caminos y multitudes. |
| `smaa/`, `smaa_shader.h` | Shaders/LUTs oficiales de SMAA. |
| `fsr/`, `fsr_shader.h` | Shaders de AMD FidelityFX Super Resolution 1. |
| `cgltf.h` | Parser glTF *single‑file*. |
| `ufbx.c/.h` | Parser FBX *single‑file*. |
| `libmod_3d_mctables.h` | Tablas de *marching cubes* (cuevas/vóxel). |
| `libmod_3d_cloud_glsl.h` | GLSL de nubes para el cielo. |

### 4.9 Cloth (simulación de tela)

| Fichero | Contenido |
|---|---|
| [`libmod_3d_cloth.c`](libmod_3d_cloth.c) / `.h` | **Tela por Verlet** (banderas, telas colgantes): rejilla de partículas con restricciones de distancia; se ancla un borde, se sopla viento y una esfera (el personaje) la empuja. El resultado es una `G3DMesh` normal (texturizada/iluminada/sombreada). |

---

## 5. Estructuras de datos principales

Definidas en [`libmod_3d.h`](libmod_3d.h). Resumen de las más relevantes:

- **`G3D_Material`** — albedo, especular, shininess, *metallic*, *roughness*,
  alpha; IDs de texturas (albedo/normal/rough/metal, −1 si no hay); `blend_mode`
  (0 opaco, 1 alpha, 2 aditivo); `cull_face` (0 back, 1 front, 2 none).
- **`G3D_Texture`** — dimensiones, canales, datos crudos y *handle* GPU.
- **`G3D_Mesh`** — posiciones/normales/texcoords/índices, `material_id`, VAO/VBO/EBO.
- **`G3D_Model`** — array de mallas + animaciones + AABB.
- **`G3D_Transform`** — posición, rotación (cuaternión), escala, *euler* cacheado,
  `model_matrix`, `parent_id`.
- **`G3D_Entity`** — transform + `model_id` + `material_override` + estado de
  animación + `physics_body_id` + visibilidad/sombra.
- **`G3D_Light`** — tipo, color, intensidad, posición/dirección, rango, cono,
  *shadow map* y matriz de espacio de luz.
- **`G3D_Camera`** — posición/target/up, *euler*, proyección (persp/orto), FOV,
  planos near/far, matrices vista/proyección.
- **`G3D_Scene`** — arrays de entidades/luces/cámaras/cuerpos, luz ambiente,
  niebla, color de fondo.
- **`G3D_Engine`** — estado global: dimensiones, escena activa, pools de
  modelos/texturas/materiales, contexto GPU, flags de debug, delta time.

Procesos `C_3D` en BennuGD2: las locales inyectadas (`CSUBTYPE`, `COORDX/Y/Z`,
`ANGLE_X/Y/Z`, `SIZE*`, `ENTITY`) permiten manejar entidades/luces/cámaras como
procesos con `CSUBTYPE` = `C3D_ENTITY/LIGHT/CAMERA`.

---

## 6. Referencia de la API por subsistemas

> Formato: **`NOMBRE_BGD`** `(firma)` → retorno — descripción.
> Recuerda la leyenda de firmas de la [§2](#cómo-leer-las-firmas-importante-para-este-documento).
>
> **Orden de parámetros verificado** contra las firmas C reales y los *wrappers*
> `*_bgd` (segunda pasada). Donde una función recibe varios `float`/`int`, se
> listan sus parámetros en el orden exacto en que hay que pasarlos.

### 6.1 Escena

| Función | Firma | Descripción |
|---|---|---|
| `G3D_SCENE_CREATE` | `S`→I | Crea una escena con nombre; devuelve su id. |
| `G3D_SCENE_DESTROY` | `I`→I | Destruye la escena. |
| `G3D_SCENE_SET_ACTIVE` | `I`→I | Fija la escena activa (la que se renderiza). |

### 6.2 Entidades

| Función | Firma | Descripción |
|---|---|---|
| `G3D_ENTITY_SPAWN` | `IIFFF`→I | Crea una entidad en `(scene, model, x, y, z)`; devuelve id. |
| `G3D_ENTITY_DESTROY` | `I`→I | Destruye una entidad. |
| `G3D_MODEL_DESPAWN` | `I`→I | Elimina un modelo instanciado con `G3D_MODEL_SPAWN` (raíz + submallas). |
| `G3D_ENTITY_SET_POSITION` | `IFFF`→I | Posición mundial de la entidad. |
| `G3D_ENTITY_SET_ROTATION` | `IFFF`→I | Rotación `(pitch, yaw, roll)`. |
| `G3D_ENTITY_SET_SCALE` | `IFFF`→I | Escala `(sx, sy, sz)`. |
| `G3D_ENTITY_GET_POSITION` | `IPPP`→I | Lee la posición en 3 variables por referencia. |
| `G3D_ENTITY_SET_PARENT` | `II`→I | Emparenta la entidad a otra (jerarquía de transforms). |
| `G3D_ENTITY_SET_MESH` | `II`→I | Asigna una malla concreta a la entidad. |
| `G3D_ENTITY_SET_MATERIAL` | `II`→I | Asigna un material (override) a la entidad. |
| `G3D_ENTITY_SET_ALPHA` | `II`→I | Transparencia global de la entidad. |
| `G3D_ENTITY_SET_COLOR` | `IIII`→I | Tinte de color (RGBA como enteros). |
| `G3D_ENTITY_SET_BLEND` | `II`→I | Modo de mezcla (opaco/alpha/aditivo). |

### 6.3 Cámaras

| Función | Firma | Descripción |
|---|---|---|
| `G3D_CAMERA_DESTROY` | `I` | Libera una cámara; `ALL_CAMERA` (0) las libera todas. |
| `G3D_CAMERA_CREATE` | (—)→I | Crea una cámara; devuelve su id (desde 1), o -1 si no se pudo. |
| `G3D_CAMERA_SET_ACTIVE` | `I`→I | Cámara activa. |
| `G3D_CAMERA_SET_POSITION` | `IFFF`→I | Posición de la cámara. |
| `G3D_CAMERA_LOOK_AT` | `IFFFFFF`→I | Mira a `(tx,ty,tz)` con *up* `(ux,uy,uz)`. |
| `G3D_CAMERA_SET_PROJECTION` | `II`→I | Proyección: 0 perspectiva, 1 ortográfica. |
| `G3D_CAMERA_SET_FOV` | `IF`→I | Campo de visión vertical (grados). |

### 6.4 Carga y consulta de modelos

| Función | Firma | Descripción |
|---|---|---|
| `G3D_LOAD_GLTF` | `S`→I | Carga `.gltf`/`.glb` (malla+PBR+esqueleto+animaciones). Camino recomendado para personajes. |
| `G3D_LOAD_OBJ` | `S`→I | Carga Wavefront `.obj` (estático). |
| `G3D_LOAD_FBX` | `S`→I | Carga FBX (estático/skinned/animado, vía ufbx). |
| `G3D_LOAD_MD3` | `S`→I | Carga modelos MD3 (Quake III). |
| `G3D_LOAD_TR` | `S`→I | Carga un nivel nativo de Tomb Raider (TR1–TR5); devuelve el modelo del nivel. |
| `G3D_TR_PROBE` | `S`→I | Detecta la versión TR del fichero (1–5) sin cargarlo del todo. |
| `G3D_LOAD_GLTF_FRACTURED` | `S`→I | Carga un glTF pensado para fractura/destrucción. |
| `G3D_GLTF_SET_RECENTER` | `I`→I | Activa/desactiva recentrado del modelo glTF al origen. |
| `G3D_GLTF_SET_CHUNKING` | `F`→I | Tamaño de *chunk* espacial para partir mallas grandes de glTF. |
| `G3D_MODEL_MESH` | `I`→I | Devuelve la malla principal del modelo. |
| `G3D_MODEL_TEXTURE` | `I`→I | Devuelve la textura principal del modelo. |
| `G3D_MODEL_SUBMESH_COUNT` | `I`→I | Nº de submallas del modelo (p.ej. rooms de un nivel TR). |
| `G3D_MODEL_SUBMESH` | `II`→I | Devuelve la submalla `i`. |
| `G3D_MODEL_SUBMESH_TEXTURE` | `II`→I | Textura de la submalla `i` (−1 si no hay). |
| `G3D_MODEL_SUBMESH_MAP` | `III`→I | Mapa PBR de la submalla `i` por tipo (1 normal, 2 metallic, 3 roughness). |
| `G3D_MODEL_SET_MATERIAL_MAP` | (modelo I, material S, tipo I, textura I)→I | Asigna un mapa a las submallas de un modelo cargado cuyo material (nombre del glTF) empieza por `material` (sin distinguir mayúsculas; "" = todas): tipo 1 normal, 2 metálico, 3 rugosidad, 4 altura (relieve por paralaje; con `textura` 0 se saca del brillo de su color). Llamar antes de `G3D_MODEL_SPAWN`. Devuelve cuántas submallas cambió. |
| `G3D_MODEL_SET_MATERIAL_PARALLAX` | (modelo I, material S, profundidad F)→I | Profundidad del relieve de esas submallas (0 = sin relieve). Antes de `G3D_MODEL_SPAWN`. |
| `G3D_MODEL_SET_MATERIAL_WORLD_UV` | (modelo I, material S, por_metro F)→I | Esas submallas en triplanar (como `G3D_MATERIAL_SET_WORLD_UV`). Antes de `G3D_MODEL_SPAWN`. Devuelve cuántas cambió. |
| `G3D_MODEL_SET_MATERIAL_NOTILE` | (modelo I, material S, cantidad F)→I | Anti‑repetición en esas submallas (como `G3D_MATERIAL_SET_NOTILE`). Antes de `G3D_MODEL_SPAWN`. |
| `G3D_MODEL_SET_TERRAIN_RULES` | (modelo I, material S, roca° F, nieve y F, borde nieve F, variación F)→I | Reglas sobre el mapa de mezcla de esas submallas (después de `G3D_MODEL_SET_MATERIAL_SPLAT`): **roca** donde la pendiente pasa de `roca°` según la normal real, así un cortado es roca aunque el mapa pintado sea grueso (0 = apagado); **nieve** por encima de `nieve y` con un borde irregular de `borde nieve` m, que no se queda en los cortados (0 = apagado); **variación** de tono a gran escala 0..1 para que un valle no sea una textura repetida. La hierba sigue las mismas reglas. |
| `G3D_MODEL_SUBMESH_MATERIAL` | (modelo I, submalla I)→S | Nombre del material de esa submalla. |
| `G3D_MODEL_SUBMESH_LOD` | `III`→I | Fija/consulta el LOD de una submalla. |
| `G3D_MODEL_SUBMESH_CX/CY/CZ` | `II`→F | Centro (x/y/z) de la AABB de la submalla `i`. |
| `G3D_MODEL_SUBMESH_HX/HY/HZ` | `II`→F | Semiejes (x/y/z) de la AABB de la submalla `i`. |
| `G3D_MODEL_HEIGHT` | `I`→F | Altura del modelo (extensión en Y del bind‑pose). |
| `G3D_MODEL_SIZE` | `I`→F | Tamaño (diagonal/extensión) del modelo. |
| `G3D_MODEL_ORIENT` | `IFFF`→I | Reorienta el modelo (corrige ejes al importar). |
| `G3D_MODEL_SPAWN` | `IIFFFFF`→I | **Instancia un modelo entero** en `(scene, model, x, y, z, height, roty)`: crea una raíz + una entidad por submalla con materiales PBR automáticos. `height>0` escala a esa altura; `roty` en grados. Devuelve la entidad raíz. |
| `G3D_MODEL_SET_GPU_SKIN` | `II`→I | Activa *skinning* en GPU para el modelo. |
| `G3D_LOAD_TEXTURE` | `S`→I | Carga una textura suelta desde fichero; devuelve id. |

### 6.5 Animación esqueletal

| Función | Firma | Descripción |
|---|---|---|
| `G3D_MODEL_ANIM_COUNT` | `I`→I | Nº de animaciones del modelo. |
| `G3D_MODEL_ANIM_DURATION` | `II`→F | Duración (s) de la animación `a`. |
| `G3D_MODEL_ANIMATE` | `IIFI`→I | Reproduce la animación `a` en tiempo `t` (`loop` 0/1). |
| `G3D_MODEL_ANIMATE_BLEND` | `IIFIFFI`→I | Mezcla dos animaciones: `(model, a0, t0, a1, t1, peso, loop)` con `peso` 0..1. |
| `G3D_MODEL_ANIMATE_ALL` | `IFI`→I | Aplica una animación global a todo (`model, t, loop`). |
| `G3D_MODEL_REST_POSE` | `I`→I | Pone el modelo en su pose de reposo (bind). |
| `G3D_MODEL_LOCK_ROOT` | `II`→I | Bloquea la traslación del hueso raíz (anima "en el sitio"; la física mueve al personaje). |

### 6.6 Materiales

| Función | Firma | Descripción |
|---|---|---|
| `G3D_MATERIAL_CREATE` | (—)→I | Crea un material; devuelve id. |
| `G3D_MATERIAL_SET_COLOR` | `IFFFF`→I | Color base RGBA. |
| `G3D_MATERIAL_SET_METALLIC` | `IF`→I | Factor metálico 0..1. |
| `G3D_MATERIAL_SET_ROUGHNESS` | `IF`→I | Rugosidad 0..1. |
| `G3D_MATERIAL_SET_LAVA` | `IF`→I | **Lava viva** `(material, 0..1)`: roca fundida procedural en espacio de mundo (placas de costra oscura que flotan y se rompen, grietas incandescentes que laten, todo subiendo despacio). Brilla sola (no necesita `G3D_MATERIAL_SET_EMISSIVE`); la textura de color solo da detalle a la costra. Al ser de mundo, una caja que crece o se mueve sigue siendo un único cuerpo de lava sin estirarse. 0 = apagado. |
| `G3D_MATERIAL_SET_TEXTURE` | `III`→I | Asigna textura a un *slot* `(material, slot, texture)`. |
| `G3D_MATERIAL_SET_MAP` | `III`→I | Asigna mapa PBR `(material, tipo, texture)` — 1 normal, 2 metallic, 3 roughness, 4 altura (blanco = alto; activa el relieve con profundidad 0.04 si no se había fijado). |
| `G3D_MATERIAL_SET_PARALLAX` | `IF`→I | Relieve por *parallax occlusion mapping* `(material, profundidad)`: profundidad en unidades de UV (0.02–0.08 típico, 0 = apagado). Necesita mapa de altura (tipo 4). Con autosombra del sol dentro del relieve; si el material no tiene mapa de normales, la normal se saca de la altura. Se apaga solo con la distancia (mip). Coste: ~2 ms a 720p si cubre toda la pantalla. |
| `G3D_MATERIAL_SET_WORLD_UV` | `IF`→I | Proyección **triplanar** `(material, repeticiones por metro)`: los mapas (color, normal, rugosidad, metálico) se leen en espacio de mundo sobre los tres planos de los ejes, mezclados según la normal; nada se estira en laderas ni paredes y no hacen falta UV. 0 = UV de la malla. Apaga el relieve por paralaje. Las capas del suelo por mezcla (`G3D_MODEL_SET_MATERIAL_SPLAT`) ya se proyectan así solas en las pendientes. |
| `G3D_MATERIAL_SET_NOTILE` | `IF`→I | **Anti‑repetición** `(material, 0..1)`: cada zona lee la textura con otro desplazamiento y se funden con ruido, así no se ve el mosaico en superficies grandes. Coste: dos lecturas por mapa. Se combina con la triplanar. |
| `G3D_MATERIAL_SET_TRANSLUCENCY` | `IF`→I | **Translucidez de follaje** `(material, 0..1)`: el sol la atraviesa vista a contraluz, más cálida y saturada que la cara iluminada, con la sombra de las hojas de delante. Automática (0,6) en materiales no metálicos cuyo color tiene alfa recortado (hojas, helechos, tarjetas); < 0 = vuelve a automática, 0 = apagada. |

### 6.7 Luces

| Función | Firma | Descripción |
|---|---|---|
| `G3D_LIGHT_DESTROY` | `I` | Destruye una luz; `ALL_LIGHT` (0) las destruye todas. |
| `G3D_LIGHT_CREATE` | `IFFF`→I | Crea luz `(tipo, r, g, b)`; tipo 0 direccional, 1 punto, 2 foco. Devuelve su id (desde 1), o -1 si no se pudo. |
| `G3D_LIGHT_SET_POSITION` | `IFFF`→I | Posición (punto/foco). |
| `G3D_LIGHT_SET_DIRECTION` | `IFFF`→I | Dirección (direccional/foco). |
| `G3D_LIGHT_SET_INTENSITY` | `IF`→I | Intensidad. |
| `G3D_LIGHT_SET_COLOR` | `IFFF`→I | Color RGB. |
| `G3D_LIGHT_SET_RANGE` | `IF`→I | Rango (punto/foco). |
| `G3D_LIGHT_SET_CONE` | `IF`→I | Ángulo del cono (foco). |
| `G3D_LIGHT_ENABLE_SHADOW` | `II`→I | Activa sombras para esa luz. |
| `G3D_LIGHT_SET_SHADOW_QUALITY` | `II`→I | Resolución del shadow map (1024/2048/4096). |
| `G3D_SET_SUN` | `F`→I | Ajusta el sol (elevación/parámetro global de luz solar). |

Hasta 1024 luces por juego. Las de punto y foco se reparten cada fotograma en una rejilla de celdas (16×9 en pantalla × 24 cortes de profundidad, *clustered lighting*): cada píxel solo evalúa las luces que le tocan, sin el antiguo límite de 16 luces por objeto. Medido a 1080p con 1000 luces pequeñas: GL 409→750 fps. `G3D_CLUSTERS=0` (variable de entorno) vuelve al método antiguo; `G3D_CLUSTERS_DEBUG=1` imprime estadísticas.

### 6.8 Entorno y configuración de render

| Función | Firma | Descripción |
|---|---|---|
| `G3D_SET_CLEAR_COLOR` | `FFFF`→I | Color de borrado del fondo. |
| `G3D_SET_AMBIENT_LIGHT` | `FFFF`→I | Luz ambiente `(r,g,b,intensidad)`. |
| `G3D_SET_FOG` | `IFFFFF`→I | Niebla `(on, r, g, b, inicio, fin)`. |
| `G3D_WEATHER_SET` | `IF`→I | **Clima**: `(tipo, intensidad)`. tipo 0 = nada, 1 = nieve, 2 = lluvia; intensidad 0..1 (cuántas partículas se ven: sube y baja poco a poco para entrar y salir de una zona). Las partículas las calcula la GPU alrededor de la cámara (no hay que emitirlas) y las paredes las tapan. |
| `G3D_WEATHER_WIND` | `FF`→I | Viento horizontal `(x, z)` en m/s: los copos derivan; la lluvia, un poco. También es el viento de los árboles y la hierba: su dirección y su fuerza (5 m/s = 1; sin viento, una brisa de 1). |
| `G3D_WEATHER_STYLE` | `FFFFFF`→I | `(tamaño, velocidad_caída, r, g, b, lado_caja)`: multiplicadores (1 = normal), color y lado en m de la caja que sigue a la cámara (50 por defecto). Sin llamarla: nieve blanca y lluvia azulada. |
| `G3D_WEATHER_COVER` | `FFF`→F | `(x, y, z)`: 0..1, cuánto está a cubierto ese punto (túnel, techo, puente, cueva). Bajo techo el motor ya no dibuja gotas ni moja el suelo; sirve para que el juego tampoco salpique allí. Solo se sabe cerca de la cámara (unos 90 m) y mientras llueve, nieva o el suelo está mojado (si no, 0). Necesita el nivel en Jolt. |
| `G3D_WEATHER_SHELTER` | `""`→F | 0..1: cuánto está a cubierto la cámara (media de unos 6 m alrededor, cambia poco a poco al entrar en un túnel): para bajar el sonido de la lluvia. |
| `G3D_SET_WIREFRAME_MODE` | `I`→I | Modo alambre on/off. |
| `G3D_SET_SHADOWS` | `I`→I | Sombras globales on/off. |
| `G3D_SET_HDR` | `I`→I | Render HDR on/off. |
| `G3D_SET_TONEMAP` | `I`→I | Curva de tonos: 0 = recorte (por omisión), 1 = ACES, 2 = AgX (luces que se desaturan con naturalidad, como Blender), 3 = Khronos PBR Neutral (respeta los colores de las texturas y solo comprime las luces). |
| `G3D_SET_AUTO_EXPOSURE` | (on I, compensación F, velocidad F)→I | Exposición automática, como el ojo o una cámara: mide la luz (con más peso en el centro) y se adapta poco a poco; a la luz se adapta el doble de rápido que a la oscuridad. `compensación` en pasos (+1 = el doble de claro); `velocidad` en 1/s (0 = 1.5). Con ella encendida, `G3D_SET_EXPOSURE` queda compensada: para aclarar u oscurecer se usa `compensación`. |
| `G3D_SET_EXPOSURE_RANGE` | (mín F, máx F)→I | Cuánto puede corregir la exposición automática, en pasos (por omisión −4..+4). |
| `G3D_SET_GRADING` | (temperatura F, tinte F, contraste F, saturación F)→I | Gradación de color: temperatura −1..1 (+ = cálido), tinte −1..1 (+ = magenta), contraste y saturación (1 = sin cambio, 0 de saturación = blanco y negro). |
| `G3D_SET_LENS` | (viñeta F, grano F, aberración F)→I | Efectos de lente, 0..1 cada uno (0 = apagado). La aberración cromática es la más cara (~0,4 ms a 1440p). |
| `G3D_SET_LOCAL_EXPOSURE` | (on I, sombras F, luces F)→I | **Exposición local** (como UE5): el brillo de cada zona de la imagen se acerca a la media y se conserva el detalle de dentro, así la sombra de un bosque a contraluz se lee y el cielo no se quema. `sombras` / `luces` = cuánto de la diferencia se queda en las zonas oscuras / claras (1 = toda, 0,7 = buen punto de partida). Respeta los bordes: sin halos alrededor de las siluetas. Funciona con o sin `G3D_SET_AUTO_EXPOSURE`. |
| `G3D_SET_COLOR_BALANCE` | (sombras r,g,b F, luces r,g,b F, intensidad F)→I | **Color por tonos**: tiñe las sombras hacia un color y las luces hacia otro sin cambiar el brillo (1,1,1 = nada; p. ej. sombras frías 0,95,0,98,1,04 y luces cálidas 1,08,1,0,0,88 para la hora dorada). `intensidad` (vibrance) −1..1 satura más los colores apagados que los vivos. |
| `G3D_SET_LUT` | (ruta S, fuerza F)→I | Tabla de color 3D: PNG en tira (N·N × N, el formato de Unity/Unreal; también vertical) o `.cube` (DaVinci Resolve, Photoshop, Premiere...). `fuerza` 0..1 mezcla con la imagen original. Ruta `""` la quita. Devuelve 1 si se cargó. |
| `G3D_SET_DOF` | (on I, foco F, apertura F, desenfoque máx F)→I | Profundidad de campo con bokeh: `foco` en metros (≤ 0 = automático: enfoca lo más cercano del centro de la imagen y se adapta en ~¼ s), `apertura` = cuánto se desenfoca lo que no está a esa distancia (1 = suave, 2 = fuerte), `desenfoque máx` en píxeles a 1080p (por omisión 12). Primer plano y fondo se desenfocan por separado, sin bordes duros. ~0,2 ms a 1440p. |
| `G3D_SET_MOTION_BLUR` | (on I, fuerza F)→I | Desenfoque de movimiento de cámara y de cada objeto (personajes animados incluidos, con su propio vector). `fuerza` = parte del movimiento de un fotograma a 60 fps (0.5 = obturador de 180°, el del cine); no depende de los fps reales. Funciona con o sin TAA/FSR3. ~0,3 ms a 1440p. |
| `G3D_SET_VOLUMETRIC_FOG` | (on I, densidad F, altura F, caída F, anisotropía F)→I | Niebla volumétrica con haces de luz: el sol (con sus sombras), las luces de punto/foco y el ambiente iluminan la niebla. `densidad` por metro (0.005–0.03), la niebla se va aclarando por encima de `altura` según `caída` (0 = uniforme), `anisotropía` −1..1 (0.6 = brilla mirando hacia la luz). Media resolución con acumulación temporal. ~1 ms a 1080p. |
| `G3D_SET_VOLUMETRIC_FOG_DISTANCE` | `F`→I | Distancia máxima que recorre la niebla (por omisión 120 m). |
| `G3D_SET_VOLUMETRIC_FOG_LIGHT` | (sol F, luces F, ambiente F)→I | Multiplicadores de cuánto aporta cada fuente a la niebla (por omisión 1, 1, 1). |
| `G3D_SET_VOLUMETRIC_FOG_NOISE` | (cantidad F, tamaño F, viento_x F, viento_z F)→I | Rompe la niebla en jirones que se desplazan: `cantidad` 0..1 (0 = uniforme, por omisión), `tamaño` en metros de cada jirón, `viento_x`/`viento_z` en m/s. Las sombras de las nubes del cielo (`G3D_SKY_SET_CLOUDS`) también oscurecen los haces. |
| `G3D_SET_VOLUMETRIC_QUALITY` | (pasos_niebla I, pasos_nubes I)→I | **Calidad / coste** de los volúmenes: pasos por rayo de la niebla volumétrica (8..64, por omisión 24) y pasos máximos de las nubes volumétricas (16..160, por omisión 64); 0 = por omisión. Ambos se acumulan en el tiempo, así que los valores por omisión se ven como los antiguos 32 / 112 (unos 0,3 ms menos cada uno a 720p en una RTX 2070 SUPER). Bájalos para GPU modestas. |
| `G3D_SET_GRASS` | (on I, densidad F, altura F, radio F)→I | Hierba densa dibujada entera por la GPU alrededor de la cámara: `densidad` briznas por m² cerca (60 por omisión), `altura` en m (0,45), `radio` en m (50). Crece donde el mapa de mezcla del suelo tiene hierba (la capa G de `G3D_MODEL_SET_MATERIAL_SPLAT`), no sobre las carreteras del motor; anillos de detalle, viento y el sol a través de las briznas. La CPU no guarda nada por brizna. |
| `G3D_GRASS_COLOR` | (raíz r,g,b F, punta r,g,b F)→I | Color en la raíz y en la punta (lineal 0..1). |
| `G3D_GRASS_PARAMS` | (pendiente máx.° F, y mín. F, y máx. F, viento F)→I | Pendiente más empinada con hierba (35°), alturas del mundo donde crece (p. ej. por encima del agua), viento 0..2 (1). |
| `G3D_GRASS_GROUND` | (entidad I, peso F)→I | Marca una entidad como suelo: peso > 0 = hierba por toda ella, 0 = suelo pelado que tapa lo de debajo, < 0 = vuelve a lo normal (su mapa de mezcla). |
| `G3D_GRASS_REFRESH` | →I | El suelo cambió (nivel nuevo, carreteras): vuelve a tomar la foto del suelo. |
| `G3D_GRASS_PUSHER` | (entidad I, radio F)→I | Esa entidad aplasta la hierba a menos de `radio` m (un coche, un personaje): se tumba y se queda así un rato (hasta 16; radio 0 = deja de hacerlo). Solo cerca del suelo. Cuesta una pasada de 256×256 por fotograma mientras haya alguno. |
| `G3D_GRASS_TRAIL` | `F`→I | Segundos que tarda la hierba aplastada en levantarse (6 por omisión; 0 = solo se dobla mientras la empujan). |
| `G3D_SET_EXPOSURE` | `F`→I | Exposición HDR. |
| `G3D_SET_BLOOM` | `IFF`→I | Bloom `(on, umbral, intensidad)`. |
| `G3D_SET_SSAO` | `IFF`→I | Oclusión ambiental `(on, radio, intensidad)`: GTAO (horizontes en la profundidad, integración exacta con la normal del PBR) y, si hay trazado de rayos, RTAO (rayos cortos: ve también lo que está fuera de pantalla; `G3D_RTAO=0` fuerza GTAO). Oscurece solo la luz que no llega directa del sol (el sol tiene sus sombras). Se apaga sola a lo lejos, donde la precisión de la profundidad ya no resuelve el radio. `G3D_AO_DEBUG=1..4`: multiplicador final, oclusión, sombra de contacto, parte de sol. |
| `G3D_SET_CONTACT_SHADOWS` | `IF`→I | Sombras de contacto `(on, longitud en m)`: una marcha corta hacia el sol en la profundidad recoge las sombras pequeñas que el mapa de sombras pierde (ruedas, pies, base de muros). Solo con mapas de sombras (con sombras por rayos ya están). Encendidas por omisión, 0,6 m. |
| `G3D_SET_TERRAIN_DETAIL` | `FFF`→I | **Suelo cercano** con mapa de mezcla (G3D_MODEL_SET_MATERIAL_SPLAT) `(relieve, distancia, mezcla)`: relieve en m por unidad de brillo de sus texturas (0 = apagado; 1 es buen punto de partida), iluminado con las derivadas de pantalla sin volver a leer texturas, y se desvanece a `distancia` m; mezcla = fundido por altura entre capas (0 = apagado, 2 = las piedras y matas asoman sobre la capa vecina en vez de un fundido suave). Ambos apagados por defecto; casi gratis en la GPU. |
| `G3D_SET_SSR` | `IFF`→I | **Reflejos** `(on, distancia máx. en metros, rugosidad máx.)` (por omisión encendidos, 60 m, 0.6). Cada píxel opaco del PBR deja su normal, rugosidad y peso especular en un segundo destino; un pase recorre el rayo reflejado sobre la profundidad (reflejos en pantalla) y, con trazado de rayos, lanza un rayo de verdad donde la pantalla no sabe (fuera de cuadro o tapado). Superficies brillantes (pintura, metal, cristal opaco), asfalto mojado y charcos; lo rugoso se reparte con muestras GGX que promedia el TAA. Sustituye a los rayos por fragmento de antes (solo los transparentes siguen trazando en su shader). Solo Vulkan; en la PS5 a media resolución. Devuelve 0 si no está disponible. `G3D_SSR=0` lo apaga, `G3D_SSR_SCALE=2` media resolución, `G3D_SSR_DEBUG=1/2/3` peso y rugosidad / acierto en pantalla / lo que suma. |
| `G3D_SET_IBL` | `IF`→I | Image Based Lighting `(on, intensidad)`. |
| `G3D_IBL_REFRESH` | (—)→I | Fuerza recomputar el IBL desde el cielo actual. |
| `G3D_SET_OCCLUSION` | `I`→I | Occlusion culling on/off (encendido por defecto). Entidades: consultas de oclusión (solo OpenGL). Instancias (camino por GPU, Vulkan y GL 4.3): Hi-Z, una pirámide de la profundidad del fotograma anterior; lo que queda entero detrás de lo ya dibujado no se dibuja. Tras un salto de cámara (más de 4 m o unos 20° en un fotograma) se salta ese fotograma. `G3D_HIZ=0` apaga solo el Hi-Z. Bosque de 100.000 árboles tras un muro: 76,6 → 13,9 ms. En Vulkan las entidades usan oclusión por software: los oclusores grandes y opacos del fotograma (terreno, edificios, rocas grandes; sin texturas recortadas ni animación) se rasterizan en CPU a 256×128 y cada entidad tapada del todo no se dibuja, sin retraso. Todo lo dudoso se dibuja. `G3D_SOFTOCC=0` lo apaga, `G3D_SOFTOCC=1` lo fuerza también en GL. Coste: ~0,8 ms de CPU con un terreno de 257×257. |
| *(banco de rendimiento)* | entorno | Sin cambiar el juego: `G3D_BENCH=informe.txt` mide `G3D_BENCH_FRAMES` fotogramas (1200 por omisión) tras `G3D_BENCH_WARMUP` (180) y escribe fps medio y 1 % bajo; tiempo de fotograma, CPU 3D y GPU (media, p50, p95, p99, máx.); llamadas de dibujo, triángulos, cada etapa de CPU del renderizador y cada pase de GPU (Vulkan, por consultas de tiempo). `G3D_BENCH_EXIT=1` cierra el programa al acabar. Al final, los 5 fotogramas más lentos de CPU (con las etapas de 1 ms o más y, en Vulkan, los programas y pipelines creados en ese fotograma) y los 5 más lentos de GPU (con sus 5 pases más caros): lo que fue cada tirón. `tools/bench_compare.py antes.txt despues.txt` compara dos informes, ordenado por lo que más cambia. `G3D_HITCH=ms` escribe en stderr cada fotograma que pase de esos ms con el mismo desglose (y en Vulkan el tiempo de GPU de los últimos fotogramas leídos). |
| `G3D_SET_SMAA` | `I`→I | Antialias SMAA on/off. |
| `G3D_SET_TAA` | `I`→I | Antialias temporal on/off (requiere HDR). Desplaza la cámara una fracción de píxel por fotograma y acumula; quita dientes y parpadeo de detalles finos. Lo que se mueve por su cuenta (entidades, piezas animadas, personajes con piel por GPU) lleva su propio vector de movimiento. Variable de entorno `G3D_TAA=0/1` lo fuerza; `G3D_TAA_VEL=0` quita los vectores por objeto (para comparar). |
| `G3D_TAA_BLEND` | `F`→I | Peso del fotograma nuevo (0.02–1, por defecto 0.1): menos = más estable, más = responde antes. |
| `G3D_TAA_RESET` | (—)→I | Olvida el historial del TAA: llamarlo en cortes de cámara o cambios de escena. |
| `G3D_SET_FSR3` | (on I, scale F, sharpness F)→I | Reescalado temporal AMD FSR 3.1 (MIT, todas las GPU): dibuja a `scale` de la resolución (0.5 rendimiento, 0.59 equilibrado, 0.67 calidad, 1.0 solo antialias) y reconstruye a resolución completa con vectores de movimiento por objeto. Sustituye al TAA, al SMAA y a FSR1 mientras está activo. `sharpness` 0..1 = afilado RCAS (0 = sin afilado). Necesita HDR y cómputo (GL 4.3 / Vulkan). `G3D_TAA_RESET` también reinicia su historial. Variables de entorno: `G3D_FSR3=1`, `G3D_FSR3_SCALE`. |
| `G3D_SET_DLSS` | (on I, calidad I)→I | NVIDIA DLSS (reescalado temporal por IA): `calidad` 0 = DLAA (resolución nativa, solo antialias), 1 = calidad (67 %), 2 = equilibrado (58 %), 3 = rendimiento (50 %), 4 = ultra rendimiento (33 %). Sustituye al TAA y a FSR. Necesita Vulkan, GPU NVIDIA RTX y el complemento `libg3d_dlss.so` junto al módulo (se compila aparte solo si está el SDK de NVIDIA en `vendor/dlss_sdk`, ver `dlss/dlss.cmake`; el SDK tiene licencia propia y no va en el repositorio). Si no lo hay, pone FSR 3.1 con una escala parecida. Devuelve 1 = DLSS, 2 = FSR 3.1 en su lugar, 0 = apagado. RTX 2070 SUPER, 1080p: ~2,5 ms (modelo transformer) o ~1,4 ms (ligero). |
| `G3D_SET_DLSS_MODEL` | `I`→I | Red de DLSS: 0 = la que elige NVIDIA (transformer en calidad/DLAA), 1 = ligera (CNN, ~la mitad de coste en RTX 20/30), 2 = transformer (más nítida). |
| `G3D_SET_FSR` | `IFF`→I | FSR 1 `(on, escala_de_render, nitidez)` — reescalado espacial (escala < 1 = renderiza a menos y sube). |
| `G3D_SET_FSR_HEIGHT` | `IIF`→I | Configura FSR por altura de render. |
| `G3D_SET_LOD` | `F`→I | Distancia base de LOD. La malla simplificada se genera sola: el follaje (textura con recortes y muchas hojas sueltas) se **poda** (se quita una parte de las hojas y las que quedan crecen, así la copa y su sombra siguen moteadas); lo sólido se simplifica agrupando vértices. |
| `G3D_SET_SHADOW_LOD` | `F`→I | Distancia desde la que las **sombras** usan la malla simplificada (0 = la misma que la cámara). La sombra pierde el detalle fino de todas formas: en vegetación densa es casi todo el coste del mapa de sombras (en el demo del río, 8 m bajó la cascada cercana de 2,6 a 0,9 ms). |
| `G3D_SET_LOD_SCREEN` | `F`→I | LOD por tamaño en pantalla: cada instancia pasa a su malla simplificada cuando ocupa menos de esa fracción de la altura de la pantalla (0 = apagado; 0.1 va bien). Lo pequeño baja de detalle antes que lo grande. `G3D_SET_LOD` sigue siendo el tope; la distancia propia de un grupo (`G3D_INSTANCES_SET_LOD`) manda sobre esto. También elige el LOD de las sombras. |
| `G3D_SET_IMPOSTOR_SCREEN` | `F`→I | Impostores: cuando un modelo instanciado ocupa menos de esa fracción de la altura de la pantalla, cada instancia se dibuja como un solo cuadrado que muestra el modelo horneado desde 8 lados (color y normales, así recibe el mismo sol, sombra, translucidez y niebla). 0 = apagado; 0.04 va bien. El paso desde la malla se funde sin saltos. Se hornea solo, una vez por modelo. Solo en el camino de instancias por GPU (Vulkan, GL 4.3). Un bosque de 100.000 árboles: 76 → 16 ms por fotograma. |
| `G3D_SET_CULLING` | `I`→I | Frustum culling on/off. |
| `G3D_SET_BACKFACE_CULL` | `I`→I | Descarte de caras traseras on/off. |
| `G3D_SET_UNDERWATER` | `IFFFF`→I | Efecto submarino `(on, r, g, b, densidad)`. |
| `G3D_RENDER_WIDTH` | (—)→I | Ancho del render actual. |
| `G3D_RENDER_HEIGHT` | (—)→I | Alto del render actual. |

### 6.9 Cielo

| Función | Firma | Descripción |
|---|---|---|
| `G3D_SKY_SET_GRADIENT` | `FFFFFF`→I | Gradiente `(cénit rgb, horizonte rgb)`. |
| `G3D_SET_ATMOSPHERE` | `I`→I | **Cielo físico** `(on)`: Rayleigh + Mie + ozono sobre una Tierra curva, con dispersión múltiple (Hillaire 2020, el modelo de los grandes motores). El color del cielo sigue al sol (la luz direccional de la escena): azul a mediodía, dorado y violeta al atardecer, oscuro de noche. Sustituye al gradiente y alimenta también el IBL, `G3D_SET_FOG_SKY` y la luz de las nubes. Y la **perspectiva aérea**: lo lejano toma el color del aire que hay entre él y la cámara, y las montañas del fondo se azulan y pierden contraste; el mar, los lagos y el agua simulada también, en su propio shader (6 pasos por píxel, solo mientras está activa). GL y Vulkan; la perspectiva aérea necesita HDR. |
| `G3D_ATMOSPHERE_PARAMS` | `FFF`→I | `(bruma, distancia, brillo)`: bruma = aerosoles x (1 día claro, 3-6 verano con calima, 10+ contaminación); distancia = x de las distancias para el aire (1 = una unidad es un metro; súbela en mundos más pequeños que la realidad para que la bruma se acerque); brillo = x del cielo (1 = el rango habitual con un sol de intensidad ~2). |
| `G3D_SKY_SET_CLOUDS` | `FF`→I | Nubes `(cobertura 0..1, velocidad del viento)`: una capa de nubes volumétricas de verdad entre 1,5 y 4 km sobre una Tierra curva, que da sombra al suelo. Sin HDR (o con cielo panorámico) son las nubes baratas pintadas en la cúpula. |
| `G3D_SKY_SET_LOW_CLOUDS` | `FFFF`→I | La capa volumétrica a tu altura `(cobertura 0..1, altura de la base, grosor, viento)`: se puede atravesar; sustituye a la de `G3D_SKY_SET_CLOUDS`. Necesita HDR. |
| `G3D_SKY_SET_CLOUD_TYPE` | `FF`→I | Forma de las nubes volumétricas `(tipo, densidad)`: tipo 0 = capas planas (estratos), 0.5 = cúmulos (por omisión), 1 = torres de tormenta (cumulonimbos); densidad 1 = normal, más = más oscuras y macizas. |
| `G3D_SKY_SET_TEXTURE` | `I`→I | Usa una textura panorámica como cielo. |
| `G3D_SKY_ENABLE` | `I`→I | Activa/desactiva el cielo. |

### 6.10 Agua (superficie y océano)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_WATER_CREATE` | `FFI`→I | Crea una superficie de agua `(nivel, tamaño, resolución)`. |
| `G3D_WATER_SET_CURL` | `F` | Rompiente con rulo y masa de agua donde cae (`amount` > 0 lo activa, 0 lo apaga). Necesita rompiente activa (`G3D_WATER_SET_SURF` y `G3D_WATER_SET_SURF_WAVE`). |
| `G3D_WATER_SURF_HEIGHT` | `FF`→F | Altura de la rompiente de playa sobre el nivel del mar en `(x, z)`, en este instante (la misma ola que se dibuja, sin el labio). |
| `G3D_WATER_DESTROY` | ``→I | Elimina toda el agua, incluido el campo calculado sobre el terreno. Después, `G3D_WATER_CREATE` la crea desde cero sobre el terreno actual. |
| `G3D_WATER_SET_WAVES` | `FFF`→I | Parámetros de olas `(amplitud, frecuencia, velocidad)`. |
| `G3D_WATER_SET_COLOR` | `FFFFFF`→I | Color del agua (poco/mucho fondo). |
| `G3D_WATER_SET_ENABLED` | `I`→I | Activa/desactiva el agua. |
| `G3D_WATER_SET_TEXTURE` | `I`→I | Textura del agua. |
| `G3D_WATER_SET_REFLECTION` | `IF`→I | Reflexión planar `(on, intensidad)`. |
| `G3D_WATER_SET_REFLECTION_FLIP` | `I`→I | Invierte la reflexión. |
| `G3D_WATER_SET_SSR` | `IF`→I | Reflexiones en espacio de pantalla `(on, intensidad)`. |
| `G3D_WATER_SET_OCEAN` | `FFF`→I | Modo océano `(dir_x, dir_z, amplitud_marejada)` — marejada + rompiente (0 = off). |
| `G3D_WATER_SET_TESSELLATION` | `I`→I | Teselación de la malla de agua. |
| `G3D_WATER_RIPPLE` | `FFF`→I | Genera una onda en `(x, z, fuerza)`. |
| `G3D_WATER_SPLASH` | `FFFF`→I | Salpicadura `(x, y, z, fuerza)`. |

#### Estilos de agua (mar, lagos, ríos, zonas)

Hasta 8 aspectos de agua a la vez. El estilo 0 es el de siempre (`G3D_WATER_SET_COLOR` y compañía). Cada píxel mezcla los estilos de las zonas que lo cubren; donde no hay zona, usa el de su clase:
- **mar**: el agua abierta a nivel del mar;
- **lago**: el agua de interior quieta;
- **río**: el agua de interior que corre, que entra fundida según la velocidad de la corriente, así un mismo cauce pasa de remanso a rápido solo.

Con un solo estilo en uso no cuesta nada.

| Función | Firma | Descripción |
|---|---|---|
| `G3D_WATER_STYLE_CREATE` | ``→I | Nuevo estilo (copia del 0). Devuelve su número (1-7) o -1 si no quedan. |
| `G3D_WATER_STYLE_DESTROY` | `I`→I | Lo borra; sus clases vuelven al 0 y sus zonas desaparecen. |
| `G3D_WATER_STYLE_SET_COLOR` | `IFFFFFFF`→I | `(estilo, absorción r,g,b, color dispersado r,g,b, rugosidad)`. La absorción es por metro: rojo alto y azul bajo = agua clara; los tres altos = agua turbia. |
| `G3D_WATER_STYLE_SET_FOAM` | `IF`→I | Cantidad de espuma (orilla, crestas, aguas bravas); 0.55 por defecto. |
| `G3D_WATER_STYLE_SET_RIPPLES` | `IFF`→I | `(estilo, fuerza, escala)` de las ondas pequeñas; 1, 1 por defecto. Escala > 1 = ondas más grandes. |
| `G3D_WATER_STYLE_SET_TEXTURE` | `ISS`→I | Texturas propias `(estilo, "normales.png", "espuma.png")`: un mapa de normales que se repita (u = X, v = Z; su inclinación se normaliza, la fuerza la da `SET_RIPPLES`) y/o un patrón de espuma en grises (lo blanco espuma antes). `""` deja la generada. |
| `G3D_WATER_SET_STYLES` | `III`→I | Estilo del mar, de los lagos y de los ríos. |
| `G3D_WATER_STYLE_ZONE` | `IFFFF`→I | Zona circular `(estilo, x, z, radio, borde_suave)`. Las zonas se pintan en orden, las últimas encima. |
| `G3D_WATER_STYLE_ZONE_RECT` | `IFFFFF`→I | Zona rectangular `(estilo, x0, z0, x1, z1, borde_suave)`. |
| `G3D_WATER_STYLE_CLEAR_ZONES` | ``→I | Borra todas las zonas. |

```
rio  = G3D_WATER_STYLE_CREATE();
lago = G3D_WATER_STYLE_CREATE();
G3D_WATER_STYLE_SET_COLOR(rio, 0.55, 0.15, 0.28, 0.025, 0.055, 0.040, 0.05);   // río de bosque
G3D_WATER_STYLE_SET_COLOR(lago, 0.70, 0.22, 0.30, 0.012, 0.035, 0.030, 0.03);
G3D_WATER_STYLE_SET_RIPPLES(lago, 0.45, 1.6);                                  // lago en calma
G3D_WATER_SET_STYLES(0, lago, rio);                                            // mar, lagos, ríos
barro = G3D_WATER_STYLE_CREATE();
G3D_WATER_STYLE_SET_COLOR(barro, 2.2, 2.0, 1.9, 0.30, 0.21, 0.10, 0.08);
G3D_WATER_STYLE_ZONE(barro, 30, 0, 9, 4);                                      // charca embarrada
```

### 6.11 Ríos y cascadas (flow)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_FLOW_ADD` | `FFFFFFFFF`→I | Cinta de agua `(top x,y,z, bottom x,y,z, ancho, velocidad, tiling)` — vertical = cascada, inclinada = río. |
| `G3D_FLOW_ADD_RIVER` | `IFFFFFFFF`→I | Río sobre terreno `(terrain_mesh, x0, z0, x1, z1, ancho, desfase_y, velocidad, tiling)`. |
| `G3D_FLOW_SET_TEXTURE` | `I`→I | Textura del flujo. |
| `G3D_FLOW_SET_COLOR` | `FFF`→I | Color del flujo. |
| `G3D_FLOW_SET_CLIP` | `F`→I | Plano de recorte. |
| `G3D_FLOW_CLEAR` | (—)→I | Borra todos los flujos. |

### 6.12 Fuego y partículas

| Función | Firma | Descripción |
|---|---|---|
| `G3D_FIRE_ADD` | `FFFF`→I | Añade una llama en `(x, y, z, tamaño)` con luz cálida. |
| `G3D_FIRE_CLEAR` | (—)→I | Borra todos los fuegos. |
| `G3D_PARTICLES_CREATE` | `FFFFFFFFFFFFFI`→I | Emisor: `(x, y, z, ext_x, ext_y, ext_z, vel_x, vel_y, vel_z, dispersión, gravedad, tamaño, vida, nº)`. |
| `G3D_PARTICLES_SET_COLOR` | `IFFF`→I | Color de las partículas. |
| `G3D_PARTICLES_SET_FLOOR` | `IF`→I | Altura del suelo (rebote/parada). |
| `G3D_PARTICLES_CLEAR` | (—)→I | Borra todos los emisores. |

### 6.13 Espejos

| Función | Firma | Descripción |
|---|---|---|
| `G3D_MIRROR_CREATE` | `FFFFFFFF`→I | Espejo plano `(px, py, pz, normal_x, normal_y, normal_z, ancho, alto)`. |
| `G3D_MIRROR_SET_FLIP` | `II`→I | Invierte la reflexión del espejo. |
| `G3D_MIRROR_SET_TINT` | `IFFF`→I | Tinte del espejo. |
| `G3D_MIRROR_SET_DISTANCE` | `F`→I | Distancia máxima de reflexión. |
| `G3D_MIRROR_CLEAR` | (—)→I | Borra los espejos. |

### 6.14 Colisión simple y raycast (`libmod_3d_collide.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_ENTITY_SET_COLLIDER` | `II`→I | Marca la entidad como sólida (aporta su AABB a la colisión). |
| `G3D_COLLIDE_MOVE` | `FFFFFFF`→I | Mueve un cilindro con *collide‑and‑slide* contra las cajas; resultado en `G3D_COLLIDE_X/Z`. |
| `G3D_COLLIDE_X` | (—)→F | X resultante del último `COLLIDE_MOVE`. |
| `G3D_COLLIDE_Z` | (—)→F | Z resultante del último `COLLIDE_MOVE`. |
| `G3D_COLLIDE_FLOOR` | `FFFF`→F | Altura del suelo bajo un punto (vs cajas). |
| `G3D_RAYCAST` | `FFFFFFPPP`→I | Lanza un rayo `(origen, dir, ...)`; hit por referencia y `G3D_RAY_*`. |
| `G3D_RAY_HIT_X/Y/Z` | (—)→F | Punto de impacto del último raycast. |
| `G3D_RAY_ENTITY` | (—)→I | Entidad impactada por el último raycast. |

### 6.15 Character controller y física cinemática (`libmod_3d_physics.c` / Jolt)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_CHAR_CREATE` | `FFFFF`→I | Crea un *character controller* de cápsula `(x, y, z, radio, altura)`. |
| `G3D_CHAR_DESTROY` | `I`→I | Destruye el controller. |
| `G3D_CHAR_MOVE` | `IFF`→I | Fija la intención de movimiento horizontal `(vx, vz)`. |
| `G3D_CHAR_JUMP` | `IF`→I | Salta con impulso dado. |
| `G3D_CHAR_UPDATE` | `IF`→I | Integra la física `dt` (gravedad, deslizamiento, escalones). |
| `G3D_CHAR_SET_POSITION` | `IFFF`→I | Teletransporta el controller. |
| `G3D_CHAR_SET_TUNING` | `IFF`→I | Ajuste `(altura de escalón, pendiente máx en grados)`. |
| `G3D_CHAR_X/Y/Z` | `I`→F | Posición actual del controller. |
| `G3D_CHAR_GROUNDED` | `I`→I | 1 si está en el suelo. |
| `G3D_PHYSICS_SET_GRAVITY` | `F`→I | Gravedad global. |
| `G3D_COLLIDER_ADD_BOX` | `FFFFFF`→I | Añade una caja AABB estática `(min, max)`. |
| `G3D_COLLIDER_ADD_MESH` | `IIFFFF`→I | Añade una submalla como colisión de malla estática `(model, submesh, x, y, z, escala)`. |
| `G3D_COLLIDER_CLEAR` | (—)→I | Borra todos los colliders. |

### 6.16 Rigid bodies (Jolt)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_RIGIDBODY_CREATE` | `FFFFFFF`→I | Crea un cuerpo rígido tipo caja `(pos, semiejes, masa)`. |
| `G3D_RIGIDBODY_CREATE_SPHERE` | `FFFFF`→I | Cuerpo esfera `(pos, radio, masa)`. |
| `G3D_RIGIDBODY_CREATE_CAPSULE` | `FFFFFF`→I | Cuerpo cápsula. |
| `G3D_RIGIDBODY_CREATE_CYLINDER` | `FFFFFF`→I | Cuerpo cilindro. |
| `G3D_RIGIDBODY_CREATE_CONVEX` | `FFFIIFF`→I | Cuerpo convexo desde geometría. |
| `G3D_RIGIDBODY_SET_CCD` | `II`→I | Activa *continuous collision detection*. |
| `G3D_RIGIDBODY_DESTROY` | `I`→I | Destruye el cuerpo. |
| `G3D_RIGIDBODY_CLEAR` | (—)→I | Borra todos los cuerpos. |
| `G3D_RIGIDBODY_STEP` | `F`→I | Avanza la simulación `dt`. |
| `G3D_RIGIDBODY_APPLY_IMPULSE` | `IFFF`→I | Aplica un impulso. |
| `G3D_RIGIDBODY_SET_VELOCITY` | `IFFF`→I | Fija la velocidad lineal. |
| `G3D_RIGIDBODY_SET_ANGULAR_VELOCITY` | `IFFF`→I | Fija la velocidad angular. |
| `G3D_RIGIDBODY_SET_BOUNCE` | `IFF`→I | Rebote/fricción. |
| `G3D_RIGIDBODY_X/Y/Z` | `I`→F | Posición del cuerpo. |
| `G3D_RIGIDBODY_ANGLE_X/Y/Z` | `I`→F | Ángulos del cuerpo. |
| `G3D_RIGIDBODY_RENDER_X/Y/Z` | `I`→F | Posición interpolada para render. |
| `G3D_RIGIDBODY_GROUNDED` | `I`→I | 1 si está apoyado. |
| `G3D_RIGIDBODY_SET_MODEL_OFFSET` | `IFFF`→I | Desfase visual del modelo respecto al cuerpo. |
| `G3D_PHYSICS_BODY_CREATE` | `IIFF`→I | (API antigua) crea cuerpo asociado a entidad `(entity, shape, masa, radio)`. |
| `G3D_PHYSICS_BODY_SET_VELOCITY` | `IFFF`→I | (API antigua) velocidad del cuerpo. |
| `G3D_PHYSICS_STEP` | `F`→I | (API antigua) paso de simulación. |

### 6.17 Vehículos

| Función | Firma | Descripción |
|---|---|---|
| `G3D_VEHICLE_CREATE` | `FFFF`→I | Crea un vehículo `(x, y, z, rumbo)`. |
| `G3D_VEHICLE_DESTROY` | `I`→I | Destruye el vehículo. |
| `G3D_VEHICLE_UPDATE` | `IFFFF`→I | Actualiza `(vehículo, dt, acelerador, giro, freno)`. |
| `G3D_VEHICLE_SET_GEOMETRY` | `IFFF`→I | Dimensiones del chasis. |
| `G3D_VEHICLE_SET_TUNING` | `IFFFFF`→I | Ajuste `(vehículo, motor, vel_máx, giro_máx_grados, freno, resistencia)`. |
| `G3D_VEHICLE_X/Y/Z` | `I`→F | Posición del vehículo. |
| `G3D_VEHICLE_YAW/PITCH/ROLL` | `I`→F | Orientación del vehículo. |
| `G3D_VEHICLE_SPEED` | `I`→F | Velocidad actual. |

### 6.18 Instancing y *scatter* (`libmod_3d_instance.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_INSTANCES_CREATE` | `II`→I | Crea un grupo de instancias `(scene, model)`. |
| `G3D_INSTANCES_CREATE_SKINNED` | `III`→I | Grupo de instancias con animación (skinned). |
| `G3D_INSTANCES_ADD` | `IFFFFF`→I | Añade una instancia `(pos, rot, escala…)`. |
| `G3D_INSTANCES_SET` | `IIFFFFF`→I | Modifica la instancia `i`. |
| `G3D_INSTANCES_SET_WIND` | `IF`→I | Cuánto se mueve el grupo con el viento (0 = una roca, 0,4 = un árbol). Por niveles: el tronco se dobla con el cuadrado de la altura, las rachas recorren el bosque, las ramas se mueven más cuanto más lejos del tronco y las hojas (grupos con recorte alfa) tiemblan; la sombra se mueve con él. Unos pocos senos por vértice. |
| `G3D_INSTANCES_SET_ALPHA_CUT` | `II`→I | *Alpha cutoff* (follaje). |
| `G3D_INSTANCES_SET_DISTANCE` | `IF`→I | Distancia de culling/LOD del grupo. |
| `G3D_INSTANCES_SET_SHADOW` | `IF`→I | Hasta qué distancia de la cámara proyecta sombra el grupo: 0 = nunca (la hierba: en el mapa de sombras costaba más que dibujarla), < 0 = hasta donde se dibuja (por defecto). Sigue recibiendo sombras. Además, en cada cascada se descartan solas las instancias de menos de ~2 texels. |
| `G3D_INSTANCES_CLEAR` | `I`→I | Vacía el grupo. |
| `G3D_INSTANCES_COUNT` | `I`→I | Nº de instancias. |
| `G3D_SCATTER_MODEL` | `IIIFFFFI`→I | Esparce un modelo `(model, terrain, nº, área, altura_objetivo, var_escala, viento, semilla)`. |
| `G3D_SCATTER_MESH` | `IIIIFFFFI`→I | Esparce una malla `(mesh, textura, terrain, nº, área, escala_mín, escala_máx, viento, semilla)`. |

### 6.19 Mundos grandes: rebase y streaming

| Función | Firma | Descripción |
|---|---|---|
| `G3D_WORLD_REBASE` | `FFF`→I | Reancla el origen del mundo (precisión en mundos enormes). |
| `G3D_STREAM_INIT` | `FI`→I | Inicializa el streaming `(tamaño de tile, radio)`. |
| `G3D_STREAM_UPDATE` | `FF`→I | Actualiza con la posición de cámara `(x, z)`; calcula tiles que entran/salen. |
| `G3D_STREAM_LOAD_COUNT` | (—)→I | Nº de tiles que acaban de entrar (a poblar). |
| `G3D_STREAM_LOAD_X/Z` | `I`→I | Coord del i‑ésimo tile a cargar. |
| `G3D_STREAM_UNLOAD_COUNT` | (—)→I | Nº de tiles que salieron (a liberar). |
| `G3D_STREAM_UNLOAD_X/Z` | `I`→I | Coord del i‑ésimo tile a descargar. |
| `G3D_STREAM_LOADED_COUNT` | (—)→I | Nº de tiles cargados actualmente. |

### 6.20 Generación procedural de terreno (`libmod_3d_worldgen.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_WORLDGEN_SET` | `IFFF`→I | Configura el generador `(semilla, amplitud, frecuencia, nivel_del_mar)`. |
| `G3D_WORLDGEN_HEIGHT` | `FF`→F | Altura procedural en `(x, z)`. |
| `G3D_WORLDGEN_TILE` | `IIIFIFFI`→I | Malla de un tile `(scene, tile_x, tile_z, tamaño, resolución, origen_x, origen_z, textura)`. |
| `G3D_WORLDGEN_TILE_FREE` | `I`→I | Libera una malla de tile. |
| `G3D_WORLDGEN_SET_WATER_DEPTH` | `F`→I | Cuánto se hunde el fondo del océano (1 = def, >1 = más profundo). |
| `G3D_WORLDGEN_SET_BIOME_TEXTURES` | `IIIIF`→I | Texturas por bioma `(arena, hierba, roca, nieve, escala)`. |

### 6.21 Escenas `.scene` y consultas de mundo (`libmod_3d_scenefile.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_SCENE_LOAD` | `S`→I | Carga un mapa declarativo `.scene` (terreno, cielo, luces, vegetación, modelos, prefabs). |
| `G3D_SCENE_TERRAIN_HEIGHT` | `FF`→F | Altura del terreno de la escena en `(x, z)`. |
| `G3D_SCENE_WATER_LEVEL` | (—)→F | Nivel del agua de la escena. |
| `G3D_SCENE_HAS_SPAWN` | (—)→I | 1 si la escena define punto de aparición. |
| `G3D_SCENE_SPAWN_X/Y/Z` | (—)→F | Punto de aparición del jugador. |
| `G3D_SCENE_PLAYER_RADIUS` | (—)→F | Radio sugerido del jugador. |
| `G3D_SCENE_PLAYER_HEIGHT` | (—)→F | Altura sugerida del jugador. |
| `G3D_SCENE_PLAYER_CLIMB` | (—)→F | Altura de escalón sugerida. |

### 6.22 Terreno vóxel (`libmod_3d_voxterrain.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_VOXTERRAIN_FLOOR` | `FFF`→F | Altura de la superficie vóxel bajo `(x, y, z)`. |
| `G3D_VOXTERRAIN_SOLID` | `FFF`→I | 1 si la celda `(x,y,z)` es sólida. |
| `G3D_VOXTERRAIN_BLOCKED` | `FFFFF`→I | 1 si un movimiento choca con vóxel sólido. |
| `G3D_VOXTERRAIN_WORLDSIZE` | (—)→F | Tamaño del mundo vóxel. |
| `G3D_VOXTERRAIN_WALK` | `FFFFFFFF`→I | *Move‑and‑slide* contra la superficie vóxel; resultado en `WALKX/Y/Z`. |
| `G3D_VOXTERRAIN_WALKX/Y/Z` | (—)→F | Posición resultante del último `WALK`. |

### 6.23 Picking (`libmod_3d_pick.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_PICK_TERRAIN` | `IFFFFI`→I | Rayo pantalla→terreno `(cámara, píxel_x, píxel_y, ancho, alto, terrain)`; hit en `PICK_X/Y/Z`. |
| `G3D_PICK_X/Y/Z` | (—)→F | Punto del terreno bajo el cursor. |

### 6.24 Primitivas y edición de terreno (`libmod_3d_primitives.c` / `terrain.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_PRIMITIVE_CUBE` | (—)→I | Crea una malla de cubo. |
| `G3D_PRIMITIVE_SPHERE` | `I`→I | Crea una esfera (subdivisiones). |
| `G3D_PRIMITIVE_PLANE` | (—)→I | Crea un plano. |
| `G3D_PRIMITIVE_TERRAIN` | `IFFFI`→I | Terreno heightmap `(grid, tamaño_mundo, altura, tiling, semilla)`. |
| `G3D_PRIMITIVE_CLIFFS` | `IFFFIFF`→I | Acantilados `(grid, tamaño_mundo, altura, tiling, semilla, pendiente, suelo_agua)`. |
| `G3D_PRIMITIVE_MOUNTAIN` | `IFFFIF`→I | Montaña `(grid, tamaño_mundo, pico, tiling, semilla, canal)`. |
| `G3D_TERRAIN_GET_HEIGHT` | `IFF`→F | Altura del terreno en `(x, z)`. |
| `G3D_TERRAIN_RAISE` | `IFFFF`→I | Pincel subir/bajar `(mesh, wx, wz, radio, fuerza)`. |
| `G3D_TERRAIN_SMOOTH` | `IFFFF`→I | Pincel suavizar `(mesh, wx, wz, radio, cantidad)`. |
| `G3D_TERRAIN_FLATTEN` | `IFFFFF`→I | Pincel aplanar `(mesh, wx, wz, radio, altura_objetivo, cantidad)`. |

### 6.25 Pintura de terreno (`libmod_3d_paint.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_PAINT_CREATE` | `II`→I | Crea un lienzo de pintura para un terreno. |
| `G3D_PAINT_FILL` | `IIF`→I | Rellena con una textura base. |
| `G3D_TERRAIN_PAINT` | `IIIFFFFF`→I | Pinta `(terrain, lienzo, textura, tiling_textura, wx, wz, radio, opacidad)`. |
| `G3D_PAINT_GET_TEXTURE` | `I`→I | Textura horneada resultante. |
| `G3D_PAINT_SAVE` | `IS`→I | Guarda el lienzo a fichero. |

### 6.26 Prefabs (`libmod_3d_prefab.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_PREFAB_CREATE` | `S`→I | Crea un prefab con nombre. |
| `G3D_PREFAB_ADD_BOX` | `IFFFFFFFFFFFFI`→I | Pieza caja `(prefab, px,py,pz, sx,sy,sz, rx,ry,rz, r,g,b, collider)`. |
| `G3D_PREFAB_PIECE_TEXTURE` | `IS`→I | Textura de la última pieza. |
| `G3D_PREFAB_SAVE` | `IS`→I | Guarda el prefab a fichero de texto. |
| `G3D_PREFAB_LOAD` | `S`→I | Carga un prefab de fichero. |
| `G3D_PREFAB_INSTANTIATE` | `IIFFFF`→I | Instancia el prefab en `(scene, x, y, z, yaw)`. |
| `G3D_PREFAB_COUNT` | `I`→I | Nº de piezas del prefab. |

### 6.27 Tela (`libmod_3d_cloth.c`)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_CLOTH_CREATE` | `FFIIFFF`→I | Crea una tela `(ancho, alto, nx, ny, px, py, pz)`. |
| `G3D_CLOTH_PIN` | `II`→I | Ancla un punto de la rejilla. |
| `G3D_CLOTH_SET_WIND` | `IFFFF`→I | Viento sobre la tela. |
| `G3D_CLOTH_SET_COLLIDER` | `IFFFF`→I | Esfera que empuja la tela `(x, y, z, radio)`. |
| `G3D_CLOTH_CLEAR_COLLIDER` | `I`→I | Quita el collider. |
| `G3D_CLOTH_SET_TEXTURE` | `II`→I | Textura de la tela. |
| `G3D_CLOTH_UPDATE` | `IF`→I | Integra la simulación `dt`. |

### 6.28 Ratón (captura relativa)

| Función | Firma | Descripción |
|---|---|---|
| `G3D_MOUSE_CAPTURE` | `I`→I | Captura/libera el ratón (modo relativo para mirar). |
| `G3D_MOUSE_UPDATE` | (—)→I | Lee el delta del ratón este frame. |
| `G3D_MOUSE_DX` | (—)→I | Delta X desde el último `UPDATE`. |
| `G3D_MOUSE_DY` | (—)→I | Delta Y desde el último `UPDATE`. |

### 6.29 Calcas (`libmod_3d_decal.c`)

Marcas sobre lo ya dibujado (huellas de ruedas, pisadas, manchas): un anillo de 4096 calcas que se dibuja en
**una sola llamada**, con mezcla multiplicativa (oscurece o tiñe el suelo), desvanecido en la GPU y niebla.

| Función | Firma | Descripción |
|---|---|---|
| `G3D_DECAL_ADD` | `FFFFFFFFFFFF`→I | `(x, y, z, pitch, yaw, ancho, largo, r, g, b, alfa, vida)`; ángulos en grados, `vida` en segundos (0 = para siempre). La mitad final de su vida se desvanece. Al llenarse el anillo pisa la más vieja. |
| `G3D_DECAL_CLEAR` | (—)→I | Quita todas. |
| `G3D_DECAL_COUNT` | (—)→I | Calcas visibles ahora. |

### 6.30 Navegación de la IA (`libmod_3d_nav.cpp`, Recast/Detour)

Malla de navegación por baldosas construida **sola a partir del mundo de colisión**: el relieve de la escena
(`G3D_SET_TERRAIN_COLLIDER` / `.scene`), los cuerpos estáticos de Jolt (`G3D_COLLIDER_ADD_MESH/MODEL`,
carreteras) y las cajas de `G3D_COLLIDER_ADD_BOX`. Lo que es suelo para la física es suelo para la IA.
La construcción reparte las baldosas entre los hilos de la CPU (el mapa de GTA3 entero, 1,4 millones de
triángulos: 0,7 s); se puede guardar y cargar ya hecha (el mismo mapa: 13 ms).

| Función | Firma | Descripción |
|---|---|---|
| `G3D_NAV_BUILD` | `FFFFF`→I | `(radio, altura, escalón, pendiente_grados, celda)` del agente tipo; `celda` 0 = radio/2. Devuelve los polígonos (‑1 si no hay geometría). Borra los agentes. |
| `G3D_NAV_SET_SOURCES` | `I`→I | Qué geometría usa: suma de 1 relieve, 2 Jolt estático, 4 cajas (por omisión 7). |
| `G3D_NAV_REBUILD_AREA` | `FFFF`→I | Rehace solo las baldosas del rectángulo `(minx, minz, maxx, maxz)` con la geometría de ahora (una puerta, un puente que cae). |
| `G3D_NAV_SAVE` / `G3D_NAV_LOAD` | `S`→I | Guarda/carga la malla (para no construirla al jugar, p. ej. en consolas). |
| `G3D_NAV_CLEAR` / `G3D_NAV_READY` | (—)→I | Borra la malla / 1 si hay malla. |
| `G3D_NAV_PATH` | `FFFFFF`→I | Camino de `(sx,sy,sz)` a `(ex,ey,ez)`: número de puntos de giro (0 = no hay). |
| `G3D_NAV_PATH_X/Y/Z` | `I`→F | Punto `i` del último camino. |
| `G3D_NAV_PATH_PARTIAL` | (—)→I | 1 si el destino no se alcanza y el camino acaba en lo más cercano. |
| `G3D_NAV_NEAREST` | `FFF`→I | Punto de la malla más cercano (resultado en `G3D_NAV_POINT_X/Y/Z`). |
| `G3D_NAV_RANDOM` / `G3D_NAV_RANDOM_NEAR` | (—) / `FFFF`→I | Punto transitable al azar (en toda la malla / a menos de un radio). Para patrullas y deambular. |
| `G3D_NAV_RAYCAST` | `FFFFFF`→I | 1 si se puede ir en línea recta por el suelo; si no, el corte queda en `G3D_NAV_POINT_*`. |
| `G3D_NAV_POINT_X/Y/Z` | (—)→F | Resultado de `NEAREST`, `RANDOM*` y `RAYCAST`. |
| `G3D_NAV_AGENT_ADD` | `FFFFFF`→I | Agente `(x, y, z, radio, altura, velocidad)`; se coloca en la malla. Hasta 256. |
| `G3D_NAV_AGENT_TARGET` | `IFFF`→I | Destino: el agente va solo, esquivando a los demás y anticipando las curvas. |
| `G3D_NAV_AGENT_STOP` / `_REMOVE` | `I`→I | Parar / quitar. |
| `G3D_NAV_AGENT_TELEPORT` | `IFFF`→I | Mover al instante (conserva el destino). |
| `G3D_NAV_AGENT_SET_SPEED` | `IF`→I | Velocidad máxima. |
| `G3D_NAV_AGENT_X/Y/Z`, `_VX/VY/VZ` | `I`→F | Posición (ya sobre el suelo) y velocidad: para colocar el modelo y elegir su animación. |
| `G3D_NAV_AGENT_STATE` | `I`→I | 0 parado o sin camino, 1 yendo, 2 ha llegado, ‑1 no existe. |
| `G3D_NAV_UPDATE` | `F`→I | Avanza a todos los agentes `dt` segundos (una vez por fotograma). |
| `G3D_NAV_DEBUG` | `I`→I | Dibuja la malla (bordes oscuros = paredes y precipicios), los agentes y el último camino. |

```
g3d_set_terrain_collider(suelo);            // y/o g3d_collider_add_model(nivel, ...)
g3d_nav_build(0.5, 2.0, 0.4, 45.0, 0.0);    // una vez al cargar (o g3d_nav_load)
enemigo = g3d_nav_agent_add(x, y, z, 0.5, 2.0, 5.0);
LOOP
    g3d_nav_agent_target(enemigo, jugador_x, jugador_y, jugador_z);
    g3d_nav_update(1.0 / 60.0);
    g3d_entity_set_position(modelo, g3d_nav_agent_x(enemigo), g3d_nav_agent_y(enemigo), g3d_nav_agent_z(enemigo));
    FRAME;
END
```

### 6.31 Abolladuras: deformación real de la carrocería (`libmod_3d_entity.c`)

Hunde de verdad los vértices de las piezas de un modelo puesto con `G3D_MODEL_SPAWN` (coches que chocan, chapa
golpeada, un poste doblado). Cada pieza tocada recibe una **copia propia** de su malla: los demás objetos del mismo
modelo no cambian. Válido en GL y Vulkan (PC, web, PS5); no toca mallas con piel ni con animación de nodos.

- **Sin grietas ni costuras**: el hundimiento depende solo de la posición, así que los vértices duplicados de las
  costuras de UV y de las aristas vivas se mueven igual.
- **Normales correctas**: se giran con la inversa traspuesta del jacobiano de la deformación (no se promedian
  caras), así que las aristas vivas siguen vivas y el sombreado de la abolladura es exacto.
- **Chapa fina**: los triángulos grandes de la zona se subdividen (≈7 cm) antes de hundir. Sin esto, una chapa
  de pocos triángulos no se dobla y el tapizado de detrás, más fino, la atraviesa.
- La zona es un elipsoide algo alargado en la dirección del golpe: lo que hay detrás de la chapa se hunde casi
  lo mismo y no asoma. Los pliegues (`arrugas`) dependen solo de la posición sobre la chapa.
- Coste: unos 2–5 ms por coche y golpe (≈100 000 vértices), repartidos entre los hilos del sistema de tareas
  (antes, en un solo hilo, 4–13 ms): las piezas se subdividen a la vez y luego todos sus vértices se hunden en
  trozos de 4096. El resultado es idéntico con hilos y sin ellos (`test_dent`). A la GPU solo se suben los tramos
  que cambian. Con `G3D_ENTITY_DENT_PREPARE` al cargar, el primer golpe no tiene que crear las copias.
- Trazado de rayos (Vulkan): si el golpe solo mueve vértices, la estructura de la pieza (BLAS) se reajusta; si
  subdividió triángulos, se reconstruye, como mucho `G3D_RT_REBUILD_TRIS` triángulos por fotograma (40 000 por
  omisión) y las demás piezas usan la anterior un par de fotogramas. Reconstruir de golpe las ~40 piezas de un
  choque costaba 17 ms de GPU en ese fotograma.
- `G3D_DENT_LOG=1` en el entorno escribe el tiempo de cada golpe por fases (`=2`, además, cada pieza).

| Función | Firma | Descripción |
|---|---|---|
| `G3D_ENTITY_DENT` | `ISFFFFFFFFF`→I | `(raíz, piezas, x, y, z, dx, dy, dz, radio, hondura, arrugas)`: golpe en el punto `(x,y,z)` del mundo, hundiendo hacia `(dx,dy,dz)`; `radio` y `hondura` en metros (la hondura se limita a 0,6·radio); `arrugas` 0 = chapa lisa … 1 = muy arrugada. `piezas` filtra por el nombre del material como `G3D_ENTITY_SET_PART_EMISSIVE` (`""` todas; `"!rueda"` todas menos las que empiezan por *rueda*). Devuelve las piezas abolladas. |
| `G3D_ENTITY_DENT_LOCAL` | `ISFFFFFFFFF`→I | Lo mismo con el punto y la dirección en el espacio del propio modelo (+Z el morro de un coche, +Y arriba). Sirve aunque esté volcado, y una repetición puede volver a aplicar los golpes donde estén los objetos. |
| `G3D_ENTITY_DENT_PREPARE` | `IS`→I | Crea ya las copias de las piezas (al cargar): el primer golpe no da tirón. Devuelve cuántas. |
| `G3D_ENTITY_DENT_RESET` | `I`→I | Deja el modelo como nuevo (solo se restaura lo que se tocó; las copias siguen preparadas). |

```
// el coche del trafico i recibe un alcance por detras y el del jugador en el morro
G3D_ENTITY_DENT_LOCAL(coche[i], "!rueda", 0.0, 0.6, -2.25,  0.0, 0.1, 1.0,  1.1, 0.25, 0.45);
G3D_ENTITY_DENT_LOCAL(jugador,  "!rueda", 0.0, 0.55, 2.2,   0.0, 0.1, -1.0, 1.1, 0.25, 0.45);
```

### 6.32 Agua que se deforma: estelas, golpes y salpicaduras (`libmod_3d_water_wake.c`, `libmod_3d_fx.c`)

Un campo de olas de alta resolución (por omisión 192 m con celdas de 0,6 m) que **sigue a un punto** (la lancha del
jugador) y resuelve la ecuación de ondas en la CPU, en el hilo del render, una vez por fotograma y con el reloj de los
efectos (la cámara lenta de `G3D_SET_TIME_SCALE` también lo frena). Todo lo que flota empuja el agua: un casco hunde
una elipse, al avanzar levanta la ola de proa y deja la **estela en V**; lo que cae da un golpe (un salto, un delfín)
y las ondas se propagan, rebotan, se cruzan y se amortiguan. El agua del motor lo lee de una textura (unidad 9):

- la superficie **sube y baja de verdad**: con la estela activa el agua se dibuja sin teselación, con la rejilla fina
  de siempre y encima una malla propia de la zona (hasta 512 × 512) que encaja sin grietas con la de alrededor;
- las normales salen de las olas de la estela (reflejos y brillos se doblan con ella) y la **espuma** de donde rompen;
- `G3D_WATER_WAKE_HEIGHT` devuelve la altura en un punto: los barcos botan sobre la estela de otro.

Los bordes del cuadrado son una esponja (las olas no rebotan contra el borde) y el centro se mueve por celdas enteras:
lo que sale se pierde y lo que entra está en calma.

| Función | Firma | Descripción |
|---|---|---|
| `G3D_WATER_WAKE_ENABLE` | `FI`→I | `(lado_m, celdas)`: crea la zona (16…1024 celdas por lado); `celdas` 0 la apaga y libera. Devuelve 1 si quedó activa. |
| `G3D_WATER_WAKE_CENTER` | `FF`→I | `(x, z)`: el centro de la zona (llamarlo cada fotograma; conviene adelantarlo o atrasarlo para ver más estela). |
| `G3D_WATER_WAKE_PUSH` | `FFFFFFF`→I | `(x, z, dx, dz, eslora, manga, hondura)`: un casco en el agua **este fotograma** (llamarlo en cada uno mientras flote), avanzando hacia `(dx, dz)`. Una lancha: eslora 9, manga 2,2, hondura 0,25…0,7 según la velocidad. |
| `G3D_WATER_WAKE_IMPULSE` | `FFFF`→I | `(x, z, radio, fuerza)`: golpe; fuerza > 0 hunde el agua (algo que cae) y < 0 la levanta (algo que sale). |
| `G3D_WATER_WAKE_HEIGHT` | `FF`→F | Altura de las olas de la estela en `(x, z)` (0 fuera de la zona). |
| `G3D_WATER_WAKE_FOAM` | `FF`→F | Espuma de la estela en `(x, z)` (0…1). |
| `G3D_WATER_WAKE_SET_STYLE` | `FFF`→I | `(velocidad, amortiguación, espuma)`: velocidad de las olas en m/s (7,5), cuánto se amortiguan por segundo (0,3) y cuánta espuma dejan (1). |
| `G3D_ENTITY_SET_WAKE` | `IFFF`→I | `(entidad, eslora, manga, alto)`: **estela automática**. El motor mira cada fotograma dónde está la entidad y, si toca el agua, empuja él solo (proa, estela en V según su velocidad, golpe al caer y al salir). `alto` es cuánto del objeto puede estar bajo el agua y seguir contando. Eslora ≤ 0 la quita. Activa la zona sola si no lo estaba (160 m) y la centra en la cámara salvo que el juego llame a `G3D_WATER_WAKE_CENTER`. Hasta 128 entidades. |

Con `G3D_ENTITY_SET_WAKE` basta marcar una vez cada barco, boya o animal: no hace falta llamar a
`G3D_WATER_WAKE_PUSH` ni a `G3D_WATER_WAKE_IMPULSE` cada fotograma (siguen disponibles para casos a mano).

**Espuma de contacto**: donde el agua profunda toca un objeto (una pared, una roca, un casco, un pilar) aparece una
franja de espuma de unos 2 m que respira, como el agua que lame la roca. Sale de la profundidad de la escena, así que
funciona con cualquier malla sin configurar nada.

**Crestas del mar abierto**: la espuma de las olas (pliegue del espectro FFT y altura de la cresta) se calcula por
píxel y solo con las olas cortas, no con el mar de fondo: así no salen rombos del tamaño de la rejilla ni zonas
enteras blancas al pasar una ola larga.

**Salpicaduras**: `G3D_FX_EMIT` tiene el tipo **3 = agua** (además de 0 humo, 1 llama y 2 chispas). Con la paleta 0
son gotas que caen con la gravedad y el rozamiento del aire; con la paleta 1, bruma que flota y se frena. Se ordenan
con el humo (transparentes). `(tipo, paleta, x, y, z, vx, vy, vz, vida, tamaño0, tamaño1, alfa, estirado, rvx, rvy, rvz)`.

```
// cada fotograma: la zona sigue a la lancha y cada casco empuja el agua
G3D_WATER_WAKE_CENTER(x - sin(rumbo) * 35.0, z - cos(rumbo) * 35.0);
G3D_WATER_WAKE_PUSH(x, z, sin(rumbo), cos(rumbo), 9.0, 2.2, 0.25 + 0.45 * v / 52.0);
// (o, una sola vez al crearla: G3D_ENTITY_SET_WAKE(lancha, 9.0, 2.2, 1.2); y el motor hace el resto)
y = nivel + G3D_WATER_WAKE_HEIGHT(x, z);                   // flota sobre la estela de los demas
// al caer de un salto: el golpe en el agua y la salpicadura
G3D_WATER_WAKE_IMPULSE(x, z, 4.0, 1.2);
G3D_FX_EMIT(3, 0, x, y, z, vx, 8.0, vz, 1.2, 0.3, 0.8, 0.9, 0.3, 0.0, 0.0, 0.0);
```


### 6.33 Mapas: `.wld`, DIV2, Doom, Duke Nukem 3D, Quake, Half-Life y `.map` (`libmod_3d_wld*.c`, `_wad.c`, `_build.c`, `_bsp.c`)

Cómo usarlas juntas, las unidades de cada juego, el cambio de mapa y cómo hacer tus propios mapas:
[docs/MAPAS.md](docs/MAPAS.md) (in English: [docs/MAPS.md](docs/MAPS.md)). Solo se carga el mapa: los monstruos,
armas, objetos y sprites de decoración no se crean.

**Cargar**

| Función | Firma | Descripción |
|---|---|---|
| `G3D_LOAD_WLD` | `SIF`→I | Carga un `.wld` como modelo estático: `(fichero, fpg, escala)`. Un mapa del modo 8 de DIV2 usa los gráficos de un FPG (`fpg_load`) y `escala` = metros por unidad (0 = 1/40: un personaje de 64 unidades mide 1,6 m). El `.wld` nuevo con capas (varios pisos, rampas) va en metros y no usa `escala`. |
| `G3D_WLD_CONVERT` | `SSF`→I | Guarda cualquier `.wld` en el formato nuevo con capas: `(origen, destino, escala)`. Un mapa de DIV queda en una capa y se construye igual (DIV ya no lo abre). 1 si se hizo. |
| `G3D_WLD_CHECK` | `SF`→I | Revisa un `.wld` `(fichero, escala)`: cada problema va al log (paredes que se cruzan, techos que se meten en el piso de arriba, huecos entre pisos, banderas fuera de las habitaciones...). Devuelve cuántos son errores, -1 si no carga. |
| `G3D_LOAD_WAD` | `SSS`→I | Carga un mapa de Doom como `.wld` con capas: `(iwad, pwad, mapa)`, p. ej. `("doom2.wad", "", "MAP01")` (los lumps del añadido mandan). 1 unidad = 1/32 m (escalón 24 unidades: `G3D_CHAR_SET_TUNING(jugador, 0.76, 50)`). Gráficos del WAD (texturas con huecos, suelos, cielo), luz de cada sector, puertas a mano, puertas/ascensores/suelos por tag (interruptores = paredes `G3D_WLD_USABLE_SWITCH`, líneas pisadas = zonas START), teletransportes (zonas a las banderas 1000+), salidas (zonas `salida`), ácido/limo/agua/lava (líquidos). Salidas del jugador: banderas 1-4 (y 0), deathmatch 11+; lámparas y antorchas = luces y fuegos. Rechaza Hexen y UDMF. |
| `G3D_WAD_MAP_COUNT` / `G3D_WAD_MAP_NAME` | `SS`→I / `SSI`→S | Cuántos mapas tienen `(iwad, pwad)` y el nombre del mapa `i` ("" = ninguno). |
| `G3D_WAD_CONVERT` | `SSSS`→I | Guarda un mapa de Doom como `.wld` para el editor: `(iwad, pwad, mapa, destino)`; sus gráficos van como PNG a la carpeta `<destino sin .wld>_tex`. No compartas el resultado de un WAD comercial. |
| `G3D_LOAD_BUILD` | `SS`→I | Carga un mapa de Build (Duke Nukem 3D, MAP 7-9) como `.wld` con capas: `(datos, mapa)`, con `datos` = el GRP (`"DUKE3D.GRP"`, `"E1L1"`), una carpeta con sus ficheros sueltos o un `.MAP` (mapa = la misma ruta). 1 unidad = 1/320 m en planta (alturas 16 veces más finas; ojos a 1,6 m). Cada pared conserva su estiramiento y desplazamiento; las pendientes son rampas, los techos con parallax se abren al cielo, el sombreado del sector es su luz. Lotags: 20/22 puertas, 9/25/26 correderas, 16-19 plataformas y ascensores, 1 agua, 2 bajo el agua, 32767 secreto (zona `secreto`), 65535 final (zona `salida`). Interruptores y activadores por lotag; los sectores que se solapan en planta van a capas propias; los transportadores aéreos son zonas TELEPORT a las banderas 2000+. |
| `G3D_BUILD_MAP_COUNT` / `G3D_BUILD_MAP_NAME` | `S`→I / `SI`→S | Cuántos mapas tiene `datos` y el nombre del mapa `i`. |
| `G3D_BUILD_CONVERT` | `SSS`→I | Guarda un mapa de Build como `.wld` para el editor: `(datos, mapa, destino)`; gráficos en PNG (`tileNNNN.png`) en `<destino sin .wld>_tex`. |
| `G3D_LOAD_BSP` | `SS`→I | Carga un mapa de Quake (BSP 29) o Half-Life (30) como modelo: `(datos, mapa)`, con `datos` = un `.pak` (`"pak0.pak"`, `"e1m1"`), una carpeta con sus paks, sus `.wad` y sus `maps/*.bsp` (la carpeta `valve` de Half-Life, `"c1a0"`) o un `.bsp` (mapa `""`). Ponlo con `G3D_MODEL_SPAWN` y hazlo sólido con `G3D_COLLIDER_ADD_MODEL`. Quake: 1/32 m; Half-Life: 1/40 m. Colores de Quake de `gfx/palette.lmp`; las texturas que Half-Life no lleva en el mapa salen de los `.wad` de la carpeta. No dibuja el cielo (se ve el del motor), los disparadores, los bloques de colisión ni los invisibles de Half-Life; los líquidos van aparte. |
| `G3D_LOAD_MAP` | `SS`→I | Carga un `.map` fuente (J.A.C.K., Hammer, TrenchBroom: formato 220 de Valve o el de Quake) como modelo: `(fichero, wads)`, con las texturas de los `.wad` de `wads` (carpetas o ficheros separados por `;`; `""` = la carpeta del mapa); una textura que falta sale como un cuadriculado de su color. Corta los bloques en caras y quita las tapadas (el agua y la colisión no tapan). Valve: 1/40 m, Quake: 1/32. Sus entidades como en `G3D_LOAD_BSP` (el eje de una puerta giratoria es su bloque `ORIGIN`). Haz tus mapas con TrenchBroom y cárgalos así. |

**Mapas `.wld` (también los de DIV2, Doom y Duke)**

| Función | Firma | Descripción |
|---|---|---|
| `G3D_WLD_FLAG_X` / `_Y` / `_Z` | `I`→F | Posición de la bandera `n` del último `.wld` (donde el autor puso cosas: salidas, destinos). |
| `G3D_WLD_FLOOR` / `G3D_WLD_CEIL` | `FF`→F | Altura del suelo / techo en `(x, z)`, en la primera capa. |
| `G3D_WLD_FLOOR_AT` / `G3D_WLD_CEIL_AT` | `FFF`→F | Con varios pisos: en `(x, y, z)`, el suelo sobre el que está el punto (-1000000 si ninguno) y el techo encima (1000000 si está abierto). |
| `G3D_WLD_TAG_AT` | `FFF`→I | Tag del sector donde está el punto (-1 si ninguno). |
| `G3D_WLD_SKY_TEXTURE` | `I`→I | El fondo del último `.wld` en ese FPG, como textura para `G3D_SKY_SET_TEXTURE` (0 si no hay). |
| `G3D_WLD_LIGHTS` / `G3D_WLD_LIGHT_COUNT` | `FFFF`→I / →I | Luces automáticas en las habitaciones cubiertas: `(fuerza, r, g, b)`; 0 = apagadas, r,g,b 0 = blanco cálido. Cuántas hay. |
| `G3D_WLD_USE` | `FFFF`→I | Usa lo que se mueve más cerca de `(x, y, z)` a `alcance` metros (la tecla «usar»): abre o cierra una puerta, sube o baja una plataforma, pulsa un interruptor; junto a la puerta de un rellano llama a la cabina del ascensor y dentro de ella va al piso siguiente. 1 si usó algo. |
| `G3D_WLD_USABLE` | `FFFF`→I | Qué haría `G3D_WLD_USE` ahí, sin hacerlo (para un aviso en pantalla): `G3D_WLD_USABLE_OPEN` / `_CLOSE`, `_LIFT`, `_CALL`, `_CABIN`, `_SWITCH`, `_LOCKED` (una puerta cuya llave no tiene: `G3D_MAP_LOCKED` dice cuál); 0 nada. |
| `G3D_WLD_MOVER_START` | `I`→I | Pone en marcha todo lo que se mueve con ese tag, como un interruptor. Cuántos. |
| `G3D_WLD_LIFT_CALL` / `_STOP` / `_STOPS` / `_FLOOR` / `_DIR` / `_CALLS` / `_AT` | varias | Ascensores con cabina: mandar la cabina del tag al piso `n`; en qué parada está (-1 moviéndose); cuántas paradas tiene; el piso de su pantalla; si sube (1), baja (-1) o está quieta (0); los pisos llamados (bit `n`); y el tag de la cabina donde está un punto (-1 si ninguna), para mostrar su panel. |
| `G3D_WLD_OBJECTS` / `G3D_WLD_OBJECTS_CLEAR` | `I`→I / →I | Pone los objetos del último `.wld` en una escena (modelos junto al mapa, sólidos o no; puertas con bisagra, a mano o automáticas; luces; fuegos; humo) / los quita. |
| `G3D_WLD_OBJECT_COUNT` / `_FIND` | →I / `S`→I | Cuántos objetos tiene (zonas incluidas) / el índice del primero con ese nombre (-1). |
| `G3D_WLD_OBJECT_KIND` / `_TAG` / `_NAME` / `_TEXT` / `_PATH` | `I`→I/I/S/S/S | Del objeto `i`: su tipo (`G3D_WLD_OBJ_MODEL`, `_LIGHT`, `_FIRE`, `_SMOKE`, `_ZONE`, `_DOOR`, `_SOUND`), su tag, su nombre, su texto (el mensaje de una zona) y su fichero junto al mapa. |
| `G3D_WLD_OBJECT_X` / `_Y` / `_Z` / `_HANDLE` | `I`→F / `I`→I | Dónde está el objeto `i` y lo que `G3D_WLD_OBJECTS` hizo de él (la entidad de un modelo, la luz...; -1 nada). |
| `G3D_WLD_OBJECT_ACTION` | `I`→I | Qué hace la zona `i` cuando entra un personaje: `G3D_WLD_ZONE_START` (pone en marcha su tag destino), `_TELEPORT` (lleva a la bandera destino), `_MESSAGE` (el juego muestra su texto); 0 nada. |
| `G3D_WLD_ZONE_AT` | `FFF`→I | La zona (caja invisible del mapa) donde está el punto: su índice de objeto, -1 ninguna. Su nombre y tag dicen cuál (`salida`, `secreto`, el nombre de una sala...). |
| `G3D_WLD_LIQUID_AT` / `G3D_WLD_LIQUID_SURFACE` | `FFF`→I / `FFF`→F | El líquido donde está el punto (`G3D_WLD_LIQUID_WATER`, `_LAVA`, `_ACID`; 0 ninguno) y la altura de su superficie. Los personajes nadan solos en agua y ácido; para hacer daño en lava o ácido, pregúntalo. |
| `G3D_WLD_LEAVING` / `G3D_WLD_NEXT_MAP` | →I / →S | Un personaje entró en una salida (zona `G3D_WLD_ZONE_EXIT`) y el mapa al que lleva (`""`: no dice ninguno, decide el juego). Doom: el siguiente o el secreto; Duke: el nivel siguiente; los tuyos: un `.wld` de la carpeta del mapa (`G3D_WLD_DIR`). |
| `G3D_WLD_ARRIVE` | `I`→I | Tras cargar el mapa nuevo, pone al personaje en la bandera de la salida (o en la de inicio): 1 si estaba. Con 0 solo olvida la salida. |
| `G3D_WLD_DIR` | →S | La carpeta del último mapa (`""` = la actual). |
| `G3D_WLD_UNLOAD` | `I`→I | El último mapa fuera de memoria: su modelo, las texturas y líquidos que hizo el motor y sus objetos. Antes destruye tus entidades de ese modelo; llámala antes de cargar el siguiente. |
| `G3D_MAP_KEYS` / `G3D_MAP_LOCKED` | `I`→I / →I | Las llaves que tiene el jugador (`G3D_KEY_BLUE` 1, `G3D_KEY_YELLOW` 2, `G3D_KEY_RED` 4, sumadas): una puerta que pide otra no se abre (Doom por colores, Duke por interruptores de acceso, Quake oro = amarilla y plata = azul, las tuyas con *Llave* en editor3d); y la llave que quería la última que no se abrió (una vez; 0 ninguna). Donde el mapa tenía llaves hay zonas `llave_azul`, `llave_amarilla`, `llave_roja` para poner las tuyas. |
| `G3D_WLD_SOUND_GAIN` / `_PAN` / `_ACTIVE` / `_NEXT` / `_PLAY` | varias | Sonidos del mapa: lo fuerte que se oye el sonido `i` desde la cámara (distancia, paredes y puertas cerradas entre medias), a qué lado está (-1..1), si un bucle debe sonar ahora, el siguiente sonido que tocar una vez (-1 si no hay) y pedir uno. El juego los reproduce (`SOUND_LOAD(G3D_WLD_OBJECT_PATH(i))`). |

**Mapas BSP (Quake, Half-Life, `.map`)**

| Función | Firma | Descripción |
|---|---|---|
| `G3D_BSP_MAP_COUNT` / `G3D_BSP_MAP_NAME` | `S`→I / `SI`→S | Cuántos mapas tiene `datos` y el nombre del mapa `i` (las cajas de objetos `b_*` no cuentan). |
| `G3D_BSP_LIQUIDS` | →I | El modelo de los líquidos del último mapa (agua, limo, lava: no sólidos; 0 si no hay). |
| `G3D_BSP_SKY_TEXTURE` | →I | Su cielo como textura para el cielo de la escena (0 si no hay): el de Quake, o las seis imágenes del `skyname` de Half-Life (`gfx/env`) como un panorama. |
| `G3D_BSP_FEET` | →F | De la salida de un jugador (`info_player_start`) a sus pies, en metros: 0,75 en Quake, 0,9 en Half-Life. |
| `G3D_BSP_ENTITY_COUNT` / `G3D_BSP_ENTITY_FIND` | →I / `SI`→I | Sus entidades: cuántas, la siguiente de una clase desde el índice `desde` (`("info_player_start", 0)`; -1 ninguna). |
| `G3D_BSP_ENTITY_VALUE` | `IS`→S | Una clave de la entidad `i` (`"classname"`, `"targetname"`, `"message"`...; "" si no la tiene). |
| `G3D_BSP_ENTITY_X` / `_Y` / `_Z` / `_YAW` | `I`→F | Su posición en metros (su `origin`) y su dirección en grados del motor. |
| `G3D_BSP_LIGHTS` | `F`→I | Sus entidades `light` como luces del motor, por `fuerza` (0 = apagadas). Cuántas hay. Solo en mapas cargados sin su luz precalculada (`G3D_BSP_LIGHTMAPS(0.0)`). |
| `G3D_BSP_LIGHTMAPS` | `F`→I | La luz precalculada (lightmaps) de los mapas BSP que se carguen desde ahora: su brillo, 1.0 como en el juego (lo normal), 0.0 ninguna. Sustituye en el mapa al ambiente del cielo y al sol; las luces del juego se siguen sumando. |
| `G3D_BSP_RIDE_TURN` | `I`→F | Los grados que un tren del mapa ha girado al personaje `id` desde la última vez que se preguntó: súmalo al ángulo de tu cámara en cada fotograma. |
| `G3D_BSP_MOVERS` | `I`→I | Sus puertas, plataformas y botones en la escena, moviéndose solos como en Quake y Half-Life (cuántos): `func_door` se abre al acercarse (las que se tocan, juntas), `func_door_secret` entra y se aparta, `func_door_rotating` gira hacia el lado contrario de quien llega, `func_plat` sube al pisarla y lleva encima, `func_button` se pulsa tocándolo. Los trenes `func_train` y `func_tracktrain` recorren sus `path_track`/`path_corner` llevando encima a quien suba (el tranvía de la intro de Half-Life incluido, también al cambiar de mapa). `target`/`targetname` los enlazan con `trigger_once`, `_multiple`, `_relay`, `_counter`, `_teleport`, `trigger_auto`, `multi_manager` y su `delay`. Nada se cierra encima de un personaje; lo que se abre disparando, aquí se abre tocando. |
| `G3D_BSP_MOVERS_CLEAR` | →I | Los quita de la escena. |
| `G3D_BSP_FIRE` | `S`→I | Activa lo que tenga ese `targetname`, como un botón. Cuántos móviles lo tienen. |
| `G3D_BSP_NEXT_MAP` | →S | El mapa al que entró un personaje por un `trigger_changelevel` (`""` ninguno). Libera el viejo (`G3D_BSP_UNLOAD`), cárgalo con `G3D_LOAD_BSP` y sus móviles, y llama a `G3D_BSP_ARRIVE`. Los disparadores no actúan el primer segundo de un mapa. |
| `G3D_BSP_ARRIVE` | `I`→I | Coloca al personaje `id` donde entra en el mapa nuevo: en Half-Life, en el mismo sitio respecto al `info_landmark` de los dos mapas (1); 0 si no hay (Quake: ponlo en `info_player_start`). |
| `G3D_BSP_UNLOAD` | →I | El último BSP o `.map` fuera de memoria: sus modelos (mundo, líquidos, puertas), texturas, cielo y móviles. Antes destruye tus entidades de sus modelos. |
| `G3D_BSP_LIQUID_AT` / `G3D_BSP_LIQUID_SURFACE` | `FFF`→I / `FFF`→F | El líquido de un punto del último BSP o `.map` (`G3D_WLD_LIQUID_WATER`, `_LAVA`, `_ACID` = limo; 0 ninguno): su agua y la de sus `func_water`. Y la altura de su superficie (-1000000000 si ninguno). Los personajes nadan solos en agua y limo. |

---

## Apéndice A — Ejemplos en `TEST/`

Hay ~45 demos `.PRG` en [`TEST/`](TEST/) que ejercitan cada subsistema. Algunas de referencia:

- **`TEST_TR.PRG`** — nivel nativo de Tomb Raider + Lara jugable (FBX animado, colisión por rooms, 3ª persona).
- **`TEST_CHARACTER.PRG`** — personaje jugable 3ª persona con blending idle/walk/run (glTF).
- **`TEST_WALK.PRG`** — character controller 1ª persona sobre terreno con colisión de cajas.
- **`TEST_ANIM.PRG`** — reproductor de animaciones esqueletales (LEFT/RIGHT cambian).
- **`TEST_WATER.PRG` / `TEST_WATERFALL.PRG`** — agua, olas, cascadas.
- **`TEST_PHYSICS.PRG` / `TEST_FRACTURE.PRG` / `TEST_DRIVE.PRG`** — Jolt: rigid bodies, destrucción, vehículos.
- **`TEST_OPENWORLD.PRG` / `TEST_STREAM.PRG` / `TEST_GTA3_STREAM.PRG`** — mundos grandes (instancing + streaming).
- **`TEST_IBL.PRG` / `TEST_SHADOW.PRG` / `TEST_FSR.PRG`** — iluminación, sombras, reescalado.

Compila y ejecuta cualquiera con `bgdc X.PRG && bgdi X.dcb` desde `TEST/`.

---

## Apéndice B — Resumen de cómo compilar (chuleta)

```bash
# 1) Build completo de BennuGD2 + módulo 3D (desde la raíz del repo)
cd /home/ruben/BennuGD2
./build.sh linux                 # salida: build/linux-gnu/bin/ (bgdc, bgdi, libmod_3d.so)

# 2) Recompilar SOLO el módulo tras tocar C del motor
cd /home/ruben/BennuGD2/build/linux-gnu
make mod_3d                      # target CMake = mod_3d  ->  ../../bin/libmod_3d.so

# 3) Compilar y ejecutar una demo
cd /home/ruben/BennuGD2/modules/libmod_3d/TEST
bgdc TEST_TR.PRG && bgdi TEST_TR.dcb

# Físicas: Jolt va ON por defecto (vendored en jolt/). Para el fallback propio:
#   cmake ... -DUSE_JOLT=OFF
```
