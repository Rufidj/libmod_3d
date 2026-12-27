// explosions.prg - a fuel depot at dusk goes up in a chain of explosions, then starts over. ESC quits.
// A comet falls out of the sky wrapped in fire, tears a glowing hole through the clouds and lands behind the depot:
// the shock wave blows a hole in the concrete wall (its blocks come loose and fly, the ones left hanging fall),
// and the burning rocks it throws blow up the big tank, the tanker wagon (which dents and tips over) and a chain of
// fuel barrels.
// Burning debris with physics (Jolt), scorch marks, dents and charring, fires that keep burning, a shaking camera.
// Keys: SPACE = an explosion among the barrels, R = start over, C = orbiting / close camera.
//
// Models (optional): put crate.glb, barrel.glb, tanker.glb (a road or rail tanker, nose along +Z), cistern.glb
// (a big fuel tank) and/or comet.glb (a rock) in a folder "models" next to this file, or point EX_MODELS to another folder. Whatever is
// missing is drawn with boxes. The models used while making it are not shipped (licences: CC-BY 4.0 / CC-BY-SA 4.0,
// credit their authors if you publish them): "Cistern" by yanix, "Cistern wagon" by Victor Hernandez and
// "ESA Rosetta comet" by Steren, all from Sketchfab.
//
// BennuGD2:  bgdc explosions.prg && bgdi explosions.dcb
// BennuGD3:  bgd3c explosions.prg && bgd3i explosions.dcb3
// (EX_BENCH=1 in the environment runs one cycle unlimited and prints the fps.)
import "libmod_gfx";
import "libmod_input";
import "libmod_misc";
import "libmod_3d";

CONST
    MAXB = 40;      // barrels and crates: pushed by the blasts, barrels explode
    MAXD = 170;     // flying debris
    MAXP = 120;     // fixed props (rebuilt on every cycle)
    MAXW = 128;     // concrete blocks of the back wall: it can be blown apart
    WALL_Z = -17.0; WALL_HALF = 17.0; WALL_ROWS = 5; WALL_BH = 0.8; WALL_BL = 1.7; WALL_T = 0.6;   // its size and its blocks
    CYCLE = 21.0;   // seconds before it starts over
    COMET_T0 = 1.0; COMET_FALL = 3.0; COMET_SIZE = 9.0;                 // the comet: when it appears, how long it falls, how big
    COMET_X0 = 70.0; COMET_Y0 = 110.0; COMET_Z0 = -150.0;               // from high and far away ...
    COMET_X1 = 8.0;  COMET_Y1 = 1.0;   COMET_Z1 = -42.0;                // ... to the ground behind the depot
    T_HIT = 4.0;                                                        // = COMET_T0 + COMET_FALL
    CLOUD_BASE = 40.0; CLOUD_THICK = 16.0;                              // a layer of low clouds the comet tears open
END

GLOBAL
    int scene; int camera; int cube; int sphere;
    int m_ground; int m_lamp; int m_concrete; int m_red; int m_wood; int m_steel; int m_tank; int m_cab; int m_dark; int m_char;
    int mdl_crate; int mdl_barrel; int mdl_tanker; int mdl_cistern;   // 0 = not found: boxes
    float mb_cx; float mb_cy; float mb_cz; float mb_hx; float mb_hy; float mb_hz;   // model_box() result
    int last_root;                                                      // the model root made by centered()
    float b_mass[MAXB]; int b_used[MAXB]; int b_ent[MAXB]; int b_root[MAXB]; int b_body[MAXB]; int b_expl[MAXB]; float b_fuse[MAXB];
    float d_mass[MAXD]; int d_used[MAXD]; int d_ent[MAXD]; int d_body[MAXD]; float d_age[MAXD]; float d_burn[MAXD];
    int p_ent[MAXP]; int np; int p_mdl[8]; int nm;
    int truck[3]; int tanker; int tank[5]; int tank_body; float tanker_glow; int cistern[2]; float cistern_glow; int wagon; int wagon_body; int wagon_fire;
    int rock_tank; int rock_wagon; int rock_barrel;
    float hole_x; float hole_y; float hole_z; float hole_ex; float hole_ey; float hole_ez; float hole_r; float hole_heat; int hole_open;
    int mdl_comet; int comet; int comet_root; int comet_light; float comet_glow; int m_rock; int m_hot;
    float shake; float cam_x; float cam_z;
    int w_ent[MAXW]; int w_body[MAXW]; int w_state[MAXW]; int w_row[MAXW]; float w_x[MAXW]; float w_y[MAXW]; float w_hx[MAXW]; int nw;   // state: 1 standing, 2 loose
END

FUNCTION float frand(float a, float b)
BEGIN
    return a + (b - a) * rand(0, 10000) / 10000.0;
END

// box around all the pieces of a model, in its own units
FUNCTION int model_box(int mdl)
PRIVATE int i; int n; float lo[2]; float hi[2]; float mid[2]; float half[2]; END
BEGIN
    n = g3d_model_submesh_count(mdl);
    FOR (i = 0; i < n; i++)
        mid[0] = g3d_model_submesh_cx(mdl, i); mid[1] = g3d_model_submesh_cy(mdl, i); mid[2] = g3d_model_submesh_cz(mdl, i);
        half[0] = g3d_model_submesh_hx(mdl, i); half[1] = g3d_model_submesh_hy(mdl, i); half[2] = g3d_model_submesh_hz(mdl, i);
        IF (i == 0 OR mid[0] - half[0] < lo[0]) lo[0] = mid[0] - half[0]; END
        IF (i == 0 OR mid[1] - half[1] < lo[1]) lo[1] = mid[1] - half[1]; END
        IF (i == 0 OR mid[2] - half[2] < lo[2]) lo[2] = mid[2] - half[2]; END
        IF (i == 0 OR mid[0] + half[0] > hi[0]) hi[0] = mid[0] + half[0]; END
        IF (i == 0 OR mid[1] + half[1] > hi[1]) hi[1] = mid[1] + half[1]; END
        IF (i == 0 OR mid[2] + half[2] > hi[2]) hi[2] = mid[2] + half[2]; END
    END
    mb_cx = (lo[0] + hi[0]) * 0.5; mb_cy = (lo[1] + hi[1]) * 0.5; mb_cz = (lo[2] + hi[2]) * 0.5;
    mb_hx = (hi[0] - lo[0]) * 0.5; mb_hy = (hi[1] - lo[1]) * 0.5; mb_hz = (hi[2] - lo[2]) * 0.5;
    return n;
