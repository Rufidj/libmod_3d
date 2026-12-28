# wld_dump

Checks that a change to the .wld loader does not change what it builds from a map.

`wld_dump` loads a map with the loader of `src/` (the engine functions it needs are stubs: no window, no GPU) and
prints everything it produces: each vertex of each mesh, the texture of each mesh, the flags, the lights and the
floor and ceiling heights on a grid. Build it once with the loader before the change and once after, and compare:

```sh
SRC=../../src
gcc -O1 -I$SRC -I$SRC/../rhi -I/usr/include/SDL2 -o wld_dump wld_dump.c $SRC/libmod_3d_wld.c $SRC/libmod_3d_wldmap.c -lm
./wld_dump map.wld 0.025 > after.txt
python3 wld_compare.py before.txt after.txt
```

`wld_compare.py` reports lines whose structure differs (counts, meshes, textures: must be 0) and the largest
numeric difference of each kind. Positions and normals should not change at all; texture coordinates and lights
may move in the sixth decimal (rounding). A height sample can change when it falls exactly on a wall between two
sectors: both answers are right there.
