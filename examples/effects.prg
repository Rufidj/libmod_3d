// effects.prg - fire, smoke, sparks, embers and explosions. ESC quits.
// Keys: 1 wide view, 2 campfire, 3 burning wreck, 4 explosions, SPACE = an explosion now.
// BennuGD2:  bgdc effects.prg && bgdi effects.dcb
// BennuGD3:  bgd3c effects.prg && bgd3i effects.dcb3
// (FX_CAM=1..4 in the environment picks the starting view; FX_BENCH=1 runs unlimited and prints the fps.)
import "libmod_gfx";
import "libmod_input";
import "libmod_misc";
import "libmod_3d";

GLOBAL
    int camera;
END

PROCESS main()
PRIVATE
    int scene; int light; int cube; int mg; int mw; int md; int e; int i;
    int view; int bench; int nf; int t0;
    float t; float t_boom; float a; float sp;
END
BEGIN
    set_mode(1280, 720, MODE_WINDOW);
    bench = atoi(getenv("FX_BENCH"));
    IF (bench) set_fps(0, 0); ELSE set_fps(60, 0); END

    scene = g3d_scene_create("effects");
    g3d_scene_set_active(scene);
    camera = g3d_camera_create();
    g3d_camera_set_active(camera);

    g3d_sky_set_gradient(0.30, 0.48, 0.78, 0.80, 0.86, 0.95);   // a sky is required: it lights the scene
    g3d_sky_enable(1);
    g3d_set_ambient_light(0.35, 0.38, 0.45, 1.0);
    g3d_set_hdr(1);                                              // the hot cores of the flames bloom
    light = g3d_light_create(G3D_LIGHT_DIRECTIONAL, 1.0, 0.92, 0.80);
    g3d_light_set_direction(light, -0.6, -0.7, -0.3);
    g3d_light_set_intensity(light, 1.4);

    cube = g3d_primitive_cube();
    mg = g3d_material_create(); g3d_material_set_color(mg, 0.32, 0.30, 0.26, 1.0); g3d_material_set_roughness(mg, 0.95);
    mw = g3d_material_create(); g3d_material_set_color(mw, 0.10, 0.09, 0.09, 1.0); g3d_material_set_roughness(mw, 0.6);
    md = g3d_material_create(); g3d_material_set_color(md, 0.45, 0.32, 0.20, 1.0); g3d_material_set_roughness(md, 0.9);

    // ground
    e = g3d_entity_spawn(scene, 0, 0.0, -0.5, 0.0); g3d_entity_set_mesh(e, cube); g3d_entity_set_material(e, mg);
    g3d_entity_set_scale(e, 60.0, 1.0, 60.0);
    // campfire: four logs, the engine's fire (flames, light, smoke, embers, hot air) and a wall behind it
    FOR (i = 0; i < 4; i++)
        e = g3d_entity_spawn(scene, 0, 0.0, 0.08, 0.0); g3d_entity_set_mesh(e, cube); g3d_entity_set_material(e, md);
        g3d_entity_set_scale(e, 1.2, 0.16, 0.16); g3d_entity_set_rotation(e, 0, i * 45000, 0);
    END
    g3d_fire_add(0.0, 0.1, 0.0, 1.0);
    e = g3d_entity_spawn(scene, 0, -1.0, 1.5, -2.5); g3d_entity_set_mesh(e, cube); g3d_entity_set_material(e, mg);
    g3d_entity_set_scale(e, 5.0, 3.0, 0.4);
    // a wreck that burns
    e = g3d_entity_spawn(scene, 0, 6.0, 0.6, -2.0); g3d_entity_set_mesh(e, cube); g3d_entity_set_material(e, mw);
    g3d_entity_set_scale(e, 2.0, 1.2, 4.2);

    view = atoi(getenv("FX_CAM")); IF (view < 1 OR view > 4) view = 1; END
    set_view(view);

    WHILE (NOT key(_ESC))
        t += 1.0 / 60.0;
        IF (key(_1)) view = 1; set_view(1); END
        IF (key(_2)) view = 2; set_view(2); END
        IF (key(_3)) view = 3; set_view(3); END
        IF (key(_4)) view = 4; set_view(4); END

        // burning wreck: flames over the roof and black soot (type 1 = flame, type 0 palette 1 = soot)
        FOR (i = 0; i < 3; i++)
            g3d_fx_emit(1, 0, 6.0 + rand(-8, 8) / 10.0, 1.3, -2.0 + rand(-15, 15) / 10.0, rand(-3, 3) / 10.0, 1.5, rand(-3, 3) / 10.0,
                        0.7, 0.9, 0.5, 1.0, 0.0, 0.0, 0.0, 0.0);
        END
        g3d_fx_emit(0, 1, 6.0 + rand(-5, 5) / 10.0, 2.2, -2.0 + rand(-8, 8) / 10.0, 0.3, 2.2, 0.0,
                    4.0, 1.0, 4.5, 0.8, 0.0, 0.0, 0.0, 0.0);
        // tyre smoke to the left (type 0 palette 0 = white)
        IF (rand(0, 1) == 0)
            g3d_fx_emit(0, 0, -5.0 + rand(-5, 5) / 10.0, 0.3, 1.0, -0.6, 0.6, rand(-3, 3) / 10.0,
                        2.5, 0.6, 3.0, 0.6, 0.0, 0.0, 0.0, 0.0);
        END
        // a shower of sparks (type 2, stretched along their velocity)
        IF (rand(0, 3) == 0)
            a = rand(0, 360000);
            sp = rand(20, 60) / 10.0;
            g3d_fx_emit(2, 0, 3.0, 2.5, 2.0, cos(a) * sp, rand(10, 50) / 10.0, sin(a) * sp,
                        0.8, 0.06, 0.03, 1.0, 3.0, 0.0, 0.0, 0.0);
        END
        // explosions: one call does it all (flash light, fireball, soot, dust, sparks, embers, hot air)
        IF ((view == 4 AND t - t_boom > 3.0) OR key(_SPACE))
            IF (t - t_boom > 0.3) g3d_fx_explosion(-8.0, 0.3, -6.0, 1.5); t_boom = t; END
        END

        IF (bench)
            nf++;
            IF (nf == 120) t0 = get_timer(); END
            IF (nf == 720) say("FPS " + (600000 / (get_timer() - t0))); exit(); END
        END
        FRAME;
    END
    exit();
END

FUNCTION set_view(int v)
BEGIN
    SWITCH (v)
        CASE 2: g3d_camera_set_position(camera, 2.5, 1.6, 4.0);   g3d_camera_look_at(camera, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0); END
        CASE 3: g3d_camera_set_position(camera, 3.0, 2.5, 6.5);   g3d_camera_look_at(camera, 6.0, 2.0, -2.0, 0.0, 1.0, 0.0); END
        CASE 4: g3d_camera_set_position(camera, -8.0, 2.5, 3.0);  g3d_camera_look_at(camera, -8.0, 3.0, -6.0, 0.0, 1.0, 0.0); END
        DEFAULT: g3d_camera_set_position(camera, 0.0, 4.0, 14.0); g3d_camera_look_at(camera, 0.0, 2.0, -2.0, 0.0, 1.0, 0.0); END
    END
    return 0;
END
