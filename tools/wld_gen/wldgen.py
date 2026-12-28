"""wldgen - write .wld maps with layers (the format of libmod_3d_wldmap.c) from Python.

A map is made of layers; a layer of sectors given as polygons (lists of (x, z) in metres). The walls come out of the
polygons: an edge of one sector is a wall against the void, an edge shared by two sectors is an opening between them
(steps and lintels where their floors or ceilings differ). An edge can be made solid (a wall even with a sector on
the other side) with Layer.solid(). Vertices that lie on another sector's edge split it, so sectors only have to
meet, not to share every corner.

    m = Map(sky=47)
    g = m.layer("Planta 0", 0.0)
    a = g.sector([(0, 0), (4, 0), (4, 4), (0, 4)], floor=0, ceil=3, floor_tex=12, ceil_tex=18, wall_tex=32)
    m.save("mapa.wld")
"""
import struct

INFO, HEAD, VERT, SECT, WALL, FLAG = 40, 36, 16, 28, 40, 20
EPS = 1e-7


def _key(p):
    return (round(p[0], 6), round(p[1], 6))


def _on_segment(p, a, b):
    """p strictly inside segment a-b"""
    cross = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])
    if abs(cross) > EPS * max(1.0, abs(b[0] - a[0]) + abs(b[1] - a[1])):
        return False
    dot = (p[0] - a[0]) * (b[0] - a[0]) + (p[1] - a[1]) * (b[1] - a[1])
    l2 = (b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2
    return EPS < dot < l2 - EPS


class Sector:
    def __init__(self, index, rings, floor, ceil, floor_tex, ceil_tex, wall_tex, tag, slab, slab_tex):
        self.index, self.rings = index, rings
        self.floor, self.ceil, self.floor_tex, self.ceil_tex = floor, ceil, floor_tex, ceil_tex
        self.wall_tex, self.tag, self.slab, self.slab_tex = wall_tex, tag, slab, slab_tex


class Layer:
    def __init__(self, name, elevation):
        self.name, self.elevation = name, elevation
        self.sectors, self.flags, self.solids, self.walloffs = [], [], [], []

    def sector(self, outline, floor=0.0, ceil=3.0, floor_tex=0, ceil_tex=0, wall_tex=0, tag=0, slab=0.0,
               slab_tex=0, holes=()):
        """A sector. floor_tex 0: no floor (a hole); ceil_tex 0: open upwards. holes: polygons cut out of it (the
        sectors inside them must name this one on their edges: give it the same outline as a hole)."""
        s = Sector(len(self.sectors), [list(outline)] + [list(h) for h in holes], floor, ceil, floor_tex, ceil_tex,
                   wall_tex, tag, slab, slab_tex)
        self.sectors.append(s)
        return s

    def block(self, outline, top, bottom=0.0, tex=0, top_tex=0, tag=0):
        """A solid block from `bottom` to `top` (heights over the layer): a thick wall, a pillar, a parapet. Its sides
        take `tex`, its top `top_tex` (the same if 0). The sectors around it see its sides as their walls."""
        return self.sector(outline, floor=top, ceil=top, floor_tex=top_tex or tex, ceil_tex=0, wall_tex=tex, tag=tag,
                           slab=top - bottom, slab_tex=tex)

    def solid(self, a, b, owner):
        """Every edge lying on segment a-b is a solid wall of sector `owner` (DIV: a wall that names one sector)."""
        self.solids.append((a, b, owner))

    def wall_off(self, inner, outer, openings=()):
        """The edges between `outer` and any sector of `inner` are solid walls of the inner one (a house in a yard),
        except those lying on one of the `openings` segments (doors)."""
        self.walloffs.append((list(inner), outer, list(openings)))

    def flag(self, number, x, z):
        self.flags.append((x, z, number))

    def _build(self):
        verts, index = [], {}

        def vid(p):
            k = _key(p)
            if k not in index:
                index[k] = len(verts)
                verts.append(k)
            return index[k]

        for s in self.sectors:
            for ring in s.rings:
                for p in ring:
                    vid(p)
        # the ends of doors and solid stretches split the walls they lie on
        for a, b, _ in self.solids:
            vid(a); vid(b)
        for _, _, openings in self.walloffs:
            for a, b in openings:
                vid(a); vid(b)
        # edges, split where a vertex lies on them
        edges = {}
        for s in self.sectors:
            for ring in s.rings:
                n = len(ring)
                for i in range(n):
                    a, b = _key(ring[i]), _key(ring[(i + 1) % n])
                    inner = [v for v in verts if _on_segment(v, a, b)]
                    inner.sort(key=lambda v: (v[0] - a[0]) ** 2 + (v[1] - a[1]) ** 2)
                    chain = [a] + inner + [b]
                    for u, v in zip(chain, chain[1:]):
                        e = (min(index[u], index[v]), max(index[u], index[v]))
                        edges.setdefault(e, [])
                        if s not in edges[e]:
                            edges[e].append(s)
        walls = []
        for (i, j), owners in edges.items():
            if len(owners) > 2:
                raise ValueError("edge %s-%s is shared by %d sectors" % (verts[i], verts[j], len(owners)))
            u, v = verts[i], verts[j]
            for a, b, owner in self.solids:
                ka, kb = _key(a), _key(b)
                if (u in (ka, kb) or _on_segment(u, ka, kb)) and (v in (ka, kb) or _on_segment(v, ka, kb)):
                    owners = [owner]
                    break
            if len(owners) == 2:
                for inner, outer, openings in self.walloffs:
                    if outer in owners and any(o in inner for o in owners):
                        on_door = any((u in (_key(a), _key(b)) or _on_segment(u, _key(a), _key(b))) and
                                      (v in (_key(a), _key(b)) or _on_segment(v, _key(a), _key(b))) for a, b in openings)
                        if not on_door:
                            owners = [o for o in owners if o is not outer]
                        break
            if len(owners) == 1:
                o = owners[0]
                walls.append((i, j, o.index, -1, 0, o.wall_tex, 0))
            else:
                a, b = owners
                hi = a if a.floor >= b.floor else b          # the step belongs to the higher floor
                lo = a if a.ceil <= b.ceil else b            # the lintel to the lower ceiling
                walls.append((i, j, a.index, b.index, lo.wall_tex, 0, hi.wall_tex))
        return verts, walls


class Map:
    def __init__(self, texel=1.0 / 40.0, sky=0, title=""):
        self.texel, self.sky, self.title, self.layers = texel, sky, title, []

    def layer(self, name, elevation):
        layer = Layer(name, elevation)
        self.layers.append(layer)
        return layer

    def bytes(self):
        def block(tag, data):
            return tag + struct.pack("<I", len(data)) + data

        def lst(tag, size, recs):
            return block(tag, struct.pack("<II", len(recs), size) + b"".join(recs))

        def name(s):
            return s.encode("utf-8")[:31].ljust(32, b"\0")

        out = b"wld\x1a\x0d\x0a\x02\x00"
        out += lst(b"INFO", INFO, [struct.pack("<fi", self.texel, self.sky) + name(self.title)])
        for layer in self.layers:
            verts, walls = layer._build()
            body = lst(b"HEAD", HEAD, [name(layer.name) + struct.pack("<f", layer.elevation)])
            body += lst(b"VERT", VERT, [struct.pack("<dd", x, z) for x, z in verts])
            body += lst(b"SECT", SECT, [struct.pack("<ffiiifi", s.floor, s.ceil, s.floor_tex, s.ceil_tex, s.tag,
                                                    s.slab, s.slab_tex) for s in layer.sectors])
            body += lst(b"WALL", WALL, [struct.pack("<iiiiiiiffi", i, j, f, b, top, mid, bot, 0.0, 0.0, 0)
                                        for i, j, f, b, top, mid, bot in walls])
            body += lst(b"FLAG", FLAG, [struct.pack("<ddi", x, z, n) for x, z, n in layer.flags])
            out += block(b"CAPA", body)
        return out

    def save(self, path):
        with open(path, "wb") as f:
            f.write(self.bytes())
