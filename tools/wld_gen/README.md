# wld_gen

Write `.wld` maps with layers from Python, without an editor: for tests and for maps made by a program.

`wldgen.py` is the writer: sectors are polygons, and the walls, shared vertices and splits come out of them (see the
docstring). `casa.py` uses it to build a two-storey house in a yard (stair, stairwell, balcony with a parapet), with
the graphics of the `wld_view.fpg` of DIV Games Studio 2:

```sh
python3 casa.py casa.wld
```

How a building is put together (the rules the loader follows):

- A layer is a floor of the building, at its elevation. Sector heights are relative to it.
- The floor of an upper layer is a slab (`slab`, metres): the underside and the edges are drawn, so the facade has no
  gap between the floors. The ceilings of the layer below reach at most the underside of that slab.
- A hole (a stairwell) is a sector with no floor graphic (`floor_tex=0`). A sector with no ceiling graphic is open
  upwards: the sky, or the layer above.
- A stair climbs in the lower layer under an open ceiling, and the top step stays below that layer's ceiling; its
  last riser, from the top step up to the floor above, is the edge of the slab. Every riser, that one included, has
  to be at most 0.5 m (what the character climbs).
- A block (`Layer.block`) is a solid sector (floor = ceiling) with a slab: it is drawn as a box, top, underside and
  sides. Thick walls, pillars and parapets are blocks. In `casa.py` the walls are 0.2 m blocks, the doors are
  sectors 2.2 m high cut through them (so the jambs and the lintel show the thickness), and the upper walls reach
  down to the underside of the slab so the facade is one piece.

`G3D_WLD_CHECK` (or `g3d_wld_check` in C) tells what does not fit.