END

FUNCTION int load_model(string fname)
PRIVATE string dir; END
BEGIN
    dir = getenv("EX_MODELS"); IF (dir == "") dir = "models"; END
    IF (NOT fexists(dir + "/" + fname)) return 0; END
    return g3d_load_gltf(dir + "/" + fname);
END

// a model hung centered under an empty pivot, 'height' tall: moving and turning the pivot turns it around its middle
FUNCTION int centered(int mdl, float height, float yaw)
PRIVATE int pivot; float s; END
BEGIN
    model_box(mdl);
    s = height / (mb_hy * 2.0);
    pivot = g3d_entity_spawn(scene, 0, 0.0, 0.0, 0.0);
    last_root = g3d_model_spawn(scene, mdl, -mb_cx * s, -mb_cy * s, -mb_cz * s, height, 0.0);
    g3d_entity_set_parent(last_root, pivot);
    g3d_entity_set_rotation(pivot, 0.0, yaw, 0.0);
    return pivot;
END

FUNCTION int prop(int mesh, int mat, float qx, float qy, float qz, float sx, float sy, float sz)
PRIVATE int e; END
BEGIN
    e = g3d_entity_spawn(scene, 0, qx, qy, qz);
    g3d_entity_set_mesh(e, mesh); g3d_entity_set_material(e, mat); g3d_entity_set_scale(e, sx, sy, sz);
    IF (np < MAXP) p_ent[np] = e; np++; END
    return e;
END

// a barrel or crate that the blasts throw around (explosive = a fuel barrel)
FUNCTION int loose(float qx, float qy, float qz, float hx, float hy, float hz, int explosive)
PRIVATE int i; int mdl; END
BEGIN
    FOR (i = 0; i < MAXB; i++)
        IF (NOT b_used[i])
            b_used[i] = 1; b_expl[i] = explosive; b_fuse[i] = 0.0; b_root[i] = 0;
            IF (explosive) mdl = mdl_barrel; ELSE mdl = mdl_crate; END
            IF (mdl)
                b_ent[i] = centered(mdl, hy * 2.0, 0.0); b_root[i] = last_root;
                g3d_entity_set_position(b_ent[i], qx, qy, qz);
            ELSE
                b_ent[i] = g3d_entity_spawn(scene, 0, qx, qy, qz);
                g3d_entity_set_mesh(b_ent[i], cube); g3d_entity_set_scale(b_ent[i], hx * 2.0, hy * 2.0, hz * 2.0);
                IF (explosive) g3d_entity_set_material(b_ent[i], m_red); ELSE g3d_entity_set_material(b_ent[i], m_wood); END
            END
            b_mass[i] = 60.0 * hx * hy * hz * 8.0;
            IF (explosive AND mdl)
                b_body[i] = g3d_rigidbody_create_cylinder(qx, qy, qz, hx, hy, b_mass[i]);   // it rolls
            ELSE
                b_body[i] = g3d_rigidbody_create(qx, qy, qz, hx, hy, hz, b_mass[i]);
            END
            g3d_rigidbody_set_model_offset(b_body[i], 0.0, 0.0, 0.0);   // our models are centered (render_* = the middle)
            return i;
        END
    END
    return -1;
END

FUNCTION int drop_loose(int i)
BEGIN
    IF (b_root[i] > 0) g3d_model_despawn(b_root[i]); END
    g3d_entity_destroy(b_ent[i]); g3d_rigidbody_destroy(b_body[i]); b_used[i] = 0;
    return 1;
END

// a piece of debris thrown from (x,y,z); burning ones trail fire and soot for a while
FUNCTION int debris(float qx, float qy, float qz, float big, float speed, int mat, float burn)
PRIVATE int i; float a; float up; float sx; float sy; float sz; END
BEGIN
    FOR (i = 0; i < MAXD; i++)
        IF (NOT d_used[i])
            d_used[i] = 1; d_age[i] = 0.0; d_burn[i] = burn;
            sx = big * frand(0.5, 1.2); sy = big * frand(0.2, 0.6); sz = big * frand(0.5, 1.2);
            d_ent[i] = g3d_entity_spawn(scene, 0, qx, qy, qz);
            g3d_entity_set_mesh(d_ent[i], cube); g3d_entity_set_material(d_ent[i], mat); g3d_entity_set_scale(d_ent[i], sx, sy, sz);
            d_mass[i] = 40.0 * sx * sy * sz + 1.0;
            d_body[i] = g3d_rigidbody_create(qx, qy, qz, sx * 0.5, sy * 0.5, sz * 0.5, d_mass[i]);
            g3d_rigidbody_set_ccd(d_body[i], 1); g3d_rigidbody_set_model_offset(d_body[i], 0.0, 0.0, 0.0);
            a = frand(0.0, 360000.0); up = frand(0.35, 1.0);
            g3d_rigidbody_set_velocity(d_body[i], cos(a) * speed * (1.1 - up), speed * up, sin(a) * speed * (1.1 - up));
            g3d_rigidbody_set_angular_velocity(d_body[i], frand(-9.0, 9.0), frand(-9.0, 9.0), frand(-9.0, 9.0));
            return i;
        END
    END
    return -1;
END

// ---- the back wall: concrete blocks laid in a running bond, each one fixed until something knocks it out ----
FUNCTION int build_wall()
PRIVATE int r; float x0; float x1; float a; float b; END
BEGIN
    nw = 0;
    FOR (r = 0; r < WALL_ROWS; r++)
        x0 = -WALL_HALF - (r % 2) * WALL_BL * 0.5;                    // every other row shifted half a block
        WHILE (x0 < WALL_HALF AND nw < MAXW)
            a = x0; IF (a < -WALL_HALF) a = -WALL_HALF; END
            b = x0 + WALL_BL; IF (b > WALL_HALF) b = WALL_HALF; END
            w_x[nw] = (a + b) * 0.5; w_hx[nw] = (b - a) * 0.5; w_y[nw] = WALL_BH * (r + 0.5); w_row[nw] = r; w_state[nw] = 1;
            w_ent[nw] = g3d_entity_spawn(scene, 0, w_x[nw], w_y[nw], WALL_Z);
            g3d_entity_set_mesh(w_ent[nw], cube); g3d_entity_set_material(w_ent[nw], m_concrete);
            g3d_entity_set_scale(w_ent[nw], w_hx[nw] * 2.0 - 0.03, WALL_BH - 0.03, WALL_T);   // a thin dark joint between blocks
            w_body[nw] = g3d_rigidbody_create(w_x[nw], w_y[nw], WALL_Z, w_hx[nw], WALL_BH * 0.5, WALL_T * 0.5, 0.0);
            nw++;
            x0 = b;
        END
    END
    return nw;
