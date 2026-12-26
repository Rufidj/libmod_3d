// quickstart.prg - a lit, rotating cube. ESC quits.
// BennuGD2:  bgdc quickstart.prg && bgdi quickstart.dcb
// BennuGD3:  bgd3c quickstart.prg && bgd3i quickstart.dcb3      (or bgd3c -t c for native C)
import "libmod_gfx";
import "libmod_input";
import "libmod_misc";
import "libmod_3d";

PROCESS main()
PRIVATE
    int scene; int camera; int light; int mesh; int material; int cube;
    float spin;
END
BEGIN
    set_mode(1280, 720, MODE_WINDOW);

    scene = g3d_scene_create("quickstart");
    g3d_scene_set_active(scene);

    camera = g3d_camera_create();
    g3d_camera_set_active(camera);
    g3d_camera_set_position(camera, 0.0, 2.0, 6.0);
    g3d_camera_look_at(camera, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0);

    g3d_sky_set_gradient(0.35, 0.55, 0.85, 0.85, 0.90, 0.97);   // a sky is required: it lights the scene
    g3d_sky_enable(1);
    g3d_set_ambient_light(0.3, 0.3, 0.35, 1.0);

    light = g3d_light_create(G3D_LIGHT_DIRECTIONAL, 1.0, 0.97, 0.9);
    g3d_light_set_direction(light, -0.5, -1.0, -0.4);
    g3d_light_set_intensity(light, 1.5);

    mesh = g3d_primitive_cube();
    material = g3d_material_create();
    g3d_material_set_color(material, 0.9, 0.3, 0.2, 1.0);
    g3d_material_set_roughness(material, 0.5);

    cube = g3d_entity_spawn(scene, 0, 0.0, 0.0, 0.0);        // scene, model id (0 = none), x, y, z
    g3d_entity_set_mesh(cube, mesh);
    g3d_entity_set_material(cube, material);

    g3d_entity_set_scale(cube, 1.5, 1.5, 1.5);

    WHILE (NOT key(_ESC))
        spin += 1.0;                                          // degrees
        g3d_entity_set_rotation(cube, spin * 300.0, spin * 1000.0, 0.0);   // millidegrees, like BennuGD angles
        FRAME;
    END
    exit();
END
