"""casa.py - a two-storey house in a yard, to try the layers of the .wld format.

Ground floor: a living room with a door to the yard and a hall with a stair of 9 steps. Upper floor: a room over the
whole house with the stairwell open in it, and a balcony with a parapet over the yard. The walls are solid blocks
20 cm thick; a door is a sector as deep as the wall, with its lintel. Graphics of wld_view.fpg (DIV Games Studio 2).
Flags: 1 yard, 2 living room, 3 foot of the stair, 4 upper room, 5 balcony, 6 top of the stair.

    python3 casa.py casa.wld
"""
import sys
from wldgen import Map

H, SLAB = 3.0, 0.2              # height of a floor, thickness of the slab between floors
UP = H + SLAB                   # elevation of the upper floor
T = 0.2                         # thickness of the walls
DOOR = 2.2                      # height of the doors
RISE, RUN, STEPS = 0.32, 0.4, 9  # the last riser is the edge of the slab: 9 * 0.32 = 2.88, then 0.32 up to 3.2

# graphics of wld_view.fpg
ROCK, PLATE, WOOD, CONCRETE, PANEL, RIVETS, STRIPE, STRIPE2, PIPES = 25, 12, 15, 7, 18, 1, 32, 51, 64


def rect(x0, z0, x1, z1):
    return [(x0, z0), (x1, z0), (x1, z1), (x0, z1)]


def outer_walls(layer, top, bottom, tex, door_x0, door_x1):
    """The four walls of the house (0..12 x 0..8), inside its outline, with a gap for a door in the south one."""
    layer.block(rect(0, 0, 12, T), top, bottom, tex)                    # north
    layer.block(rect(0, T, T, 8 - T), top, bottom, tex)                 # west
    layer.block(rect(12 - T, T, 12, 8 - T), top, bottom, tex)           # east
    layer.block(rect(0, 8 - T, door_x0, 8), top, bottom, tex)           # south, both sides of the door
    layer.block(rect(door_x1, 8 - T, 12, 8), top, bottom, tex)


m = Map(sky=47, title="casa")

# ---- ground floor -------------------------------------------------------------------------------------------
g = m.layer("Planta 0", 0.0)
g.sector(rect(-8, -8, 24, 22), floor=0, ceil=H, floor_tex=ROCK, ceil_tex=0, wall_tex=PIPES,
         holes=[rect(0, 0, 12, 8)])                                              # the yard
outer_walls(g, H, 0.0, STRIPE, 3, 5)
g.sector(rect(3, 8 - T, 5, 8), floor=0, ceil=DOOR, floor_tex=PLATE, ceil_tex=CONCRETE, wall_tex=STRIPE)  # door
g.sector(rect(T, T, 8, 8 - T), floor=0, ceil=H, floor_tex=PLATE, ceil_tex=PANEL, wall_tex=STRIPE)       # living room
g.sector(rect(8, 6, 12 - T, 8 - T), floor=0, ceil=H, floor_tex=PLATE, ceil_tex=PANEL, wall_tex=STRIPE)  # hall
for k in range(1, STEPS + 1):                      # the stair climbs towards -z, open to the floor above
    g.sector(rect(8, 6 - RUN * k, 12 - T, 6 - RUN * (k - 1)), floor=RISE * k, ceil=H, floor_tex=PLATE,
             ceil_tex=0, wall_tex=RIVETS)
g.block(rect(8, T, 12 - T, 6 - RUN * STEPS), H, 0.0, STRIPE)            # solid under the landing above
g.flag(1, 4, 14)
g.flag(2, 4, 4)
g.flag(3, 10, 7)

# ---- upper floor --------------------------------------------------------------------------------------------
u = m.layer("Planta 1", UP)
outer_walls(u, H, -SLAB, STRIPE2, 5, 7)                                 # down to the walls below: no gap
u.sector(rect(5, 8 - T, 7, 8), floor=0, ceil=DOOR, floor_tex=WOOD, ceil_tex=CONCRETE, wall_tex=STRIPE2,
         slab=SLAB, slab_tex=CONCRETE)                                  # door to the balcony
u.sector([(T, T), (12 - T, T), (12 - T, 2.4), (8, 2.4), (8, 6), (12 - T, 6), (12 - T, 8 - T), (T, 8 - T)],
         floor=0, ceil=H, floor_tex=WOOD, ceil_tex=PANEL, wall_tex=STRIPE2, slab=SLAB, slab_tex=CONCRETE)  # room
u.sector(rect(8, 2.4, 12 - T, 6), floor=0, ceil=H, floor_tex=0, ceil_tex=PANEL, wall_tex=STRIPE2)  # stairwell
u.sector(rect(2.15, 8, 9.85, 9.85), floor=0, ceil=H, floor_tex=CONCRETE, ceil_tex=0, wall_tex=STRIPE2,
         slab=SLAB, slab_tex=CONCRETE)                                  # balcony
u.block([(2, 8), (2.15, 8), (2.15, 9.85), (9.85, 9.85), (9.85, 8), (10, 8), (10, 10), (2, 10)],
        1.0, -SLAB, CONCRETE)                                           # its parapet, down to its underside
u.flag(4, 4, 4)
u.flag(5, 6, 9)
u.flag(6, 10, 1.2)

m.save(sys.argv[1] if len(sys.argv) > 1 else "casa.wld")