END

// a block comes loose: its fixed body becomes a moving one (concrete: 2400 kg/m3), with dust and chips
FUNCTION int wall_free(int i, float vx, float vy, float vz)
PRIVATE float m; END
BEGIN
    IF (w_state[i] != 1) return 0; END
    g3d_rigidbody_destroy(w_body[i]);
    m = 2400.0 * w_hx[i] * 2.0 * WALL_BH * WALL_T;
    w_body[i] = g3d_rigidbody_create(w_x[i], w_y[i], WALL_Z, w_hx[i] - 0.015, WALL_BH * 0.5 - 0.015, WALL_T * 0.5, m);
    g3d_rigidbody_set_model_offset(w_body[i], 0.0, 0.0, 0.0);
    g3d_rigidbody_set_bounce(w_body[i], 0.05, 0.8);                       // concrete: hardly bounces, does not slide
    g3d_rigidbody_set_velocity(w_body[i], vx, vy, vz);
    IF (vx * vx + vy * vy + vz * vz > 1.0)
        g3d_rigidbody_set_angular_velocity(w_body[i], frand(-3.0, 3.0), frand(-2.0, 2.0), frand(-3.0, 3.0));
        g3d_fx_emit(0, 2, w_x[i], w_y[i], WALL_Z, vx * 0.15, 0.4, vz * 0.15, frand(2.0, 3.5), 0.8, 3.2, 0.45, 0.0, 0.0, 0.0, 0.0);
        IF (rand(0, 1) == 0) debris(w_x[i], w_y[i], WALL_Z, frand(0.12, 0.25), frand(4.0, 8.0), m_concrete, 0.0); END
    END
    w_state[i] = 2;
    return 1;
END

// blocks left with nothing under them fall
FUNCTION int wall_settle()
PRIVATE int i; int j; int held; int changed; END
BEGIN
    changed = 1;
    WHILE (changed)
        changed = 0;
        FOR (i = 0; i < nw; i++)
            IF (w_state[i] == 1 AND w_row[i] > 0)
                held = 0;
                FOR (j = 0; j < nw AND NOT held; j++)
                    IF (w_state[j] == 1 AND w_row[j] == w_row[i] - 1 AND abs(w_x[j] - w_x[i]) < w_hx[i] + w_hx[j] - 0.1) held = 1; END
                END
                IF (NOT held) wall_free(i, frand(-0.3, 0.3), 0.0, frand(-0.3, 0.3)); changed = 1; END
            END
        END
    END
    return 1;
END

// a blast at (x, y, z) knocks out the blocks closer than 'hitr', thrown away from it (faster the closer they are)
FUNCTION int wall_hit(float qx, float qy, float qz, float hitr, float speed)
PRIVATE int i; int n; float dx; float dy; float dz; float d; float sp; END
BEGIN
    FOR (i = 0; i < nw; i++)
        IF (w_state[i] == 1)
            dx = w_x[i] - qx; dy = w_y[i] - qy; dz = WALL_Z - qz;
            d = sqrt(dx * dx + dy * dy + dz * dz) + 0.01;
            IF (d < hitr * frand(0.93, 1.0))                            // a ragged edge, not a clean circle
                sp = speed * (0.35 + 0.65 * clamp((hitr - d) / (hitr * 0.12), 0.0, 1.0)) * frand(0.8, 1.15);
                wall_free(i, dx / d * sp, dy / d * sp + sp * 0.35, dz / d * sp);
                n++;
            END
        END
    END
    IF (n) wall_settle(); END
    return n;
END

// the blast wave: the closer, the harder (a change of speed, so heavy and light things fly alike)
FUNCTION int push(int body, float mass, float qx, float qy, float qz, float power, float scale)
PRIVATE float dx; float dy; float dz; float d; float k; END
BEGIN
    dx = g3d_rigidbody_x(body) - qx; dy = g3d_rigidbody_y(body) - qy; dz = g3d_rigidbody_z(body) - qz;
    d = sqrt(dx * dx + dy * dy + dz * dz);
    IF (d > 9.0 * power + 2.0 OR d < 0.01) return 0; END
    k = mass * scale * 14.0 * power / (1.0 + d * d * 0.15) / d;
    g3d_rigidbody_apply_impulse(body, dx * k, dy * k + k * d * 0.7, dz * k);
    g3d_rigidbody_set_angular_velocity(body, frand(-5.0, 5.0), frand(-5.0, 5.0), frand(-5.0, 5.0));
    return 1;
END

// one explosion: the engine does the fire, smoke, light and hot air; the game does what it breaks and throws
FUNCTION int blast(float qx, float qy, float qz, float power)
PRIVATE int i; int n; float dx; float dz; float d; END
BEGIN
    g3d_fx_explosion(qx, qy, qz, power);
    dx = qx - cam_x; dz = qz - cam_z; d = sqrt(dx * dx + dz * dz);
    shake += power * 0.45 / (1.0 + d * 0.06);
    FOR (i = 0; i < MAXB; i++)
        IF (b_used[i])
            push(b_body[i], b_mass[i], qx, qy, qz, power, 1.0);
            dx = g3d_rigidbody_x(b_body[i]) - qx; dz = g3d_rigidbody_z(b_body[i]) - qz;
            IF (b_expl[i] AND b_fuse[i] <= 0.0 AND dx * dx + dz * dz < 14.0 * power * power)
                b_fuse[i] = frand(0.25, 0.7);               // the next barrel goes off a moment later: a chain
            END
        END
    END
    FOR (i = 0; i < MAXD; i++) IF (d_used[i]) push(d_body[i], d_mass[i], qx, qy, qz, power, 0.5); END END
    FOR (i = 0; i < nw; i++) IF (w_state[i] == 2) push(w_body[i], 2400.0 * w_hx[i] * 2.0 * WALL_BH * WALL_T, qx, qy, qz, power, 0.4); END END
    wall_hit(qx, qy, qz, 0.9 * power + 0.6, 4.0 + power * 2.0);       // close enough, it knocks blocks out of the wall
    n = 2 + power * 4;
    FOR (i = 0; i < n; i++)
        IF (rand(0, 9) < 4) debris(qx, qy + 0.3, qz, frand(0.15, 0.35) * (0.6 + power * 0.4), frand(7.0, 14.0) * (0.7 + power * 0.15), m_char, frand(1.5, 3.5));
        ELSE debris(qx, qy + 0.3, qz, frand(0.1, 0.25) * (0.6 + power * 0.4), frand(5.0, 11.0), m_dark, 0.0); END
    END
    d = 2.6 * power + 0.6;                                                // scorch mark on the ground
    g3d_decal_add_round(qx, 0.03, qz, 0.0, frand(0.0, 360.0), d, d * frand(0.85, 1.15), 0.03, 0.025, 0.02, 0.9, 0.0);
    return 1;
