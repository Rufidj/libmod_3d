# 2D sprites in the 3D world (HD-2D / Octopath style)

A sprite is a **regular BennuGD process**, but placed in 3D space:
it always faces the camera, it is drawn in the opaque pass with alpha cutout (so it hides and is
hidden by the geometry without sorting anything) and it casts its silhouette into the shadow map.
The texture is **the same BennuGD graphic** (`map_load` / `fpg_load`), without loading it
twice or inventing formats.

```prg
PROCESS hero()
BEGIN
    ctype = C_3D;  csubtype = C3D_SPRITE;
    entity = g3d_sprite_create(scene, 0.0, 0.0, 0.0);
    g3d_sprite_set_height(entity, 3.5);      // height in world units
    file = 0;  graph = sheet;                // the graphic rules, as in 2D
    sprite.cols = 8;  sprite.rows = 4;       // sprite sheet split into cells
    LOOP
        x += 0.1;  angle = heading;          // moves through the 3D world
        // 16 poses: the direction is computed relative to the CAMERA
        sprite.frame = g3d_sprite_dir(entity, angle, 16) * steps + step;
        FRAME;
    END
END
```

- **Locals:** `x/y/z` (position in the world), `angle`, `size`, `alpha`, `color_r/g/b`,
  `flags` (1 = mirror) and `file`/`graph`. Animating = changing `graph` (FPG) or
  `sprite.frame` (sprite sheet).
- **Anchor:** control point 0 of the graphic (`center_set`) is the one placed at
  x,y,z — put it at the feet and the character stands on the ground by itself.
- **Light:** `g3d_sprite_set_lit(entity, 1)` (the default) makes the sprite receive the
  scene's ambient and sun light, so it gets dark at night.
- **Moving collision:** `g3d_collider_add_box` + `g3d_collider_set_box(box, ...)` for
  an NPC that blocks the way while it walks (`g3d_collider_remove_box` removes it).
- **Functions:** `g3d_sprite_create`, `g3d_sprite_set_height`,
  `g3d_sprite_set_pixels_per_unit`, `g3d_sprite_set_anchor`, `g3d_sprite_set_billboard`
  (`G3D_SPRITE_UPRIGHT` / `G3D_SPRITE_FACING`), `g3d_sprite_set_cutout`,
  `g3d_sprite_set_smooth`, `g3d_sprite_set_shadow`, `g3d_sprite_set_cell`,
  `g3d_sprite_dir`, `g3d_sprite_destroy`.
