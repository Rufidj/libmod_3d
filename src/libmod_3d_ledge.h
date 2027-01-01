/* Ledges of a wall, for hands to take hold of: found on the collision geometry itself, nothing is marked by hand. */
#ifndef __LIBMOD_3D_LEDGE_H
#define __LIBMOD_3D_LEDGE_H

/* A ray: distance to the first hit from (ox,oy,oz) towards (dx,dy,dz), or maxd if there is none */
typedef float (*G3DLedgeRay)(float ox, float oy, float oz, float dx, float dy, float dz, float maxd, void *user);

/* lip: how much the stone has to go back in, just above, to be a ledge (default 0.055).
   side: how far to each side of the point it also looks (0.14).
   reach: how far from the point a ledge can be (0.374). Values <= 0 keep the default. */
void g3d_ledge_set(float lip, float side, float reach);

/* Feels for a ledge around the point (x,y,z) of a wall whose outward normal is (nx,0,nz), from y-span to y+span.
   Returns 1 and leaves the ledge in out[3]; returns 0 and leaves the bare wall there if there is no ledge. */
int g3d_ledge_search(G3DLedgeRay ray, void *user, float x, float y, float z, float nx, float nz, float span,
                     float out[3]);

/* The same on the level colliders of the world; the point is read with g3d_ledge_x/y/z */
int g3d_ledge_find(float x, float y, float z, float nx, float nz, float span);
float g3d_ledge_x(void);
float g3d_ledge_y(void);
float g3d_ledge_z(void);

#endif