END

// a burning rock thrown out by the comet's impact that lands on (x, y, z) after 'secs' seconds
FUNCTION int throw_rock(float qx, float qy, float qz, float secs)
PRIVATE int i; END
BEGIN
    i = debris(COMET_X1, COMET_Y1 + 3.0, COMET_Z1, frand(0.7, 1.2), 1.0, m_rock, secs + 1.5);
    IF (i < 0) return -1; END
    g3d_rigidbody_set_velocity(d_body[i], (qx - COMET_X1) / secs, (qy - COMET_Y1 - 3.0) / secs + 4.905 * secs, (qz - COMET_Z1) / secs);
    return i;
END

FUNCTION int clear_world()
PRIVATE int i; END
BEGIN
    FOR (i = 0; i < MAXB; i++) IF (b_used[i]) drop_loose(i); END END
    FOR (i = 0; i < MAXD; i++) IF (d_used[i]) g3d_entity_destroy(d_ent[i]); d_used[i] = 0; END END
    FOR (i = 0; i < np; i++) IF (p_ent[i] > 0) g3d_entity_destroy(p_ent[i]); END END
    FOR (i = 0; i < nm; i++) g3d_model_despawn(p_mdl[i]); END
    FOR (i = 0; i < nw; i++) g3d_entity_destroy(w_ent[i]); w_state[i] = 0; END nw = 0;
    np = 0; nm = 0; tanker = 0; cistern[0] = 0; cistern[1] = 0; comet = 0; comet_root = 0; comet_glow = 0.0;
    g3d_light_set_intensity(comet_light, 0.0);
    g3d_cloud_hole(0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0); hole_open = 0; hole_r = 0.0;
    g3d_rigidbody_clear(); g3d_fire_clear(); g3d_decal_clear(); g3d_fx_clear();
    return 1;
END

FUNCTION int build_world()
PRIVATE int i; int k; int e; float s; END
BEGIN
    // ground and the depot's back wall (also solid for the physics)
    prop(cube, m_ground, 0.0, -0.5, -4.0, 140.0, 1.0, 140.0);
    g3d_rigidbody_create(0.0, -0.5, -4.0, 70.0, 0.5, 70.0, 0.0);
    build_wall();
    FOR (i = 0; i < 6; i++)                                              // its pillars stay up
        prop(cube, m_concrete, -15.0 + i * 6.0, 2.2, -16.5, 0.5, 4.4, 0.5);
        g3d_rigidbody_create(-15.0 + i * 6.0, 2.2, -16.5, 0.25, 2.2, 0.25, 0.0);
    END
    // the big spherical tank on four legs (the sphere primitive has radius 1)
    tank[0] = prop(sphere, m_tank, 5.0, 5.2, -11.0, 3.2, 3.2, 3.2);
    tank[1] = prop(cube, m_steel, 3.0, 1.2, -13.0, 0.35, 2.6, 0.35);
    tank[2] = prop(cube, m_steel, 7.0, 1.2, -13.0, 0.35, 2.6, 0.35);
    tank[3] = prop(cube, m_steel, 3.0, 1.2, -9.0, 0.35, 2.6, 0.35);
    tank[4] = prop(cube, m_steel, 7.0, 1.2, -9.0, 0.35, 2.6, 0.35);
    tank_body = g3d_rigidbody_create_sphere(5.0, 5.2, -11.0, 3.2, 0.0);
    // street lamps along the front
    FOR (i = 0; i < 3; i++)
        prop(cube, m_dark, -12.0 + i * 12.0, 3.0, 4.5, 0.18, 6.0, 0.18);
        prop(cube, m_dark, -12.0 + i * 12.0, 6.0, 4.0, 0.3, 0.15, 1.2);
        e = prop(cube, m_lamp, -12.0 + i * 12.0, 5.9, 3.6, 0.35, 0.06, 0.5);
    END
    // big fuel tanks next to the sphere
    IF (mdl_cistern)
        FOR (i = 0; i < 2; i++)
            e = centered(mdl_cistern, 7.0, 0.0);
            g3d_entity_set_position(e, 12.5 - i * 22.5, 3.5, -12.5 + i * 1.0);
            IF (np < MAXP) p_ent[np] = e; np++; END
            p_mdl[nm] = last_root; nm++; cistern[i] = last_root;
            g3d_rigidbody_create(12.5 - i * 22.5, 3.5, -12.5 + i * 1.0, mb_hx * 7.0 / (mb_hy * 2.0), 3.5, mb_hz * 7.0 / (mb_hy * 2.0), 0.0);
        END
        cistern_glow = 0.0;
    END
    // the tanker, along X with its nose to +X (a rail wagon gets its track)
    IF (mdl_tanker)
        prop(cube, m_steel, -7.0, 0.09, -5.6, 44.0, 0.12, 0.1);
        prop(cube, m_steel, -7.0, 0.09, -4.4, 44.0, 0.12, 0.1);
        FOR (i = 0; i < 40; i++) prop(cube, m_wood, -28.0 + i * 1.05, 0.03, -5.0, 0.26, 0.08, 2.0); END
        // a heavy rigid body carries it: the blast can tip it over (the model turned 90 degrees hangs under it)
        e = centered(mdl_tanker, 3.6, 90000.0);
        IF (np < MAXP) p_ent[np] = e; np++; END
        p_mdl[nm] = last_root; nm++; tanker = last_root; tanker_glow = 0.0; wagon_fire = 0;
        wagon = prop(0, 0, -7.0, 1.8, -5.0, 1.0, 1.0, 1.0);
        g3d_entity_set_parent(e, wagon);
        s = 3.6 / (mb_hy * 2.0);
        wagon_body = g3d_rigidbody_create(-7.0, 1.8, -5.0, mb_hz * s, 1.8, mb_hx * s, 400.0);
        g3d_rigidbody_set_model_offset(wagon_body, 0.0, 0.0, 0.0);
        g3d_rigidbody_set_bounce(wagon_body, 0.05, 0.9);                    // heavy steel: no bounce, it does not slide
        g3d_rigidbody_set_damping(wagon_body, 0.05, 0.6);                   // ... nor keep spinning once it lies down
        g3d_entity_dent_prepare(tanker, "");
    ELSE
        truck[0] = prop(cube, m_dark, -7.0, 0.55, -5.0, 9.0, 0.5, 2.2);
        truck[1] = prop(cube, m_steel, -8.0, 2.0, -5.0, 6.4, 2.4, 2.4);
        truck[2] = prop(cube, m_cab, -2.7, 1.55, -5.0, 2.0, 2.3, 2.3);
        g3d_rigidbody_create(-7.0, 1.6, -5.0, 4.5, 1.6, 1.2, 0.0);
    END
    // fuel barrels in front, stacked 3-2-1 (two rows below), with crates around them
    FOR (k = 0; k < 3; k++)
        FOR (i = 0; i < 3 - k; i++)
            loose(-0.8 + i * 0.7 + k * 0.35, 0.5 + k * 1.0, 0.3, 0.32, 0.5, 0.32, 1);
            IF (k < 2) loose(-0.8 + i * 0.7 + k * 0.35, 0.5 + k * 1.0, -0.4, 0.32, 0.5, 0.32, 1); END
        END
    END
    FOR (k = 0; k < 2; k++)
        FOR (i = 0; i < 3 - k; i++)
            loose(2.6 + i * 0.95 + k * 0.47, 0.45 + k * 0.9, 0.0, 0.45, 0.45, 0.45, 0);
            loose(-4.6 + i * 0.95 + k * 0.47, 0.45 + k * 0.9, 1.2, 0.45, 0.45, 0.45, 0);
        END
    END
    loose(1.3, 0.5, 1.7, 0.32, 0.5, 0.32, 1);                            // a lone barrel: the first to go
    return 1;
END

PROCESS main()
PRIVATE
    int light; int i; int bench; int nf; int t0; int camera_mode; int key_c; int key_r;
    float t; float dt; float last; float a; float tx; float ty; float tz; float lx; float ly; float lz;
    float px; float py; float pz; int stage;
    float k; float cx; float cy; float cz; float vx; float vy; float vz; float ox; float oy; float oz; float d;
END
BEGIN
    set_mode(1280, 720, MODE_WINDOW);
    bench = atoi(getenv("EX_BENCH"));
    IF (bench) set_fps(0, 0); ELSE set_fps(60, 0); END

    scene = g3d_scene_create("explosions"); g3d_scene_set_active(scene);
    camera = g3d_camera_create(); g3d_camera_set_active(camera);
    g3d_camera_set_fov(camera, 55.0);

    // dusk: a dark blue sky with a warm glow on the horizon, a low sun and a thin haze that the fire lights up
    g3d_sky_set_gradient(0.06, 0.08, 0.18, 0.75, 0.38, 0.22);
    g3d_sky_enable(1);
    g3d_set_ambient_light(0.16, 0.16, 0.24, 1.0);
    g3d_set_hdr(1);
    g3d_set_shadows(1);
    g3d_set_ssao(1, 0.6, 1.0);
    g3d_set_bloom(1, 1.0, 0.7);
    g3d_set_lens(0.35, 0.04, 0.0);
    g3d_set_volumetric_fog(1, 0.006, 2.5, 0.25, 0.5);
    g3d_sky_set_low_clouds(0.85, CLOUD_BASE, CLOUD_THICK, 0.5);
    cube = g3d_primitive_cube();
    sphere = g3d_primitive_sphere(32);
    m_ground = g3d_material_create();   g3d_material_set_color(m_ground, 0.30, 0.28, 0.25, 1.0); g3d_material_set_roughness(m_ground, 0.95);
    m_concrete = g3d_material_create(); g3d_material_set_color(m_concrete, 0.55, 0.53, 0.50, 1.0); g3d_material_set_roughness(m_concrete, 0.9);
    m_red = g3d_material_create();      g3d_material_set_color(m_red, 0.70, 0.08, 0.05, 1.0); g3d_material_set_roughness(m_red, 0.45);
    m_wood = g3d_material_create();     g3d_material_set_color(m_wood, 0.50, 0.36, 0.20, 1.0); g3d_material_set_roughness(m_wood, 0.85);
    m_steel = g3d_material_create();    g3d_material_set_color(m_steel, 0.70, 0.71, 0.73, 1.0); g3d_material_set_metallic(m_steel, 0.6); g3d_material_set_roughness(m_steel, 0.5);
    m_tank = g3d_material_create();     g3d_material_set_color(m_tank, 0.78, 0.78, 0.75, 1.0); g3d_material_set_roughness(m_tank, 0.75);
    m_cab = g3d_material_create();      g3d_material_set_color(m_cab, 0.10, 0.25, 0.55, 1.0); g3d_material_set_metallic(m_cab, 0.5); g3d_material_set_roughness(m_cab, 0.4);
    m_dark = g3d_material_create();     g3d_material_set_color(m_dark, 0.12, 0.12, 0.13, 1.0); g3d_material_set_roughness(m_dark, 0.7);
    m_lamp = g3d_material_create();     g3d_material_set_color(m_lamp, 1.0, 0.8, 0.5, 1.0); g3d_material_set_emissive(m_lamp, 6.0, 3.2, 1.2);
    FOR (i = 0; i < 3; i++)                                             // sodium street lamps
        light = g3d_light_create(1, 1.0, 0.62, 0.30);
        g3d_light_set_position(light, -12.0 + i * 12.0, 5.6, 3.6);
        g3d_light_set_intensity(light, 3.0); g3d_light_set_range(light, 16.0);
    END
    light = g3d_light_create(G3D_LIGHT_DIRECTIONAL, 1.0, 0.55, 0.35);   // the low sun
    g3d_light_set_direction(light, 0.8, -0.22, -0.4);
    g3d_light_set_intensity(light, 0.9);
    m_rock = g3d_material_create();     g3d_material_set_color(m_rock, 0.22, 0.20, 0.19, 1.0); g3d_material_set_roughness(m_rock, 0.95);
    m_hot = g3d_material_create();      g3d_material_set_color(m_hot, 0.20, 0.18, 0.17, 1.0); g3d_material_set_roughness(m_hot, 0.95);
    comet_light = g3d_light_create(1, 1.0, 0.55, 0.25);                // the comet lights the depot as it comes down
    g3d_light_set_range(comet_light, 40.0); g3d_light_set_intensity(comet_light, 0.0);
    m_char = g3d_material_create();     g3d_material_set_color(m_char, 0.05, 0.045, 0.04, 1.0); g3d_material_set_roughness(m_char, 0.95);
    g3d_material_set_emissive(m_char, 0.35, 0.08, 0.0);                // still glowing hot

    mdl_crate = load_model("crate.glb"); mdl_barrel = load_model("barrel.glb"); mdl_tanker = load_model("tanker.glb"); mdl_cistern = load_model("cistern.glb");
    mdl_comet = load_model("comet.glb");
    g3d_jolt_ground(0);
    build_world();
    dt = 1.0 / 60.0;
    cam_x = 0.0; cam_z = 18.0;

    WHILE (NOT key(_ESC))
        t += dt;
        IF (key(_C)) IF (NOT key_c) camera_mode = 1 - camera_mode; END key_c = 1; ELSE key_c = 0; END
        IF ((key(_R) AND NOT key_r) OR t >= CYCLE)
            IF (bench AND t >= CYCLE) say("FPS " + (nf * 1000 / (get_timer() - t0))); exit(); END
            clear_world(); build_world(); t = 0.0; last = 0.0; stage = 0;
        END
        key_r = key(_R);
        IF (key(_SPACE) AND t - last > 0.35)
            blast(frand(-2.0, 2.0), 0.4, frand(-1.0, 1.5), frand(0.6, 1.2)); last = t;
        END

        // the script of the show: a comet comes down from the sky, tumbling and wrapped in fire, and hits the ground
        // behind the depot; its shock wave and the burning rocks it throws set everything off
        IF (stage == 0 AND t > COMET_T0)
            IF (mdl_comet)
                comet = centered(mdl_comet, COMET_SIZE, 0.0); comet_root = last_root;
                IF (np < MAXP) p_ent[np] = comet; np++; END
                p_mdl[nm] = comet_root; nm++;
            ELSE
                comet = prop(sphere, m_hot, 0.0, 0.0, 0.0, COMET_SIZE * 0.55, COMET_SIZE * 0.45, COMET_SIZE * 0.5);
            END
            stage = 1;
        END
        IF (stage == 1)
            k = (t - COMET_T0) / COMET_FALL;
            vx = (COMET_X1 - COMET_X0) / COMET_FALL; vy = (COMET_Y1 - COMET_Y0) / COMET_FALL; vz = (COMET_Z1 - COMET_Z0) / COMET_FALL;
            cx = COMET_X0 + vx * (t - COMET_T0); cy = COMET_Y0 + vy * (t - COMET_T0); cz = COMET_Z0 + vz * (t - COMET_T0);
            IF (k < 1.0)
                g3d_entity_set_position(comet, cx, cy, cz);
                g3d_entity_set_rotation(comet, t * 95000.0, t * 60000.0, t * 40000.0);
                g3d_light_set_position(comet_light, cx, cy, cz);
                g3d_light_set_intensity(comet_light, 8.0 + frand(0.0, 3.0));
                // fire wrapped around it: born on its surface, carried along at 85% of its speed (rv), so it streams back
                FOR (i = 0; i < 9; i++)
                    ox = frand(-1.0, 1.0); oy = frand(-1.0, 1.0); oz = frand(-1.0, 1.0); d = sqrt(ox * ox + oy * oy + oz * oz) + 0.01;
                    ox = ox / d * COMET_SIZE * 0.45; oy = oy / d * COMET_SIZE * 0.38; oz = oz / d * COMET_SIZE * 0.42;
                    g3d_fx_emit(5, 0, cx + ox, cy + oy, cz + oz, ox * 0.6, oy * 0.6, oz * 0.6, 0.5, COMET_SIZE * 0.3, COMET_SIZE * 0.65, 1.0, 0.0, vx * 0.85, vy * 0.85, vz * 0.85);
                END
                FOR (i = 0; i < 4; i++)                                   // tongues of flame stretched backwards
                    g3d_fx_emit(1, 0, cx + frand(-3.5, 3.5), cy + frand(-3.0, 3.0), cz + frand(-3.5, 3.5), -vx * 0.15, -vy * 0.15, -vz * 0.15,
                                0.4, COMET_SIZE * 0.3, COMET_SIZE * 0.15, 1.0, 2.5, vx * 0.85, vy * 0.85, vz * 0.85);
                END
                FOR (i = 0; i < 3; i++)                                   // a trail of black smoke left hanging in the sky
                    g3d_fx_emit(0, 1, cx - vx * 0.06 + frand(-2.0, 2.0), cy - vy * 0.06 + frand(-2.0, 2.0), cz - vz * 0.06 + frand(-2.0, 2.0),
                                frand(-0.6, 0.6), frand(0.0, 0.8), frand(-0.6, 0.6), 6.0, COMET_SIZE * 0.45, COMET_SIZE * 1.5, 0.85, 0.0, 0.0, 0.0, 0.0);
                END
                g3d_fx_emit(4, 2, cx, cy, cz, frand(-6.0, 6.0), frand(-6.0, 6.0), frand(-6.0, 6.0), 1.8, 0.12, 0.04, 1.0, 0.0, vx * 0.5, vy * 0.5, vz * 0.5);
                shake += 0.004 + k * 0.02;
                // it tears a hole through the clouds: from where it came in to where it is, widening, its edges glowing
                IF (cy < CLOUD_BASE + 1.8 * CLOUD_THICK)
                    IF (NOT hole_open) hole_x = cx; hole_y = cy + 8.0; hole_z = cz; hole_open = 1; hole_r = COMET_SIZE * 0.6; hole_heat = 1.0; END
                    IF (cy > CLOUD_BASE - 0.5 * CLOUD_THICK) hole_ex = cx; hole_ey = cy; hole_ez = cz; END
                    hole_r += dt * 9.0;
                    g3d_cloud_hole(0, hole_x, hole_y, hole_z, hole_ex, hole_ey - 6.0, hole_ez, hole_r, hole_heat);
                END
            ELSE                                                          // impact
                blast(COMET_X1, 1.0, COMET_Z1, 7.0);
                wall_hit(-2.5, 1.0, COMET_Z1, 26.4, 13.0);                    // the shock wave blows a hole in the wall towards us (where the tanks do not hide it)
                FOR (i = 0; i < 72; i++)                                  // a ring of dust racing out along the ground
                    a = i * 5000.0;
                    g3d_fx_emit(0, 0, COMET_X1 + cos(a) * 4.0, 0.8, COMET_Z1 + sin(a) * 4.0, cos(a) * 26.0, 1.0, sin(a) * 26.0,
                                2.4, 2.0, 7.0, 0.45, 0.0, 0.0, 0.0, 0.0);
                END
                g3d_entity_set_position(comet, COMET_X1, COMET_SIZE * 0.2, COMET_Z1);   // it stays half buried in its crater
                g3d_fire_add(COMET_X1 + 5.0, 0.05, COMET_Z1 + 2.0, 2.0); g3d_fire_add(COMET_X1 - 5.5, 0.05, COMET_Z1 - 1.0, 1.6);
                g3d_fire_add(COMET_X1, COMET_SIZE * 0.55, COMET_Z1, 2.2);
                IF (comet_root) g3d_entity_set_part_burnt(comet_root, "", 0.7); END
                comet_glow = 1.0; shake = 1.2;
                // the burning rocks it throws: three of them land where the show goes on, the rest anywhere
                rock_tank = throw_rock(5.0, 8.0, -11.0, 0.6);
                rock_wagon = throw_rock(-7.0, 3.6, -5.0, 1.4);
                rock_barrel = throw_rock(1.3, 1.0, 1.7, 2.2);
                FOR (i = 0; i < 12; i++) throw_rock(frand(-25.0, 25.0), 0.0, frand(-14.0, 8.0), frand(1.2, 3.0)); END
                stage = 2;
            END
        END
        IF (stage == 2 AND t > T_HIT + 0.3)                               // the shock wave reaches the depot
            FOR (i = 0; i < MAXB; i++)
                IF (b_used[i])
                    px = g3d_rigidbody_x(b_body[i]) - COMET_X1; pz = g3d_rigidbody_z(b_body[i]) - COMET_Z1; d = sqrt(px * px + pz * pz) + 0.01;
                    g3d_rigidbody_apply_impulse(b_body[i], b_mass[i] * px / d * 4.0, b_mass[i] * 2.5, b_mass[i] * pz / d * 4.0);
                END
            END
            shake += 0.7;
            stage = 3;
        END
        IF (stage == 3 AND t > T_HIT + 0.6)                               // a rock hits the big spherical tank
            blast(5.0, 5.2, -11.0, 4.5);
            wall_hit(5.0, 3.0, -11.0, 8.0, 9.0);                            // and knocks the wall behind it outwards
            FOR (i = 0; i < 5; i++) g3d_entity_destroy(tank[i]); END
            g3d_rigidbody_destroy(tank_body);
            FOR (i = 0; i < 16; i++) debris(5.0 + frand(-2.0, 2.0), 5.0 + frand(-1.0, 2.0), -11.0 + frand(-2.0, 2.0), frand(0.6, 1.3), frand(9.0, 20.0), m_char, frand(2.5, 5.0)); END
            FOR (i = 0; i < 2; i++)
                IF (cistern[i])
                    g3d_entity_dent(cistern[i], "", 5.0 + (7.5 - i * 22.5) * 0.6, 4.0, -11.5, 1.0 - i * 2.0, 0.0, -0.3, 2.5, 0.8, 0.6);
                    g3d_entity_set_part_burnt(cistern[i], "", 0.75 - i * 0.2);
                END
            END
            cistern_glow = 1.0;
            g3d_fire_add(5.0, 0.05, -11.0, 2.2); g3d_fire_add(2.5, 0.05, -9.0, 1.0); g3d_fire_add(7.5, 0.05, -12.5, 1.2);
            stage = 4;
        END
        IF (stage == 4 AND t > T_HIT + 1.4)                               // another one falls on the tanker
            blast(-7.5, 2.0, -5.0, 2.2);
            IF (tanker)
                g3d_entity_dent(tanker, "", -7.5, 3.6, -5.0, 0.0, -1.0, 0.3, 1.6, 0.5, 0.7);
                g3d_entity_dent(tanker, "", -9.5, 2.4, -6.2, 0.0, -0.2, 1.0, 1.4, 0.4, 0.6);
                g3d_entity_set_part_burnt(tanker, "", 0.9);
                tanker_glow = 1.0;
                g3d_rigidbody_set_velocity(wagon_body, 0.0, 6.0, 3.5);             // up and over, towards the camera
                g3d_rigidbody_set_angular_velocity(wagon_body, 1.7, 0.0, 0.0);
            ELSE
                FOR (i = 0; i < 3; i++) g3d_entity_set_material(truck[i], m_char); END
                g3d_fire_add(-8.0, 3.2, -5.0, 1.1); g3d_fire_add(-5.0, 3.2, -5.2, 0.7);
            END
            stage = 5;
        END
        IF (stage == 5 AND t > T_HIT + 1.9) blast(-10.5, 1.5, -4.2, 0.8); stage = 6; END
        IF (stage == 6 AND t > T_HIT + 2.2)                               // and another on the barrels: the chain starts
            FOR (i = MAXB - 1; i >= 0; i--) IF (b_used[i] AND b_expl[i]) b_fuse[i] = 0.01; BREAK; END END
            stage = 7;
        END
        IF (stage == 7 AND t > T_HIT + 2.5) blast(-4.5, 2.6, -5.6, 0.7); stage = 8; END
        IF (stage == 8 AND t > T_HIT + 3.4) blast(8.5, 1.0, -13.0, 2.0); stage = 9; END
        IF (stage == 9 AND t > T_HIT + 3.8) blast(1.0, 1.0, -9.0, 1.8); stage = 10; END
        IF (hole_open AND stage >= 2)                                      // the hole keeps opening a little and cools down
            IF (hole_r < 26.0) hole_r += dt * 3.0; END
            hole_heat -= dt * 0.25; IF (hole_heat < 0.0) hole_heat = 0.0; END
            g3d_cloud_hole(0, hole_x, hole_y, hole_z, hole_ex, hole_ey - 6.0, hole_ez, hole_r, hole_heat);
        END
        IF (comet_glow > 0.0)                                             // the rock cools down from white hot to dark
            comet_glow -= dt * 0.12;
            IF (comet_root)
                g3d_entity_set_part_emissive(comet_root, "", 3.0 * comet_glow * comet_glow, 0.9 * comet_glow * comet_glow * comet_glow, 0.15 * comet_glow * comet_glow * comet_glow * comet_glow);
            ELSE
                g3d_material_set_emissive(m_hot, 3.0 * comet_glow * comet_glow, 0.9 * comet_glow * comet_glow * comet_glow, 0.0);
            END
            g3d_light_set_position(comet_light, COMET_X1, 3.0, COMET_Z1);
            g3d_light_set_intensity(comet_light, 5.0 * comet_glow * comet_glow);
            IF (nf % 3 == 0) g3d_fx_emit(0, 1, COMET_X1 + frand(-1.5, 1.5), 3.0, COMET_Z1 + frand(-1.5, 1.5), 0.0, 1.5, 0.0, 5.0, 1.5, 6.0, 0.8, 0.0, 0.0, 0.0, 0.0); END
        END
        IF (tanker)                                                       // the wagon follows its body
            g3d_entity_follow_body(wagon, wagon_body);
            IF (stage >= 5 AND NOT wagon_fire AND t > T_HIT + 3.2)                 // where it ended up, it keeps burning
                px = g3d_rigidbody_x(wagon_body); py = g3d_rigidbody_y(wagon_body); pz = g3d_rigidbody_z(wagon_body);
                g3d_fire_add(px - 1.5, py + 0.6, pz, 1.1); g3d_fire_add(px + 2.0, py + 0.5, pz + 0.2, 0.7);
                wagon_fire = 1;
            END
        END
        IF (tanker AND tanker_glow > 0.0)                                 // the wreck cools down
            tanker_glow -= dt * 0.12;
            g3d_entity_set_part_emissive(tanker, "", 0.9 * tanker_glow * tanker_glow, 0.15 * tanker_glow * tanker_glow * tanker_glow, 0.0);
        END

        IF (cistern_glow > 0.0)
            cistern_glow -= dt * 0.15;
            FOR (i = 0; i < 2; i++) IF (cistern[i]) g3d_entity_set_part_emissive(cistern[i], "", 0.7 * cistern_glow * cistern_glow, 0.1 * cistern_glow * cistern_glow, 0.0); END END
        END

        // chained barrels
        FOR (i = 0; i < MAXB; i++)
            IF (b_used[i] AND b_fuse[i] > 0.0)
                b_fuse[i] -= dt;
                IF (b_fuse[i] <= 0.0)
                    px = g3d_rigidbody_x(b_body[i]); py = g3d_rigidbody_y(b_body[i]); pz = g3d_rigidbody_z(b_body[i]);
                    drop_loose(i);
                    blast(px, py, pz, frand(0.55, 0.85));
                END
            END
        END

        // physics, then every loose object goes where its body is (position and orientation)
        g3d_rigidbody_step(dt);
        FOR (i = 0; i < MAXB; i++)
            IF (b_used[i]) g3d_entity_follow_body(b_ent[i], b_body[i]); END
        END
        FOR (i = 0; i < nw; i++) IF (w_state[i] == 2) g3d_entity_follow_body(w_ent[i], w_body[i]); END END
        nf++;
        FOR (i = 0; i < MAXD; i++)
            IF (d_used[i])
                d_age[i] += dt;
                g3d_entity_follow_body(d_ent[i], d_body[i]);
                px = g3d_rigidbody_render_x(d_body[i]); py = g3d_rigidbody_render_y(d_body[i]); pz = g3d_rigidbody_render_z(d_body[i]);
                IF (d_age[i] < d_burn[i])                                  // burning debris: a trail of fire and soot
                    IF ((nf + i) % 2 == 0)
                        g3d_fx_emit(1, 0, px, py, pz, 0.0, 0.5, 0.0, 0.35, 0.6 - 0.3 * d_age[i] / d_burn[i], 0.2, 1.0, 0.0, 0.0, 0.0, 0.0);
                    END
                    IF ((nf + i) % 3 == 0)
                        g3d_fx_emit(0, 1, px, py + 0.2, pz, 0.0, 0.8, 0.0, 1.8, 0.5, 2.2, 0.5, 0.0, 0.0, 0.0, 0.0);
                    END
                END
            END
        END

        // camera: a slow sweep around the depot (or close to the barrels), shaken by the blasts
        IF (camera_mode == 0)
            a = 90000.0 + sin(t * 9000.0) * 22000.0;
            tx = cos(a) * 24.0; tz = -4.0 + sin(a) * 24.0; ty = 6.5;
            lx = 0.0; ly = 3.0; lz = -6.0;
        ELSE
            tx = -6.0; ty = 2.0; tz = 9.0; lx = 0.0; ly = 1.5; lz = 0.0;
        END
        IF (stage == 1)                                                  // look up at the comet while it falls
            lx += (cx - lx) * 0.3; ly += (cy - ly) * 0.4; lz += (cz - lz) * 0.3;
        END
        cam_x = tx; cam_z = tz;
        IF (shake > 1.2) shake = 1.2; END
        g3d_camera_set_position(camera, tx + frand(-1.0, 1.0) * shake, ty + frand(-1.0, 1.0) * shake, tz + frand(-1.0, 1.0) * shake * 0.5);
        g3d_camera_look_at(camera, lx + frand(-1.0, 1.0) * shake * 0.5, ly + frand(-1.0, 1.0) * shake * 0.5, lz, 0.0, 1.0, 0.0);
        shake *= 0.90;

        IF (bench AND nf == 1) t0 = get_timer(); END
        FRAME;
    END
    exit();
END
