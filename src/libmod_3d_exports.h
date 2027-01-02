/*
 * libmod_3d_exports.h - Function Exports for BennuGD2
 *
 * Defines the public API available to BennuGD scripts
 * Pattern follows libmod_ray_exports.h
 */

#ifndef __LIBMOD_3D_EXPORTS
#define __LIBMOD_3D_EXPORTS

#include "bgddl.h"

#if defined(__BGDC__) || !defined(__STATIC__)

#include "libmod_3d.h"

/* Constants exported */
DLCONSTANT __bgdexport( libmod_3d, constants_def )[] = {
    /* 3D */
    { "C_3D",                   TYPE_QWORD, C_3D},
#ifdef __BGD3__
    /* Platforms the engine supports and BennuGD3 does not define yet (same values as BennuGD2), so games
       that compare os_id with them compile the same in both. */
    { "OS_PS5",                 TYPE_QWORD, 1006},
    { "OS_WEB",                 TYPE_QWORD, 1007},
    { "OS_VITA",                TYPE_QWORD, 1008},
#endif

    /* id 0 in the destroy functions */
    {"ALL_CAMERA",          TYPE_INT,   0},
    {"ALL_LIGHT",           TYPE_INT,   0},
    {"ALL_ENTITY",          TYPE_INT,   0},
    {"ALL_MATERIAL",        TYPE_INT,   0},
    {"ALL_SCENE",           TYPE_INT,   0},
    {"ALL_SPRITE",          TYPE_INT,   0},
    {"ALL_ANIMATOR",        TYPE_INT,   0},
    {"ALL_CHAR",            TYPE_INT,   0},
    {"ALL_ROAD",            TYPE_INT,   0},
    {"ALL_COLLIDER_BOX",    TYPE_INT,   0},
    {"ALL_VEHICLE",         TYPE_INT,   0},
    {"ALL_RIGIDBODY",       TYPE_INT,   0},
    {"ALL_ROPE",            TYPE_INT,   0},
    {"ALL_CASCADE",         TYPE_INT,   0},
    {"ALL_NAV_AGENT",       TYPE_INT,   0},

    /* Light types */
    {"G3D_ROPE_GRABBABLE", TYPE_INT, 1},
    {"G3D_ROPE_SWING", TYPE_INT, 2},
    {"G3D_ROPE_FULL_TURN", TYPE_INT, 3},
    {"G3D_ROPE_CLIMBABLE", TYPE_INT, 4},
    {"G3D_ROPE_SOLID", TYPE_INT, 5},
    {"G3D_ROPE_PUSH_FORCE", TYPE_INT, 6},
    {"G3D_ROPE_MAX_ANGLE", TYPE_INT, 7},
    {"G3D_ROPE_CLIMB_SPEED", TYPE_INT, 8},
    {"G3D_ROPE_HANG_LENGTH", TYPE_INT, 9},
    {"G3D_ROPE_FLOOR", TYPE_INT, 10},
    {"G3D_ROPE_DAMPING", TYPE_INT, 11},
    {"G3D_ROPE_HEADING", TYPE_INT, 12},
    {"G3D_ROPE_FEET", TYPE_INT, 13},
    {"G3D_ROPE_HELD", TYPE_INT, 20},
    {"G3D_ROPE_LEVEL", TYPE_INT, 21},
    {"G3D_ROPE_ALONG", TYPE_INT, 22},
    {"G3D_ROPE_HAND_X", TYPE_INT, 23},
    {"G3D_ROPE_HAND_Y", TYPE_INT, 24},
    {"G3D_ROPE_HAND_Z", TYPE_INT, 25},
    {"G3D_ROPE_DOWN_X", TYPE_INT, 26},
    {"G3D_ROPE_DOWN_Y", TYPE_INT, 27},
    {"G3D_ROPE_DOWN_Z", TYPE_INT, 28},
    {"G3D_ROPE_ANGLE", TYPE_INT, 29},
    {"G3D_ROPE_SPIN", TYPE_INT, 30},
    {"G3D_ROPE_VX", TYPE_INT, 31},
    {"G3D_ROPE_VY", TYPE_INT, 32},
    {"G3D_ROPE_VZ", TYPE_INT, 33},
    {"G3D_ROPE_FACE", TYPE_INT, 34},
    {"G3D_ROPE_LEAN", TYPE_INT, 35},
    {"G3D_ROPE_HAND0_X", TYPE_INT, 36},
    {"G3D_ROPE_HAND0_Y", TYPE_INT, 37},
    {"G3D_ROPE_HAND0_Z", TYPE_INT, 38},
    {"G3D_ROPE_HAND1_X", TYPE_INT, 39},
    {"G3D_ROPE_HAND1_Y", TYPE_INT, 40},
    {"G3D_ROPE_HAND1_Z", TYPE_INT, 41},
    {"G3D_ROPE_HAND0_MOVE", TYPE_INT, 42},
    {"G3D_ROPE_HAND1_MOVE", TYPE_INT, 43},
    {"G3D_LIGHT_DIRECTIONAL",   TYPE_INT,   0},
    {"G3D_LIGHT_POINT",         TYPE_INT,   1},
    {"G3D_LIGHT_SPOT",          TYPE_INT,   2},

    /* CSUBTYPE values for C_3D processes */
    {"C3D_ENTITY",              TYPE_QWORD, 1},
    {"C3D_LIGHT",               TYPE_QWORD, 2},
    {"C3D_CAMERA",              TYPE_QWORD, 3},
    /* A scattered SPECIES (instanced vegetation). The process is not a tree: it is
       the whole forest of that species, drawn at once. */
    {"C3D_SCATTER",             TYPE_QWORD, 4},
    /* The whole water of the world: sea, lakes and rivers are ONE field, so the
       process is not "a lake" but the water. */
    {"C3D_WATER",               TYPE_QWORD, 5},

    /* 2D sprite in the 3D world (drawn characters/objects, HD-2D style): the
       process sets file/graph as in 2D and the engine plants it in the scene
       facing the camera. */
    {"C3D_SPRITE",              TYPE_QWORD, 6},
    /* A CLOTH (flag, curtain, awning): the process IS the cloth, and its wind is
       driven by the usual locals -- 'wind' the strength and target_x/y/z where it
       blows towards, as vegetation uses 'wind'. */
    {"C3D_CLOTH",               TYPE_QWORD, 7},
    /* A ROPE: the process IS the rope, with 'wind' and target_x/y/z like the cloth */
    {"C3D_ROPE",                TYPE_QWORD, 8},
    {"G3D_SPRITE_UPRIGHT",      TYPE_QWORD, 0},   /* upright (characters) */
    {"G3D_SPRITE_FACING",       TYPE_QWORD, 1},   /* fully facing (items, effects) */

    {"G3D_WLD_USABLE_OPEN",     TYPE_INT,   1},   /* G3D_WLD_USABLE: a door that opens */
    {"G3D_WLD_USABLE_CLOSE",    TYPE_INT,   2},   /* a door that shuts */
    {"G3D_WLD_USABLE_LIFT",     TYPE_INT,   3},   /* a platform */
    {"G3D_WLD_USABLE_CALL",     TYPE_INT,   4},   /* a landing door: calls the lift */
    {"G3D_WLD_USABLE_CABIN",    TYPE_INT,   5},   /* inside a lift */
    {"G3D_WLD_USABLE_SWITCH",   TYPE_INT,   6},   /* a switch */
    {"G3D_WLD_USABLE_LOCKED",   TYPE_INT,   7},   /* a door that needs a key the player lacks (G3D_MAP_LOCKED) */
    {"G3D_KEY_BLUE",            TYPE_INT,   1},   /* G3D_MAP_KEYS: the blue key (Quake's silver one) */
    {"G3D_KEY_YELLOW",          TYPE_INT,   2},   /* the yellow key (Quake's gold one) */
    {"G3D_KEY_RED",             TYPE_INT,   4},   /* the red key */
    {"G3D_WLD_OBJ_MODEL",       TYPE_INT,   1},   /* G3D_WLD_OBJECT_KIND: a model */
    {"G3D_WLD_OBJ_LIGHT",       TYPE_INT,   2},   /* a light */
    {"G3D_WLD_OBJ_FIRE",        TYPE_INT,   3},   /* a fire */
    {"G3D_WLD_OBJ_SMOKE",       TYPE_INT,   4},   /* a column of smoke */
    {"G3D_WLD_OBJ_ZONE",        TYPE_INT,   5},   /* a zone (G3D_WLD_ZONE_AT) */
    {"G3D_WLD_OBJ_DOOR",        TYPE_INT,   6},   /* a door made of a model, on a hinge */
    {"G3D_WLD_OBJ_SOUND",       TYPE_INT,   7},   /* a sound (G3D_WLD_SOUND_GAIN) */
    {"G3D_WLD_LIQUID_WATER",    TYPE_INT,   1},   /* G3D_WLD_LIQUID_AT: water */
    {"G3D_WLD_LIQUID_LAVA",     TYPE_INT,   2},   /* lava */
    {"G3D_WLD_LIQUID_ACID",     TYPE_INT,   3},   /* acid */
    {"G3D_WLD_ZONE_START",      TYPE_INT,   1},   /* what a zone does (G3D_WLD_OBJECT_ACTION): starts a tag */
    {"G3D_WLD_ZONE_MESSAGE",    TYPE_INT,   2},   /* shows its text (G3D_WLD_OBJECT_TEXT) */
    {"G3D_WLD_ZONE_TELEPORT",   TYPE_INT,   3},   /* sends to a flag */
    {"G3D_WLD_ZONE_EXIT",       TYPE_INT,   4},   /* leaves for another map (G3D_WLD_NEXT_MAP) */
    {NULL, 0, 0}
};

/* --------------------------------------------------------------------------- */
/* Local variables added to every process when libmod_3d is loaded             */

char * __bgdexport( libmod_3d, locals_def ) =
    "DOUBLE angle_x=0.0;\n"
    "DOUBLE angle_y=0.0;\n"
    "DOUBLE angle_z=0.0;\n"
//    "DOUBLE size_x=100.0;\n"
//    "DOUBLE size_y=100.0;\n"
    "DOUBLE size_z=100.0;\n"
    "INT entity=-1;\n"
    "DOUBLE target_x=0.0;\n"
    "DOUBLE target_y=0.0;\n"
    "DOUBLE target_z=0.0;\n"
    "DOUBLE fov=60.0;\n"
    "DOUBLE intensity=1.0;\n"
    "DOUBLE range=100.0;\n"
    "DOUBLE cone_angle=45.0;\n"
    /* Scattering (C3D_SCATTER): sway, distance at which it stops being drawn and
       whether it blocks the way. Like any other local, changing them in the LOOP
       only applies on the next FRAME. */
    "DOUBLE wind=0.0;\n"
    "DOUBLE draw_dist=0.0;\n"
    "INT solid=0;\n"
    /* Water (C3D_WATER). In a struct so as not to litter the local space of ALL
       processes with loose names -- plain 'foam' or 'speed' would clash with
       anything. */
    "STRUCT water\n"
    "   DOUBLE waves = 0.22;\n"
    "   DOUBLE wave_len = 9.0;\n"
    "   DOUBLE wave_speed = 1.1;\n"
    "   DOUBLE foam = 0.55;\n"
    "   DOUBLE surf = 0.9;\n"
    "   DOUBLE splash = 1.4;\n"
    /* The SIMULATION too: a drought or a storm are changing this on the fly, not
       recompiling. -1 = do not touch what is there. */
    "   DOUBLE evaporation = -1.0;\n"
    "   DOUBLE flow = -1.0;\n"
    "END\n"
    /* 2D sprite in the world (C3D_SPRITE). The graphic is chosen as in 2D with
       file/graph; this is only for sprite SHEETS: a single graphic split into
       cols x rows of which frame 'frame' is drawn. With cols = 0 the whole
       graphic is used (an FPG already has one graphic per frame). */
    "STRUCT sprite\n"
    "   INT cols = 0;\n"
    "   INT rows = 0;\n"
    "   INT frame = 0;\n"
    "END\n"
    ;

#endif

/* Forward declarations of BGD wrapper functions */
int64_t g3d_init_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_shutdown_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_render_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_set_active_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_spawn_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_despawn_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_position_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_rotation_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_scale_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_get_position_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_get_rotation_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_parent_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_shadow_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_material_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_alpha_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_xray_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_xray_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_blend_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_set_active_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_set_position_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_look_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_set_projection_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_set_fov_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_set_clip_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_load_gltf_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_unload_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_load_tr_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_tr_probe_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_gltf_set_recenter_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fbx_set_recenter_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_gltf_set_chunking_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_load_gltf_fractured_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_load_obj_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_load_wld_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_convert_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_load_wad_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wad_map_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wad_map_name_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wad_convert_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_load_build_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_build_map_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_build_map_name_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_build_convert_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_load_bsp_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_liquids_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_sky_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_map_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_map_name_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_find_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_value_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_entity_yaw_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_lights_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_load_map_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_feet_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_unload_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_liquid_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_liquid_surface_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_next_map_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_arrive_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_ride_turn_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_lightmaps_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_movers_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_movers_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_bsp_fire_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_floor_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_ceil_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_tag_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_use_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_mover_start_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_call_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_stop_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_stops_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_floor_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_dir_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_calls_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lift_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_usable_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_check_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_flag_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_flag_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_flag_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_floor_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_ceil_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_sky_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_lights_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_light_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_objects_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_objects_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_find_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_kind_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_tag_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_handle_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_name_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_text_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_action_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_path_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_liquid_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_next_map_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_leaving_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_dir_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_map_keys_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_map_locked_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_arrive_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_unload_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_liquid_surface_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_sound_gain_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_sound_pan_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_sound_active_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_sound_next_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_sound_play_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_object_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wld_zone_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_load_fbx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_mesh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_size_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_orient_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_anim_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_anim_duration_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_animate_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_animate_blend_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_set_entity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_find_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_play_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_speed_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_blend_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_mask_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_weight_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_time_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_finished_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_current_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_root_motion_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_root_dx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_root_dy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_root_dz_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_ik_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_ik_pole_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_look_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_aim_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_hand_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_ik_off_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_animate_all_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_rest_pose_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_pose_begin_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_pose_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_pose_apply_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_lock_root_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_collider_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collide_move_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collide_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collide_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collide_floor_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_raycast_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ray_hit_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ray_hit_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ray_hit_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ray_entity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_is_water_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_node_find_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_node_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_node_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_node_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_cx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_cy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_cz_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_hx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_hy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_hz_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_set_model_offset_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_spawn_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_screen_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_load_md3_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_texture_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_set_box_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_remove_box_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_ppu_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_anchor_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_billboard_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_cutout_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_shadow_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_dir_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_smooth_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_lit_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_snap_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sprite_set_cell_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_create_type_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_position_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_direction_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_intensity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_sun_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_range_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_cone_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_enable_shadow_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_light_set_shadow_quality_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_metallic_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_roughness_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_emissive_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_part_emissive_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_part_burnt_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_follow_body_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_part_turn_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_part_axis_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_dent_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_dent_reset_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_dent_prepare_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_enable_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_center_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_push_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_impulse_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_wake_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_foam_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_wake_set_style_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_dent_local_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_physics_body_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_physics_body_set_velocity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_physics_step_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_clear_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_ambient_light_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_fog_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_fog_sky_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_atmosphere_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_atmosphere_params_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sky_set_gradient_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sky_set_clouds_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sky_set_low_clouds_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sky_set_cloud_type_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloud_hole_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sky_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_sky_set_enabled_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mouse_capture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mouse_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mouse_dx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mouse_dy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_wireframe_mode_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_auto_relief_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_shadows_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_shadow_resolution_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_hdr_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_ibl_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_occlusion_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_smaa_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_fsr_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_taa_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_taa_blend_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_taa_reset_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_fsr3_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_dlss_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_dlss_model_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_auto_exposure_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_exposure_range_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_grading_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_lens_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_local_exposure_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_color_balance_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_lut_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_dof_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_motion_blur_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_volumetric_fog_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_volumetric_quality_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_volumetric_fog_noise_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_grass_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_grass_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_grass_params_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_grass_ground_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_grass_refresh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_grass_pusher_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_grass_trail_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_volumetric_fog_distance_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_volumetric_fog_light_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_fsr_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_output_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_render_width_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_render_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ibl_refresh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_exposure_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_bloom_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_tonemap_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_ssao_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_contact_shadows_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_terrain_detail_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_ssr_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_raytracing_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_raytracing_available_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_gpu_integrated_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_detail_cull_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_auto_lights_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_error_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_strict_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_check_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_sky_occlusion_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_log_level_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_ssr_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_underwater_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_ocean_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_field_max_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_tessellation_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_surf_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_surf_wave_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_curl_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_foam_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_splash_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_watersim_settle_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_watersim_add_source_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_watersim_set_viscosity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scatter_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scatter_group_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_draw_calls_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_triangles_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_culled_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_watersim_set_evaporation_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_caustics_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_inland_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_new_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_free_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_foam_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_ripples_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_styles_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_zone_circle_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_zone_box_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_style_zones_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_underwater_look_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_volume_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_volume_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fire_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fire_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_style_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_kind_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_add_file_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_level_at_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_surf_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_hull_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lake_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lake_add_r_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_river_begin_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_river_point_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_river_end_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lake_spill_level_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_waves_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_enabled_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_reflection_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_set_reflection_flip_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_ripple_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_add_ripple_source_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_clear_ripple_sources_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_water_splash_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fluid_block_reset_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_river_block_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_river_falls_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mirror_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mirror_set_flip_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mirror_set_tint_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mirror_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_mirror_set_distance_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_set_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_create_skinned_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_gpu_skin_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_lod_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_set_wind_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_set_alpha_cut_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_lod_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_lod_screen_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_impostor_screen_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_shadow_lod_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_world_rebase_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_init_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_load_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_load_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_load_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_unload_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_unload_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_unload_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_stream_loaded_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_worldgen_set_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_worldgen_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_worldgen_tile_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_worldgen_tile_free_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_set_distance_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_set_shadow_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_set_lod_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_instances_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scatter_model_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scatter_mesh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_add_box_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_piece_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_save_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_instantiate_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_prefab_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_terrain_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_water_level_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_floor_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_solid_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_blocked_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_worldsize_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_walk_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_walkx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_walky_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_voxterrain_walkz_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_has_spawn_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_spawn_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_spawn_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_spawn_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_player_radius_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_player_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_player_climb_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_pick_terrain_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_pick_entity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_pick_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_pick_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_pick_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_paint_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_paint_fill_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_paint_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_paint_get_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_paint_save_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_create_oriented_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_pin_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_set_wind_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_set_collider_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_clear_collider_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_set_capsule_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_set_way_out_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_set_pushes_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_push_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_push_capsule_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cloth_pin_move_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_set_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_get_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_set_model_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_set_piece_length_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_grab_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_hang_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_hang_push_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_release_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_node_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_node_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_animator_node_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_pin_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_pin_move_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_points_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_set_wind_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rope_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_set_style_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_set_launch_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_time_scale_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_get_time_scale_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_snow_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_hole_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_snow_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_rec_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_track_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_value_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_capture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_stop_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_recording_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_save_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_info_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_peek_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_start_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_length_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_frames_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_apply_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_get_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_replay_get_step_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_set_volume_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_set_obstacle_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_remove_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_cascade_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_add_river_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_set_foam_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_set_speed_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_waterfall_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_flow_set_clip_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fx_emit_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fx_explosion_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_heat_haze_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_jolt_ground_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_fx_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_decal_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_decal_add_round_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_decal_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_decal_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_set_sources_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_build_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_rebuild_area_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_ready_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_save_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_path_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_path_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_path_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_path_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_path_partial_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_nearest_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_random_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_random_near_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_raycast_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_point_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_point_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_point_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_add_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_remove_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_target_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_stop_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_teleport_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_set_speed_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_vx_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_vy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_vz_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_agent_state_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_nav_debug_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_debug_line_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_debug_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_set_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_wetness_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_puddle_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_wind_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_style_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_cover_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_weather_shelter_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_set_floor_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_set_origin_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_set_velocity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_set_rate_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_particles_set_style_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_cube_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_column_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_wedge_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_set_spawn_parent_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_free_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_planes_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_w_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_h_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_cell_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_lvl_links_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_sphere_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_plane_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_terrain_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_get_height_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_raise_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_hole_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_smooth_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_flatten_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_terrain_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scene_set_terrain_collider_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_zone_init_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_zone_load_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_zone_blocked_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_cliffs_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_primitive_mountain_bgd(INSTANCE *my, int64_t *params);
/* physics: collision + character controller */
int64_t g3d_char_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_move_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_jump_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_set_water_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_set_position_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_set_tuning_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_add_node_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_set_tangent_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_build_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_count_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_nodes_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_closed_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_length_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_yaw_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_width_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_surface_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_nearest_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_nearest_near_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_dist_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_offset_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_width_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_surface_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_on_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_near_yaw_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_show_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_set_ground_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_hide_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_entity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_road_set_color_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_grounded_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_physics_set_gravity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_add_box_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_camera_safe_distance_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_add_model_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_add_model_yaw_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_wall_ray_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ledge_set_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ledge_find_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ledge_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ledge_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_ledge_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_create_convex_model_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_scatter_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_zone_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_watersim_clear_sources_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_char_clear_all_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_update_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_set_geometry_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_set_tuning_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_yaw_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_pitch_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_roll_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_vehicle_speed_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_create_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_create_sphere_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_create_capsule_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_create_cylinder_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_create_convex_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_set_ccd_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_collider_add_mesh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_destroy_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_clear_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_step_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_apply_impulse_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_set_velocity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_set_bounce_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_grounded_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_set_angular_velocity_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_angle_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_angle_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_angle_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_render_x_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_render_y_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_rigidbody_render_z_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_entity_set_mesh_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_texture_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_map_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_parallax_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_world_uv_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_notile_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_translucency_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_material_set_outline_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_map_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_material_map_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_material_parallax_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_material_world_uv_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_material_notile_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_material_splat_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_set_terrain_rules_bgd(INSTANCE *my, int64_t *params);
int64_t g3d_model_submesh_material_bgd(INSTANCE *my, int64_t *params);

DLSYSFUNCS __bgdexport( libmod_3d, functions_exports )[] = {
    // FUNC("G3D_INIT", "II", TYPE_INT, g3d_init_bgd),
    // FUNC("G3D_SHUTDOWN", "", TYPE_INT, g3d_shutdown_bgd),
    // FUNC("G3D_RENDER", "I", TYPE_INT, g3d_render_bgd),
    /* 2D sprites in the 3D world */
    FUNC("G3D_SPRITE_CREATE", "IFFF", TYPE_INT, g3d_sprite_create_bgd),
    FUNC("G3D_SPRITE_DESTROY", "I", TYPE_INT, g3d_sprite_destroy_bgd),
    FUNC("G3D_SPRITE_SET_HEIGHT", "IF", TYPE_INT, g3d_sprite_set_height_bgd),
    FUNC("G3D_SPRITE_SET_PIXELS_PER_UNIT", "IF", TYPE_INT, g3d_sprite_set_ppu_bgd),
    FUNC("G3D_SPRITE_SET_ANCHOR", "IFF", TYPE_INT, g3d_sprite_set_anchor_bgd),
    FUNC("G3D_SPRITE_SET_BILLBOARD", "II", TYPE_INT, g3d_sprite_set_billboard_bgd),
    FUNC("G3D_SPRITE_SET_CUTOUT", "IF", TYPE_INT, g3d_sprite_set_cutout_bgd),
    FUNC("G3D_SPRITE_SET_SHADOW", "II", TYPE_INT, g3d_sprite_set_shadow_bgd),
    FUNC("G3D_SPRITE_DIR", "IFI", TYPE_INT, g3d_sprite_dir_bgd),
    FUNC("G3D_SPRITE_SET_SMOOTH", "II", TYPE_INT, g3d_sprite_set_smooth_bgd),
    FUNC("G3D_SPRITE_SET_LIT", "II", TYPE_INT, g3d_sprite_set_lit_bgd),
    FUNC("G3D_SPRITE_SET_SNAP", "II", TYPE_INT, g3d_sprite_set_snap_bgd),
    FUNC("G3D_SPRITE_SET_CELL", "IIIII", TYPE_INT, g3d_sprite_set_cell_bgd),
    FUNC("G3D_SCENE_CREATE", "S", TYPE_INT, g3d_scene_create_bgd),
    FUNC("G3D_SCENE_DESTROY", "I", TYPE_INT, g3d_scene_destroy_bgd),
    FUNC("G3D_SCENE_SET_ACTIVE", "I", TYPE_INT, g3d_scene_set_active_bgd),
    FUNC("G3D_ENTITY_SPAWN", "IIFFF", TYPE_INT, g3d_entity_spawn_bgd),
    FUNC("G3D_ENTITY_DESTROY", "I", TYPE_INT, g3d_entity_destroy_bgd),
    FUNC("G3D_MODEL_DESPAWN", "I", TYPE_INT, g3d_model_despawn_bgd),
    FUNC("G3D_ENTITY_SET_POSITION", "IFFF", TYPE_INT, g3d_entity_set_position_bgd),
    FUNC("G3D_ENTITY_SET_ROTATION", "IFFF", TYPE_INT, g3d_entity_set_rotation_bgd),
    FUNC("G3D_ENTITY_SET_SCALE", "IFFF", TYPE_INT, g3d_entity_set_scale_bgd),
    FUNC("G3D_ENTITY_GET_POSITION", "IPPP", TYPE_INT, g3d_entity_get_position_bgd),
    FUNC("G3D_ENTITY_GET_ROTATION", "IPPP", TYPE_INT, g3d_entity_get_rotation_bgd),
    FUNC("G3D_ENTITY_SET_PARENT", "II", TYPE_INT, g3d_entity_set_parent_bgd),
    FUNC("G3D_ENTITY_SET_SHADOW", "II", TYPE_INT, g3d_entity_set_shadow_bgd),
    FUNC("G3D_CAMERA_CREATE", "", TYPE_INT, g3d_camera_create_bgd),
    FUNC("G3D_CAMERA_DESTROY", "I", TYPE_INT, g3d_camera_free_bgd),
    FUNC("G3D_LIGHT_DESTROY", "I", TYPE_INT, g3d_light_destroy_bgd),
    FUNC("G3D_MATERIAL_DESTROY", "I", TYPE_INT, g3d_material_destroy_bgd),
    FUNC("G3D_CAMERA_SET_ACTIVE", "I", TYPE_INT, g3d_camera_set_active_bgd),
    FUNC("G3D_CAMERA_SET_POSITION", "IFFF", TYPE_INT, g3d_camera_set_position_bgd),
    FUNC("G3D_CAMERA_LOOK_AT", "IFFFFFF", TYPE_INT, g3d_camera_look_at_bgd),
    FUNC("G3D_CAMERA_SET_PROJECTION", "II", TYPE_INT, g3d_camera_set_projection_bgd),
    FUNC("G3D_CAMERA_SET_FOV", "IF", TYPE_INT, g3d_camera_set_fov_bgd),
    FUNC("G3D_CAMERA_SET_CLIP", "IFF", TYPE_INT, g3d_camera_set_clip_bgd),
    FUNC("G3D_LOAD_GLTF", "S", TYPE_INT, g3d_model_load_gltf_bgd),
    FUNC("G3D_MODEL_UNLOAD", "I", TYPE_INT, g3d_model_unload_bgd),
    FUNC("G3D_LOAD_TR", "S", TYPE_INT, g3d_load_tr_bgd),
    FUNC("G3D_TR_PROBE", "S", TYPE_INT, g3d_tr_probe_bgd),
    FUNC("G3D_GLTF_SET_RECENTER", "I", TYPE_INT, g3d_gltf_set_recenter_bgd),
    FUNC("G3D_FBX_SET_RECENTER", "I", TYPE_INT, g3d_fbx_set_recenter_bgd),
    FUNC("G3D_GLTF_SET_CHUNKING", "F", TYPE_INT, g3d_gltf_set_chunking_bgd),
    FUNC("G3D_LOAD_GLTF_FRACTURED", "S", TYPE_INT, g3d_model_load_gltf_fractured_bgd),
    FUNC("G3D_LOAD_OBJ", "S", TYPE_INT, g3d_model_load_obj_bgd),
    FUNC("G3D_LOAD_WLD", "SIF", TYPE_INT, g3d_load_wld_bgd),
    FUNC("G3D_WLD_CONVERT", "SSF", TYPE_INT, g3d_wld_convert_bgd),
    FUNC("G3D_LOAD_WAD", "SSS", TYPE_INT, g3d_load_wad_bgd),
    FUNC("G3D_WAD_MAP_COUNT", "SS", TYPE_INT, g3d_wad_map_count_bgd),
    FUNC("G3D_WAD_MAP_NAME", "SSI", TYPE_STRING, g3d_wad_map_name_bgd),
    FUNC("G3D_WAD_CONVERT", "SSSS", TYPE_INT, g3d_wad_convert_bgd),
    FUNC("G3D_LOAD_BUILD", "SS", TYPE_INT, g3d_load_build_bgd),
    FUNC("G3D_BUILD_MAP_COUNT", "S", TYPE_INT, g3d_build_map_count_bgd),
    FUNC("G3D_BUILD_MAP_NAME", "SI", TYPE_STRING, g3d_build_map_name_bgd),
    FUNC("G3D_BUILD_CONVERT", "SSS", TYPE_INT, g3d_build_convert_bgd),
    FUNC("G3D_LOAD_BSP", "SS", TYPE_INT, g3d_load_bsp_bgd),
    FUNC("G3D_BSP_LIQUIDS", "", TYPE_INT, g3d_bsp_liquids_bgd),
    FUNC("G3D_BSP_SKY_TEXTURE", "", TYPE_INT, g3d_bsp_sky_texture_bgd),
    FUNC("G3D_BSP_MAP_COUNT", "S", TYPE_INT, g3d_bsp_map_count_bgd),
    FUNC("G3D_BSP_MAP_NAME", "SI", TYPE_STRING, g3d_bsp_map_name_bgd),
    FUNC("G3D_BSP_ENTITY_COUNT", "", TYPE_INT, g3d_bsp_entity_count_bgd),
    FUNC("G3D_BSP_ENTITY_FIND", "SI", TYPE_INT, g3d_bsp_entity_find_bgd),
    FUNC("G3D_BSP_ENTITY_VALUE", "IS", TYPE_STRING, g3d_bsp_entity_value_bgd),
    FUNC("G3D_BSP_ENTITY_X", "I", TYPE_FLOAT, g3d_bsp_entity_x_bgd),
    FUNC("G3D_BSP_ENTITY_Y", "I", TYPE_FLOAT, g3d_bsp_entity_y_bgd),
    FUNC("G3D_BSP_ENTITY_Z", "I", TYPE_FLOAT, g3d_bsp_entity_z_bgd),
    FUNC("G3D_BSP_ENTITY_YAW", "I", TYPE_FLOAT, g3d_bsp_entity_yaw_bgd),
    FUNC("G3D_BSP_LIGHTS", "F", TYPE_INT, g3d_bsp_lights_bgd),
    FUNC("G3D_BSP_MOVERS", "I", TYPE_INT, g3d_bsp_movers_bgd),
    FUNC("G3D_BSP_MOVERS_CLEAR", "", TYPE_INT, g3d_bsp_movers_clear_bgd),
    FUNC("G3D_BSP_FIRE", "S", TYPE_INT, g3d_bsp_fire_bgd),
    FUNC("G3D_LOAD_MAP", "SS", TYPE_INT, g3d_load_map_bgd),
    FUNC("G3D_BSP_FEET", "", TYPE_FLOAT, g3d_bsp_feet_bgd),
    FUNC("G3D_BSP_UNLOAD", "", TYPE_INT, g3d_bsp_unload_bgd),
    FUNC("G3D_BSP_LIQUID_AT", "FFF", TYPE_INT, g3d_bsp_liquid_at_bgd),
    FUNC("G3D_BSP_LIQUID_SURFACE", "FFF", TYPE_FLOAT, g3d_bsp_liquid_surface_bgd),
    FUNC("G3D_BSP_NEXT_MAP", "", TYPE_STRING, g3d_bsp_next_map_bgd),
    FUNC("G3D_BSP_ARRIVE", "I", TYPE_INT, g3d_bsp_arrive_bgd),
    FUNC("G3D_BSP_RIDE_TURN", "I", TYPE_FLOAT, g3d_bsp_ride_turn_bgd),
    FUNC("G3D_BSP_LIGHTMAPS", "F", TYPE_INT, g3d_bsp_lightmaps_bgd),
    FUNC("G3D_WLD_FLAG_X", "I", TYPE_FLOAT, g3d_wld_flag_x_bgd),
    FUNC("G3D_WLD_FLAG_Y", "I", TYPE_FLOAT, g3d_wld_flag_y_bgd),
    FUNC("G3D_WLD_FLAG_Z", "I", TYPE_FLOAT, g3d_wld_flag_z_bgd),
    FUNC("G3D_WLD_FLOOR", "FF", TYPE_FLOAT, g3d_wld_floor_bgd),
    FUNC("G3D_WLD_CEIL", "FF", TYPE_FLOAT, g3d_wld_ceil_bgd),
    FUNC("G3D_WLD_FLOOR_AT", "FFF", TYPE_FLOAT, g3d_wld_floor_at_bgd),
    FUNC("G3D_WLD_CEIL_AT", "FFF", TYPE_FLOAT, g3d_wld_ceil_at_bgd),
    FUNC("G3D_WLD_TAG_AT", "FFF", TYPE_INT, g3d_wld_tag_at_bgd),
    FUNC("G3D_WLD_USE", "FFFF", TYPE_INT, g3d_wld_use_bgd),
    FUNC("G3D_WLD_MOVER_START", "I", TYPE_INT, g3d_wld_mover_start_bgd),
    FUNC("G3D_WLD_LIFT_CALL", "II", TYPE_INT, g3d_wld_lift_call_bgd),
    FUNC("G3D_WLD_LIFT_STOP", "I", TYPE_INT, g3d_wld_lift_stop_bgd),
    FUNC("G3D_WLD_LIFT_STOPS", "I", TYPE_INT, g3d_wld_lift_stops_bgd),
    FUNC("G3D_WLD_LIFT_FLOOR", "I", TYPE_INT, g3d_wld_lift_floor_bgd),
    FUNC("G3D_WLD_LIFT_DIR", "I", TYPE_INT, g3d_wld_lift_dir_bgd),
    FUNC("G3D_WLD_LIFT_CALLS", "I", TYPE_INT, g3d_wld_lift_calls_bgd),
    FUNC("G3D_WLD_LIFT_AT", "FFF", TYPE_INT, g3d_wld_lift_at_bgd),
    FUNC("G3D_WLD_USABLE", "FFFF", TYPE_INT, g3d_wld_usable_bgd),
    FUNC("G3D_WLD_CHECK", "SF", TYPE_INT, g3d_wld_check_bgd),
    FUNC("G3D_WLD_SKY_TEXTURE", "I", TYPE_INT, g3d_wld_sky_texture_bgd),
    FUNC("G3D_WLD_LIGHTS", "FFFF", TYPE_INT, g3d_wld_lights_bgd),
    FUNC("G3D_WLD_LIGHT_COUNT", "", TYPE_INT, g3d_wld_light_count_bgd),
    FUNC("G3D_WLD_OBJECTS", "I", TYPE_INT, g3d_wld_objects_bgd),
    FUNC("G3D_WLD_OBJECTS_CLEAR", "", TYPE_INT, g3d_wld_objects_clear_bgd),
    FUNC("G3D_WLD_OBJECT_COUNT", "", TYPE_INT, g3d_wld_object_count_bgd),
    FUNC("G3D_WLD_OBJECT_FIND", "S", TYPE_INT, g3d_wld_object_find_bgd),
    FUNC("G3D_WLD_OBJECT_KIND", "I", TYPE_INT, g3d_wld_object_kind_bgd),
    FUNC("G3D_WLD_OBJECT_TAG", "I", TYPE_INT, g3d_wld_object_tag_bgd),
    FUNC("G3D_WLD_OBJECT_HANDLE", "I", TYPE_INT, g3d_wld_object_handle_bgd),
    FUNC("G3D_WLD_OBJECT_NAME", "I", TYPE_STRING, g3d_wld_object_name_bgd),
    FUNC("G3D_WLD_OBJECT_TEXT", "I", TYPE_STRING, g3d_wld_object_text_bgd),
    FUNC("G3D_WLD_OBJECT_ACTION", "I", TYPE_INT, g3d_wld_object_action_bgd),
    FUNC("G3D_WLD_OBJECT_PATH", "I", TYPE_STRING, g3d_wld_object_path_bgd),
    FUNC("G3D_WLD_LIQUID_AT", "FFF", TYPE_INT, g3d_wld_liquid_at_bgd),
    FUNC("G3D_WLD_NEXT_MAP", "", TYPE_STRING, g3d_wld_next_map_bgd),
    FUNC("G3D_WLD_LEAVING", "", TYPE_INT, g3d_wld_leaving_bgd),
    FUNC("G3D_WLD_DIR", "", TYPE_STRING, g3d_wld_dir_bgd),
    FUNC("G3D_MAP_KEYS", "I", TYPE_INT, g3d_map_keys_bgd),
    FUNC("G3D_MAP_LOCKED", "", TYPE_INT, g3d_map_locked_bgd),
    FUNC("G3D_WLD_ARRIVE", "I", TYPE_INT, g3d_wld_arrive_bgd),
    FUNC("G3D_WLD_UNLOAD", "I", TYPE_INT, g3d_wld_unload_bgd),
    FUNC("G3D_WLD_LIQUID_SURFACE", "FFF", TYPE_FLOAT, g3d_wld_liquid_surface_bgd),
    FUNC("G3D_WLD_SOUND_GAIN", "I", TYPE_FLOAT, g3d_wld_sound_gain_bgd),
    FUNC("G3D_WLD_SOUND_PAN", "I", TYPE_FLOAT, g3d_wld_sound_pan_bgd),
    FUNC("G3D_WLD_SOUND_ACTIVE", "I", TYPE_INT, g3d_wld_sound_active_bgd),
    FUNC("G3D_WLD_SOUND_NEXT", "", TYPE_INT, g3d_wld_sound_next_bgd),
    FUNC("G3D_WLD_SOUND_PLAY", "I", TYPE_INT, g3d_wld_sound_play_bgd),
    FUNC("G3D_WLD_OBJECT_X", "I", TYPE_FLOAT, g3d_wld_object_x_bgd),
    FUNC("G3D_WLD_OBJECT_Y", "I", TYPE_FLOAT, g3d_wld_object_y_bgd),
    FUNC("G3D_WLD_OBJECT_Z", "I", TYPE_FLOAT, g3d_wld_object_z_bgd),
    FUNC("G3D_WLD_ZONE_AT", "FFF", TYPE_INT, g3d_wld_zone_at_bgd),
    FUNC("G3D_LOAD_FBX", "S", TYPE_INT, g3d_model_load_fbx_bgd),
    FUNC("G3D_MODEL_MESH", "I", TYPE_INT, g3d_model_mesh_bgd),
    FUNC("G3D_MODEL_TEXTURE", "I", TYPE_INT, g3d_model_texture_bgd),
    FUNC("G3D_MODEL_SUBMESH_COUNT", "I", TYPE_INT, g3d_model_submesh_count_bgd),
    FUNC("G3D_MODEL_HEIGHT", "I", TYPE_FLOAT, g3d_model_height_bgd),
    FUNC("G3D_MODEL_SIZE", "I", TYPE_FLOAT, g3d_model_size_bgd),
    FUNC("G3D_MODEL_ORIENT", "IFFF", TYPE_INT, g3d_model_orient_bgd),
    FUNC("G3D_MODEL_ANIM_COUNT", "I", TYPE_INT, g3d_model_anim_count_bgd),
    FUNC("G3D_MODEL_ANIM_DURATION", "II", TYPE_FLOAT, g3d_model_anim_duration_bgd),
    FUNC("G3D_MODEL_ANIMATE", "IIFI", TYPE_INT, g3d_model_animate_bgd),
    FUNC("G3D_MODEL_ANIMATE_BLEND", "IIFIFFI", TYPE_INT, g3d_model_animate_blend_bgd),
    FUNC("G3D_ANIMATOR_CREATE", "I", TYPE_INT, g3d_animator_create_bgd),
    FUNC("G3D_ANIMATOR_DESTROY", "I", TYPE_INT, g3d_animator_destroy_bgd),
    FUNC("G3D_ANIMATOR_SET_ENTITY", "II", TYPE_INT, g3d_animator_set_entity_bgd),
    FUNC("G3D_ANIMATOR_FIND", "IS", TYPE_INT, g3d_animator_find_bgd),
    FUNC("G3D_ANIMATOR_PLAY", "IIIFI", TYPE_INT, g3d_animator_play_bgd),
    FUNC("G3D_ANIMATOR_SPEED", "IIF", TYPE_INT, g3d_animator_speed_bgd),
    FUNC("G3D_ANIMATOR_BLEND", "IIIF", TYPE_INT, g3d_animator_blend_bgd),
    FUNC("G3D_ANIMATOR_MASK", "III", TYPE_INT, g3d_animator_mask_bgd),
    FUNC("G3D_ANIMATOR_WEIGHT", "IIFF", TYPE_INT, g3d_animator_weight_bgd),
    FUNC("G3D_ANIMATOR_UPDATE", "IF", TYPE_INT, g3d_animator_update_bgd),
    FUNC("G3D_ANIMATOR_TIME", "II", TYPE_FLOAT, g3d_animator_time_bgd),
    FUNC("G3D_ANIMATOR_FINISHED", "II", TYPE_INT, g3d_animator_finished_bgd),
    FUNC("G3D_ANIMATOR_CURRENT", "II", TYPE_INT, g3d_animator_current_bgd),
    FUNC("G3D_ANIMATOR_ROOT_MOTION", "II", TYPE_INT, g3d_animator_root_motion_bgd),
    FUNC("G3D_ANIMATOR_ROOT_DX", "I", TYPE_FLOAT, g3d_animator_root_dx_bgd),
    FUNC("G3D_ANIMATOR_ROOT_DY", "I", TYPE_FLOAT, g3d_animator_root_dy_bgd),
    FUNC("G3D_ANIMATOR_ROOT_DZ", "I", TYPE_FLOAT, g3d_animator_root_dz_bgd),
    FUNC("G3D_ANIMATOR_IK", "IIIFFFF", TYPE_INT, g3d_animator_ik_bgd),
    FUNC("G3D_ANIMATOR_IK_POLE", "IIFFF", TYPE_INT, g3d_animator_ik_pole_bgd),
    FUNC("G3D_ANIMATOR_LOOK_AT", "IIIFFFFF", TYPE_INT, g3d_animator_look_at_bgd),
    FUNC("G3D_ANIMATOR_AIM", "IIIFFFF", TYPE_INT, g3d_animator_aim_bgd),
    FUNC("G3D_ANIMATOR_HAND", "IIIFFFFFFFFFF", TYPE_INT, g3d_animator_hand_bgd),
    FUNC("G3D_ANIMATOR_IK_OFF", "II", TYPE_INT, g3d_animator_ik_off_bgd),
    FUNC("G3D_MODEL_ANIMATE_ALL", "IFI", TYPE_INT, g3d_model_animate_all_bgd),
    FUNC("G3D_MODEL_REST_POSE", "I", TYPE_INT, g3d_model_rest_pose_bgd),
    FUNC("G3D_MODEL_POSE_BEGIN", "I", TYPE_INT, g3d_model_pose_begin_bgd),
    FUNC("G3D_MODEL_POSE_ADD", "IIFI", TYPE_INT, g3d_model_pose_add_bgd),
    FUNC("G3D_MODEL_POSE_APPLY", "I", TYPE_INT, g3d_model_pose_apply_bgd),
    FUNC("G3D_MODEL_LOCK_ROOT", "II", TYPE_INT, g3d_model_lock_root_bgd),
    FUNC("G3D_ENTITY_SET_COLLIDER", "II", TYPE_INT, g3d_entity_set_collider_bgd),
    FUNC("G3D_COLLIDE_MOVE", "FFFFFFF", TYPE_INT, g3d_collide_move_bgd),
    FUNC("G3D_COLLIDE_X", "", TYPE_FLOAT, g3d_collide_x_bgd),
    FUNC("G3D_COLLIDE_Z", "", TYPE_FLOAT, g3d_collide_z_bgd),
    FUNC("G3D_COLLIDE_FLOOR", "FFFF", TYPE_FLOAT, g3d_collide_floor_bgd),
    FUNC("G3D_RAYCAST", "FFFFFFF", TYPE_FLOAT, g3d_raycast_bgd),
    FUNC("G3D_RAY_HIT_X", "", TYPE_FLOAT, g3d_ray_hit_x_bgd),
    FUNC("G3D_RAY_HIT_Y", "", TYPE_FLOAT, g3d_ray_hit_y_bgd),
    FUNC("G3D_RAY_HIT_Z", "", TYPE_FLOAT, g3d_ray_hit_z_bgd),
    FUNC("G3D_RAY_ENTITY", "", TYPE_INT, g3d_ray_entity_bgd),
    FUNC("G3D_MODEL_SUBMESH", "II", TYPE_INT, g3d_model_submesh_bgd),
    FUNC("G3D_MODEL_SUBMESH_TEXTURE", "II", TYPE_INT, g3d_model_submesh_texture_bgd),
    FUNC("G3D_MODEL_SUBMESH_IS_WATER", "II", TYPE_INT, g3d_model_submesh_is_water_bgd),
    FUNC("G3D_MODEL_NODE_FIND", "IS", TYPE_INT, g3d_model_node_find_bgd),
    FUNC("G3D_MODEL_NODE_X", "II", TYPE_FLOAT, g3d_model_node_x_bgd),
    FUNC("G3D_MODEL_NODE_Y", "II", TYPE_FLOAT, g3d_model_node_y_bgd),
    FUNC("G3D_MODEL_NODE_Z", "II", TYPE_FLOAT, g3d_model_node_z_bgd),
    FUNC("G3D_MODEL_SUBMESH_CX", "II", TYPE_FLOAT, g3d_model_submesh_cx_bgd),
    FUNC("G3D_MODEL_SUBMESH_CY", "II", TYPE_FLOAT, g3d_model_submesh_cy_bgd),
    FUNC("G3D_MODEL_SUBMESH_CZ", "II", TYPE_FLOAT, g3d_model_submesh_cz_bgd),
    FUNC("G3D_MODEL_SUBMESH_HX", "II", TYPE_FLOAT, g3d_model_submesh_hx_bgd),
    FUNC("G3D_MODEL_SUBMESH_HY", "II", TYPE_FLOAT, g3d_model_submesh_hy_bgd),
    FUNC("G3D_MODEL_SUBMESH_HZ", "II", TYPE_FLOAT, g3d_model_submesh_hz_bgd),
    FUNC("G3D_MODEL_SPAWN", "IIFFFFF", TYPE_INT, g3d_model_spawn_bgd),
    FUNC("G3D_SCREEN_CREATE", "IFFFFFFII", TYPE_INT, g3d_screen_create_bgd),
    FUNC("G3D_LOAD_MD3", "S", TYPE_INT, g3d_model_load_md3_bgd),
    FUNC("G3D_LOAD_TEXTURE", "S", TYPE_INT, g3d_texture_load_bgd),
    FUNC("G3D_LIGHT_CREATE", "IFFF", TYPE_INT, g3d_light_create_bgd),
    /* Overload without color: color_r/g/b sets it through the hook. */
    FUNC("G3D_LIGHT_CREATE", "I", TYPE_INT, g3d_light_create_type_bgd),
    FUNC("G3D_LIGHT_SET_POSITION", "IFFF", TYPE_INT, g3d_light_set_position_bgd),
    FUNC("G3D_LIGHT_SET_DIRECTION", "IFFF", TYPE_INT, g3d_light_set_direction_bgd),
    FUNC("G3D_LIGHT_SET_INTENSITY", "IF", TYPE_INT, g3d_light_set_intensity_bgd),
    FUNC("G3D_LIGHT_SET_COLOR", "IFFF", TYPE_INT, g3d_light_set_color_bgd),
    FUNC("G3D_SET_SUN", "F", TYPE_INT, g3d_set_sun_bgd),
    FUNC("G3D_LIGHT_SET_RANGE", "IF", TYPE_INT, g3d_light_set_range_bgd),
    FUNC("G3D_LIGHT_SET_CONE", "IF", TYPE_INT, g3d_light_set_cone_bgd),
    FUNC("G3D_LIGHT_ENABLE_SHADOW", "II", TYPE_INT, g3d_light_enable_shadow_bgd),
    FUNC("G3D_LIGHT_SET_SHADOW_QUALITY", "II", TYPE_INT, g3d_light_set_shadow_quality_bgd),
    FUNC("G3D_MATERIAL_CREATE", "", TYPE_INT, g3d_material_create_bgd),
    FUNC("G3D_MATERIAL_SET_COLOR", "IFFFF", TYPE_INT, g3d_material_set_color_bgd),
    FUNC("G3D_MATERIAL_SET_METALLIC", "IF", TYPE_INT, g3d_material_set_metallic_bgd),
    FUNC("G3D_MATERIAL_SET_ROUGHNESS", "IF", TYPE_INT, g3d_material_set_roughness_bgd),
    FUNC("G3D_MATERIAL_SET_EMISSIVE", "IFFF", TYPE_INT, g3d_material_set_emissive_bgd),
    FUNC("G3D_MATERIAL_SET_LAVA", "IF", TYPE_INT, g3d_material_set_lava_bgd),
    FUNC("G3D_ENTITY_SET_PART_EMISSIVE", "ISFFF", TYPE_INT, g3d_entity_set_part_emissive_bgd),
    FUNC("G3D_ENTITY_SET_PART_BURNT", "ISF", TYPE_INT, g3d_entity_set_part_burnt_bgd),
    FUNC("G3D_ENTITY_FOLLOW_BODY", "II", TYPE_INT, g3d_entity_follow_body_bgd),
    FUNC("G3D_ENTITY_SET_PART_TURN", "ISFF", TYPE_INT, g3d_entity_set_part_turn_bgd),
    FUNC("G3D_ENTITY_SET_PART_AXIS", "ISFFFFFFF", TYPE_INT, g3d_entity_set_part_axis_bgd),
    FUNC("G3D_ENTITY_DENT", "ISFFFFFFFFF", TYPE_INT, g3d_entity_dent_bgd),
    FUNC("G3D_ENTITY_DENT_RESET", "I", TYPE_INT, g3d_entity_dent_reset_bgd),
    FUNC("G3D_ENTITY_DENT_PREPARE", "IS", TYPE_INT, g3d_entity_dent_prepare_bgd),
    FUNC("G3D_ENTITY_DENT_LOCAL", "ISFFFFFFFFF", TYPE_INT, g3d_entity_dent_local_bgd),
    FUNC("G3D_PHYSICS_BODY_CREATE", "IIFF", TYPE_INT, g3d_physics_body_create_bgd),
    FUNC("G3D_PHYSICS_BODY_SET_VELOCITY", "IFFF", TYPE_INT, g3d_physics_body_set_velocity_bgd),
    FUNC("G3D_PHYSICS_STEP", "F", TYPE_INT, g3d_physics_step_bgd),
    FUNC("G3D_SET_CLEAR_COLOR", "FFFF", TYPE_INT, g3d_set_clear_color_bgd),
    FUNC("G3D_SET_AMBIENT_LIGHT", "FFFF", TYPE_INT, g3d_set_ambient_light_bgd),
    FUNC("G3D_SET_FOG", "IFFFFF", TYPE_INT, g3d_set_fog_bgd),
    FUNC("G3D_SET_FOG_SKY", "F", TYPE_INT, g3d_set_fog_sky_bgd),
    FUNC("G3D_SET_ATMOSPHERE", "I", TYPE_INT, g3d_set_atmosphere_bgd),
    FUNC("G3D_ATMOSPHERE_PARAMS", "FFF", TYPE_INT, g3d_atmosphere_params_bgd),
    FUNC("G3D_SKY_SET_GRADIENT", "FFFFFF", TYPE_INT, g3d_sky_set_gradient_bgd),
    FUNC("G3D_SKY_SET_CLOUDS", "FF", TYPE_INT, g3d_sky_set_clouds_bgd),
    FUNC("G3D_SKY_SET_LOW_CLOUDS", "FFFF", TYPE_INT, g3d_sky_set_low_clouds_bgd),
    FUNC("G3D_SKY_SET_CLOUD_TYPE", "FF", TYPE_INT, g3d_sky_set_cloud_type_bgd),
    FUNC("G3D_CLOUD_HOLE", "IFFFFFFFF", TYPE_INT, g3d_cloud_hole_bgd),
    FUNC("G3D_CHAR_CREATE", "FFFFF", TYPE_INT, g3d_char_create_bgd),
    FUNC("G3D_CHAR_DESTROY", "I", TYPE_INT, g3d_char_destroy_bgd),
    FUNC("G3D_CHAR_MOVE", "IFF", TYPE_INT, g3d_char_move_bgd),
    FUNC("G3D_CHAR_JUMP", "IF", TYPE_INT, g3d_char_jump_bgd),
    FUNC("G3D_CHAR_SET_WATER", "IIF", TYPE_INT, g3d_char_set_water_bgd),
    FUNC("G3D_CHAR_UPDATE", "IF", TYPE_INT, g3d_char_update_bgd),
    FUNC("G3D_CHAR_SET_POSITION", "IFFF", TYPE_INT, g3d_char_set_position_bgd),
    FUNC("G3D_CHAR_SET_PUSH", "IF", TYPE_INT, g3d_char_set_push_bgd),
    FUNC("G3D_CHAR_SET_TUNING", "IFF", TYPE_INT, g3d_char_set_tuning_bgd),
    FUNC("G3D_CHAR_X", "I", TYPE_FLOAT, g3d_char_x_bgd),
    FUNC("G3D_CHAR_Y", "I", TYPE_FLOAT, g3d_char_y_bgd),
    FUNC("G3D_CHAR_Z", "I", TYPE_FLOAT, g3d_char_z_bgd),
    FUNC("G3D_CHAR_GROUNDED", "I", TYPE_INT, g3d_char_grounded_bgd),
    FUNC("G3D_ROAD_CREATE", "I", TYPE_INT, g3d_road_create_bgd),
    FUNC("G3D_ROAD_DESTROY", "I", TYPE_INT, g3d_road_destroy_bgd),
    FUNC("G3D_ROAD_CLEAR", "", TYPE_INT, g3d_road_clear_bgd),
    FUNC("G3D_ROAD_ADD_NODE", "IFFFFFIFI", TYPE_INT, g3d_road_add_node_bgd),
    FUNC("G3D_ROAD_SET_TANGENT", "IIFF", TYPE_INT, g3d_road_set_tangent_bgd),
    FUNC("G3D_ROAD_BUILD", "I", TYPE_INT, g3d_road_build_bgd),
    FUNC("G3D_ROAD_COUNT", "", TYPE_INT, g3d_road_count_bgd),
    FUNC("G3D_ROAD_NODES", "I", TYPE_INT, g3d_road_nodes_bgd),
    FUNC("G3D_ROAD_CLOSED", "I", TYPE_INT, g3d_road_closed_bgd),
    FUNC("G3D_ROAD_LENGTH", "I", TYPE_FLOAT, g3d_road_length_bgd),
    FUNC("G3D_ROAD_X", "IF", TYPE_FLOAT, g3d_road_x_bgd),
    FUNC("G3D_ROAD_Y", "IF", TYPE_FLOAT, g3d_road_y_bgd),
    FUNC("G3D_ROAD_Z", "IF", TYPE_FLOAT, g3d_road_z_bgd),
    FUNC("G3D_ROAD_YAW", "IF", TYPE_FLOAT, g3d_road_yaw_bgd),
    FUNC("G3D_ROAD_WIDTH", "IF", TYPE_FLOAT, g3d_road_width_bgd),
    FUNC("G3D_ROAD_SURFACE", "IF", TYPE_INT, g3d_road_surface_bgd),
    FUNC("G3D_ROAD_NEAREST", "FF", TYPE_INT, g3d_road_nearest_bgd),
    FUNC("G3D_ROAD_NEAREST_NEAR", "IFFFF", TYPE_INT, g3d_road_nearest_near_bgd),
    FUNC("G3D_ROAD_NEAR_DIST", "", TYPE_FLOAT, g3d_road_near_dist_bgd),
    FUNC("G3D_ROAD_NEAR_OFFSET", "", TYPE_FLOAT, g3d_road_near_offset_bgd),
    FUNC("G3D_ROAD_NEAR_Y", "", TYPE_FLOAT, g3d_road_near_y_bgd),
    FUNC("G3D_ROAD_NEAR_WIDTH", "", TYPE_FLOAT, g3d_road_near_width_bgd),
    FUNC("G3D_ROAD_NEAR_SURFACE", "", TYPE_INT, g3d_road_near_surface_bgd),
    FUNC("G3D_ROAD_NEAR_ON", "", TYPE_INT, g3d_road_near_on_bgd),
    FUNC("G3D_ROAD_NEAR_YAW", "", TYPE_FLOAT, g3d_road_near_yaw_bgd),
    FUNC("G3D_ROAD_SHOW", "II", TYPE_INT, g3d_road_show_bgd),
    FUNC("G3D_ROAD_SET_GROUND", "II", TYPE_INT, g3d_road_set_ground_bgd),
    FUNC("G3D_ROAD_HIDE", "I", TYPE_INT, g3d_road_hide_bgd),
    FUNC("G3D_ROAD_ENTITY", "II", TYPE_INT, g3d_road_entity_bgd),
    FUNC("G3D_ROAD_SET_COLOR", "IFFF", TYPE_INT, g3d_road_set_color_bgd),
    FUNC("G3D_PHYSICS_SET_GRAVITY", "F", TYPE_INT, g3d_physics_set_gravity_bgd),
    FUNC("G3D_COLLIDER_ADD_BOX", "FFFFFF", TYPE_INT, g3d_collider_add_box_bgd),
    FUNC("G3D_CAMERA_SAFE_DISTANCE", "FFFFFFFF", TYPE_FLOAT, g3d_camera_safe_distance_bgd),
    FUNC("G3D_COLLIDER_CLEAR", "", TYPE_INT, g3d_collider_clear_bgd),
    /* undo what a scene built before building the next one */
    FUNC("G3D_SCATTER_CLEAR", "", TYPE_INT, g3d_scatter_clear_bgd),
    FUNC("G3D_ZONE_CLEAR", "", TYPE_INT, g3d_zone_clear_bgd),
    FUNC("G3D_WATERSIM_CLEAR_SOURCES", "", TYPE_INT, g3d_watersim_clear_sources_bgd),
    FUNC("G3D_CHAR_CLEAR_ALL", "", TYPE_INT, g3d_char_clear_all_bgd),
    FUNC("G3D_COLLIDER_SET_BOX", "IFFFFFF", TYPE_INT, g3d_collider_set_box_bgd),
    FUNC("G3D_COLLIDER_REMOVE_BOX", "I", TYPE_INT, g3d_collider_remove_box_bgd),
    FUNC("G3D_VEHICLE_CREATE", "FFFF", TYPE_INT, g3d_vehicle_create_bgd),
    FUNC("G3D_VEHICLE_DESTROY", "I", TYPE_INT, g3d_vehicle_destroy_bgd),
    FUNC("G3D_VEHICLE_UPDATE", "IFFFF", TYPE_INT, g3d_vehicle_update_bgd),
    FUNC("G3D_VEHICLE_SET_GEOMETRY", "IFFF", TYPE_INT, g3d_vehicle_set_geometry_bgd),
    FUNC("G3D_VEHICLE_SET_TUNING", "IFFFFF", TYPE_INT, g3d_vehicle_set_tuning_bgd),
    FUNC("G3D_VEHICLE_X", "I", TYPE_FLOAT, g3d_vehicle_x_bgd),
    FUNC("G3D_VEHICLE_Y", "I", TYPE_FLOAT, g3d_vehicle_y_bgd),
    FUNC("G3D_VEHICLE_Z", "I", TYPE_FLOAT, g3d_vehicle_z_bgd),
    FUNC("G3D_VEHICLE_YAW", "I", TYPE_FLOAT, g3d_vehicle_yaw_bgd),
    FUNC("G3D_VEHICLE_PITCH", "I", TYPE_FLOAT, g3d_vehicle_pitch_bgd),
    FUNC("G3D_VEHICLE_ROLL", "I", TYPE_FLOAT, g3d_vehicle_roll_bgd),
    FUNC("G3D_VEHICLE_SPEED", "I", TYPE_FLOAT, g3d_vehicle_speed_bgd),
    FUNC("G3D_RIGIDBODY_CREATE", "FFFFFFF", TYPE_INT, g3d_rigidbody_create_bgd),
    FUNC("G3D_RIGIDBODY_CREATE_SPHERE", "FFFFF", TYPE_INT, g3d_rigidbody_create_sphere_bgd),
    FUNC("G3D_RIGIDBODY_CREATE_CAPSULE", "FFFFFF", TYPE_INT, g3d_rigidbody_create_capsule_bgd),
    FUNC("G3D_RIGIDBODY_CREATE_CYLINDER", "FFFFFF", TYPE_INT, g3d_rigidbody_create_cylinder_bgd),
    FUNC("G3D_RIGIDBODY_CREATE_CONVEX", "FFFIIFF", TYPE_INT, g3d_rigidbody_create_convex_bgd),
    FUNC("G3D_RIGIDBODY_SET_CCD", "II", TYPE_INT, g3d_rigidbody_set_ccd_bgd),
    FUNC("G3D_COLLIDER_ADD_MESH", "IIFFFF", TYPE_INT, g3d_collider_add_mesh_bgd),
    /* the whole model at once: exact mesh (static) or hull (moving) */
    FUNC("G3D_COLLIDER_ADD_MODEL", "IFFFF", TYPE_INT, g3d_collider_add_model_bgd),
    FUNC("G3D_COLLIDER_ADD_MODEL_YAW", "IFFFFF", TYPE_INT, g3d_collider_add_model_yaw_bgd),
    FUNC("G3D_WALL_RAY", "FFFFFFF", TYPE_FLOAT, g3d_wall_ray_bgd),
    FUNC("G3D_LEDGE_SET", "FFF", TYPE_INT, g3d_ledge_set_bgd),
    FUNC("G3D_LEDGE_FIND", "FFFFFF", TYPE_INT, g3d_ledge_find_bgd),
    FUNC("G3D_LEDGE_X", "", TYPE_FLOAT, g3d_ledge_x_bgd),
    FUNC("G3D_LEDGE_Y", "", TYPE_FLOAT, g3d_ledge_y_bgd),
    FUNC("G3D_LEDGE_Z", "", TYPE_FLOAT, g3d_ledge_z_bgd),
    FUNC("G3D_RIGIDBODY_CREATE_CONVEX_MODEL", "FFFIFF", TYPE_INT, g3d_rigidbody_create_convex_model_bgd),
    FUNC("G3D_RIGIDBODY_DESTROY", "I", TYPE_INT, g3d_rigidbody_destroy_bgd),
    FUNC("G3D_RIGIDBODY_CLEAR", "", TYPE_INT, g3d_rigidbody_clear_bgd),
    FUNC("G3D_RIGIDBODY_STEP", "F", TYPE_INT, g3d_rigidbody_step_bgd),
    FUNC("G3D_RIGIDBODY_APPLY_IMPULSE", "IFFF", TYPE_INT, g3d_rigidbody_apply_impulse_bgd),
    FUNC("G3D_RIGIDBODY_SET_VELOCITY", "IFFF", TYPE_INT, g3d_rigidbody_set_velocity_bgd),
    FUNC("G3D_RIGIDBODY_SET_DAMPING", "IFF", TYPE_INT, g3d_rigidbody_set_damping_bgd),
    FUNC("G3D_RIGIDBODY_APPLY_ANGULAR_IMPULSE", "IFFF", TYPE_INT, g3d_rigidbody_apply_angular_impulse_bgd),
    FUNC("G3D_RIGIDBODY_SET_UPRIGHT", "IF", TYPE_INT, g3d_rigidbody_set_upright_bgd),
    FUNC("G3D_RIGIDBODY_SET_BUOYANCY", "IFF", TYPE_INT, g3d_rigidbody_set_buoyancy_bgd),
    FUNC("G3D_RIGIDBODY_SET_BOUNCE", "IFF", TYPE_INT, g3d_rigidbody_set_bounce_bgd),
    FUNC("G3D_RIGIDBODY_X", "I", TYPE_FLOAT, g3d_rigidbody_x_bgd),
    FUNC("G3D_RIGIDBODY_Y", "I", TYPE_FLOAT, g3d_rigidbody_y_bgd),
    FUNC("G3D_RIGIDBODY_Z", "I", TYPE_FLOAT, g3d_rigidbody_z_bgd),
    FUNC("G3D_RIGIDBODY_GROUNDED", "I", TYPE_INT, g3d_rigidbody_grounded_bgd),
    FUNC("G3D_RIGIDBODY_SET_ANGULAR_VELOCITY", "IFFF", TYPE_INT, g3d_rigidbody_set_angular_velocity_bgd),
    FUNC("G3D_RIGIDBODY_ANGLE_X", "I", TYPE_FLOAT, g3d_rigidbody_angle_x_bgd),
    FUNC("G3D_RIGIDBODY_ANGLE_Y", "I", TYPE_FLOAT, g3d_rigidbody_angle_y_bgd),
    FUNC("G3D_RIGIDBODY_ANGLE_Z", "I", TYPE_FLOAT, g3d_rigidbody_angle_z_bgd),
    FUNC("G3D_RIGIDBODY_RENDER_X", "I", TYPE_FLOAT, g3d_rigidbody_render_x_bgd),
    FUNC("G3D_RIGIDBODY_RENDER_Y", "I", TYPE_FLOAT, g3d_rigidbody_render_y_bgd),
    FUNC("G3D_RIGIDBODY_RENDER_Z", "I", TYPE_FLOAT, g3d_rigidbody_render_z_bgd),
    FUNC("G3D_RIGIDBODY_SET_MODEL_OFFSET", "IFFF", TYPE_INT, g3d_rigidbody_set_model_offset_bgd),
    FUNC("G3D_SKY_SET_TEXTURE", "I", TYPE_INT, g3d_sky_set_texture_bgd),
    FUNC("G3D_SKY_ENABLE", "I", TYPE_INT, g3d_sky_set_enabled_bgd),
    FUNC("G3D_MOUSE_CAPTURE", "I", TYPE_INT, g3d_mouse_capture_bgd),
    FUNC("G3D_MOUSE_UPDATE", "", TYPE_INT, g3d_mouse_update_bgd),
    FUNC("G3D_MOUSE_DX", "", TYPE_INT, g3d_mouse_dx_bgd),
    FUNC("G3D_MOUSE_DY", "", TYPE_INT, g3d_mouse_dy_bgd),
    FUNC("G3D_SET_WIREFRAME_MODE", "I", TYPE_INT, g3d_set_wireframe_mode_bgd),
    FUNC("G3D_SET_SHADOWS", "I", TYPE_INT, g3d_set_shadows_bgd),
    FUNC("G3D_SET_SHADOW_RESOLUTION", "I", TYPE_INT, g3d_set_shadow_resolution_bgd),
    FUNC("G3D_SET_HDR", "I", TYPE_INT, g3d_set_hdr_bgd),
    FUNC("G3D_SET_IBL", "IF", TYPE_INT, g3d_set_ibl_bgd),
    FUNC("G3D_SET_OCCLUSION", "I", TYPE_INT, g3d_set_occlusion_bgd),
    FUNC("G3D_SET_SMAA", "I", TYPE_INT, g3d_set_smaa_bgd),
    FUNC("G3D_SET_FSR", "IFF", TYPE_INT, g3d_set_fsr_bgd),
    FUNC("G3D_SET_TAA", "I", TYPE_INT, g3d_set_taa_bgd),
    FUNC("G3D_TAA_BLEND", "F", TYPE_INT, g3d_taa_blend_bgd),
    FUNC("G3D_TAA_RESET", "", TYPE_INT, g3d_taa_reset_bgd),
    FUNC("G3D_SET_FSR3", "IFF", TYPE_INT, g3d_set_fsr3_bgd),
    FUNC("G3D_SET_DLSS", "II", TYPE_INT, g3d_set_dlss_bgd),
    FUNC("G3D_SET_DLSS_MODEL", "I", TYPE_INT, g3d_set_dlss_model_bgd),
    FUNC("G3D_SET_AUTO_EXPOSURE", "IFF", TYPE_INT, g3d_set_auto_exposure_bgd),
    FUNC("G3D_SET_EXPOSURE_RANGE", "FF", TYPE_INT, g3d_set_exposure_range_bgd),
    FUNC("G3D_SET_GRADING", "FFFF", TYPE_INT, g3d_set_grading_bgd),
    FUNC("G3D_SET_LENS", "FFF", TYPE_INT, g3d_set_lens_bgd),
    FUNC("G3D_SET_LOCAL_EXPOSURE", "IFF", TYPE_INT, g3d_set_local_exposure_bgd),
    FUNC("G3D_SET_COLOR_BALANCE", "FFFFFFF", TYPE_INT, g3d_set_color_balance_bgd),
    FUNC("G3D_SET_LUT", "SF", TYPE_INT, g3d_set_lut_bgd),
    FUNC("G3D_SET_DOF", "IFFF", TYPE_INT, g3d_set_dof_bgd),
    FUNC("G3D_SET_MOTION_BLUR", "IF", TYPE_INT, g3d_set_motion_blur_bgd),
    FUNC("G3D_SET_VOLUMETRIC_FOG", "IFFFF", TYPE_INT, g3d_set_volumetric_fog_bgd),
    FUNC("G3D_SET_VOLUMETRIC_FOG_NOISE", "FFFF", TYPE_INT, g3d_set_volumetric_fog_noise_bgd),
    FUNC("G3D_SET_VOLUMETRIC_QUALITY", "II", TYPE_INT, g3d_set_volumetric_quality_bgd),
    FUNC("G3D_SET_GRASS", "IFFF", TYPE_INT, g3d_set_grass_bgd),
    FUNC("G3D_GRASS_COLOR", "FFFFFF", TYPE_INT, g3d_grass_color_bgd),
    FUNC("G3D_GRASS_PARAMS", "FFFF", TYPE_INT, g3d_grass_params_bgd),
    FUNC("G3D_GRASS_GROUND", "IF", TYPE_INT, g3d_grass_ground_bgd),
    FUNC("G3D_GRASS_REFRESH", "", TYPE_INT, g3d_grass_refresh_bgd),
    FUNC("G3D_GRASS_PUSHER", "IF", TYPE_INT, g3d_grass_pusher_bgd),
    FUNC("G3D_GRASS_TRAIL", "F", TYPE_INT, g3d_grass_trail_bgd),
    FUNC("G3D_SET_VOLUMETRIC_FOG_DISTANCE", "F", TYPE_INT, g3d_set_volumetric_fog_distance_bgd),
    FUNC("G3D_SET_VOLUMETRIC_FOG_LIGHT", "FFF", TYPE_INT, g3d_set_volumetric_fog_light_bgd),
    FUNC("G3D_SET_FSR_HEIGHT", "IIF", TYPE_INT, g3d_set_fsr_height_bgd),
    FUNC("G3D_SET_OUTPUT", "III", TYPE_INT, g3d_set_output_bgd),
    FUNC("G3D_RENDER_WIDTH", "", TYPE_INT, g3d_render_width_bgd),
    FUNC("G3D_RENDER_HEIGHT", "", TYPE_INT, g3d_render_height_bgd),
    FUNC("G3D_IBL_REFRESH", "", TYPE_INT, g3d_ibl_refresh_bgd),
    FUNC("G3D_SET_EXPOSURE", "F", TYPE_INT, g3d_set_exposure_bgd),
    FUNC("G3D_SET_BLOOM", "IFF", TYPE_INT, g3d_set_bloom_bgd),
    FUNC("G3D_SET_TONEMAP", "I", TYPE_INT, g3d_set_tonemap_bgd),
    FUNC("G3D_SET_SSAO", "IFF", TYPE_INT, g3d_set_ssao_bgd),
    FUNC("G3D_SET_CONTACT_SHADOWS", "IF", TYPE_INT, g3d_set_contact_shadows_bgd),
    FUNC("G3D_SET_TERRAIN_DETAIL", "FFF", TYPE_INT, g3d_set_terrain_detail_bgd),
    FUNC("G3D_SET_SSR", "IFF", TYPE_INT, g3d_set_ssr_bgd),
    FUNC("G3D_WATER_SET_SSR", "IF", TYPE_INT, g3d_water_set_ssr_bgd),
    FUNC("G3D_SET_UNDERWATER", "IFFFF", TYPE_INT, g3d_set_underwater_bgd),
    FUNC("G3D_WATER_SET_OCEAN", "FFF", TYPE_INT, g3d_water_set_ocean_bgd),
    FUNC("G3D_WATER_SET_FIELD_MAX", "I", TYPE_INT, g3d_water_set_field_max_bgd),
    FUNC("G3D_WATER_SET_TESSELLATION", "I", TYPE_INT, g3d_water_set_tessellation_bgd),
    /* beach waves: intensity, length (in depth), speed, run-up */
    FUNC("G3D_WATER_SET_SURF", "FFFF", TYPE_INT, g3d_water_set_surf_bgd),
    FUNC("G3D_WATER_SET_CURL", "F", TYPE_INT, g3d_water_set_curl_bgd),
    FUNC("G3D_WATER_SET_SURF_WAVE", "FF", TYPE_INT, g3d_water_set_surf_wave_bgd),
    FUNC("G3D_WATER_SET_FOAM", "FF", TYPE_INT, g3d_water_set_foam_bgd),
    FUNC("G3D_WATER_SET_SPLASH", "FF", TYPE_INT, g3d_water_set_splash_bgd),
    FUNC("G3D_WATERSIM_SETTLE", "F", TYPE_INT, g3d_watersim_settle_bgd),
    FUNC("G3D_WATERSIM_ADD_SOURCE", "FFF", TYPE_INT, g3d_watersim_add_source_bgd),
    FUNC("G3D_WATERSIM_SET_VISCOSITY", "F", TYPE_INT, g3d_watersim_set_viscosity_bgd),
    FUNC("G3D_SCATTER_LOAD", "SF", TYPE_INT, g3d_scatter_load_bgd),
    FUNC("G3D_SCATTER_GROUP", "S", TYPE_INT, g3d_scatter_group_bgd),
    FUNC("G3D_DRAW_CALLS", "", TYPE_INT, g3d_draw_calls_bgd),
    FUNC("G3D_TRIANGLES", "", TYPE_INT, g3d_triangles_bgd),
    FUNC("G3D_CULLED", "", TYPE_INT, g3d_culled_bgd),
    FUNC("G3D_WATERSIM_SET_EVAPORATION", "F", TYPE_INT, g3d_watersim_set_evaporation_bgd),
    FUNC("G3D_WATER_SET_CAUSTICS", "F", TYPE_INT, g3d_water_set_caustics_bgd),
    FUNC("G3D_WATER_SET_INLAND", "F", TYPE_INT, g3d_water_set_inland_bgd),
    FUNC("G3D_WATER_STYLE_CREATE", "", TYPE_INT, g3d_water_style_new_bgd),
    FUNC("G3D_WATER_STYLE_DESTROY", "I", TYPE_INT, g3d_water_style_free_bgd),
    FUNC("G3D_WATER_STYLE_SET_COLOR", "IFFFFFFF", TYPE_INT, g3d_water_style_color_bgd),
    FUNC("G3D_WATER_STYLE_SET_FOAM", "IF", TYPE_INT, g3d_water_style_foam_bgd),
    FUNC("G3D_WATER_STYLE_SET_RIPPLES", "IFF", TYPE_INT, g3d_water_style_ripples_bgd),
    FUNC("G3D_WATER_STYLE_SET_TEXTURE", "ISS", TYPE_INT, g3d_water_style_texture_bgd),
    FUNC("G3D_WATER_SET_STYLES", "III", TYPE_INT, g3d_water_set_styles_bgd),
    FUNC("G3D_WATER_STYLE_ZONE", "IFFFF", TYPE_INT, g3d_water_style_zone_circle_bgd),
    FUNC("G3D_WATER_STYLE_ZONE_RECT", "IFFFFF", TYPE_INT, g3d_water_style_zone_box_bgd),
    FUNC("G3D_WATER_STYLE_CLEAR_ZONES", "", TYPE_INT, g3d_water_style_zones_clear_bgd),
    FUNC("G3D_WATER_SET_UNDERWATER_LOOK", "FF", TYPE_INT, g3d_water_set_underwater_look_bgd),
    FUNC("G3D_WATER_VOLUME_ADD", "FFFFFFFFFFF", TYPE_INT, g3d_water_volume_add_bgd),
    FUNC("G3D_WATER_VOLUME_CLEAR", "", TYPE_INT, g3d_water_volume_clear_bgd),
    FUNC("G3D_FIRE_ADD", "FFFF", TYPE_INT, g3d_fire_add_bgd),
    FUNC("G3D_FIRE_CLEAR", "", TYPE_INT, g3d_fire_clear_bgd),
    FUNC("G3D_FX_EMIT", "IIFFFFFFFFFFFFFF", TYPE_INT, g3d_fx_emit_bgd),
    FUNC("G3D_FX_CLEAR", "", TYPE_INT, g3d_fx_clear_bgd),
    FUNC("G3D_FX_EXPLOSION", "FFFF", TYPE_INT, g3d_fx_explosion_bgd),   /* x, y, z, size (1 = a car) */
    FUNC("G3D_SET_HEAT_HAZE", "I", TYPE_INT, g3d_set_heat_haze_bgd),   /* 0 = no shimmering air over fires */
    FUNC("G3D_DECAL_ADD", "FFFFFFFFFFFF", TYPE_INT, g3d_decal_add_bgd),
    FUNC("G3D_DECAL_ADD_ROUND", "FFFFFFFFFFFF", TYPE_INT, g3d_decal_add_round_bgd),
    FUNC("G3D_DECAL_CLEAR", "", TYPE_INT, g3d_decal_clear_bgd),
    FUNC("G3D_DECAL_COUNT", "", TYPE_INT, g3d_decal_count_bgd),
    FUNC("G3D_NAV_SET_SOURCES", "I", TYPE_INT, g3d_nav_set_sources_bgd),
    FUNC("G3D_NAV_BUILD", "FFFFF", TYPE_INT, g3d_nav_build_bgd),
    FUNC("G3D_NAV_REBUILD_AREA", "FFFF", TYPE_INT, g3d_nav_rebuild_area_bgd),
    FUNC("G3D_NAV_CLEAR", "", TYPE_INT, g3d_nav_clear_bgd),
    FUNC("G3D_NAV_READY", "", TYPE_INT, g3d_nav_ready_bgd),
    FUNC("G3D_NAV_SAVE", "S", TYPE_INT, g3d_nav_save_bgd),
    FUNC("G3D_NAV_LOAD", "S", TYPE_INT, g3d_nav_load_bgd),
    FUNC("G3D_NAV_PATH", "FFFFFF", TYPE_INT, g3d_nav_path_bgd),
    FUNC("G3D_NAV_PATH_X", "I", TYPE_FLOAT, g3d_nav_path_x_bgd),
    FUNC("G3D_NAV_PATH_Y", "I", TYPE_FLOAT, g3d_nav_path_y_bgd),
    FUNC("G3D_NAV_PATH_Z", "I", TYPE_FLOAT, g3d_nav_path_z_bgd),
    FUNC("G3D_NAV_PATH_PARTIAL", "", TYPE_INT, g3d_nav_path_partial_bgd),
    FUNC("G3D_NAV_NEAREST", "FFF", TYPE_INT, g3d_nav_nearest_bgd),
    FUNC("G3D_NAV_RANDOM", "", TYPE_INT, g3d_nav_random_bgd),
    FUNC("G3D_NAV_RANDOM_NEAR", "FFFF", TYPE_INT, g3d_nav_random_near_bgd),
    FUNC("G3D_NAV_RAYCAST", "FFFFFF", TYPE_INT, g3d_nav_raycast_bgd),
    FUNC("G3D_NAV_POINT_X", "", TYPE_FLOAT, g3d_nav_point_x_bgd),
    FUNC("G3D_NAV_POINT_Y", "", TYPE_FLOAT, g3d_nav_point_y_bgd),
    FUNC("G3D_NAV_POINT_Z", "", TYPE_FLOAT, g3d_nav_point_z_bgd),
    FUNC("G3D_NAV_AGENT_ADD", "FFFFFF", TYPE_INT, g3d_nav_agent_add_bgd),
    FUNC("G3D_NAV_AGENT_REMOVE", "I", TYPE_INT, g3d_nav_agent_remove_bgd),
    FUNC("G3D_NAV_AGENT_TARGET", "IFFF", TYPE_INT, g3d_nav_agent_target_bgd),
    FUNC("G3D_NAV_AGENT_STOP", "I", TYPE_INT, g3d_nav_agent_stop_bgd),
    FUNC("G3D_NAV_AGENT_TELEPORT", "IFFF", TYPE_INT, g3d_nav_agent_teleport_bgd),
    FUNC("G3D_NAV_AGENT_SET_SPEED", "IF", TYPE_INT, g3d_nav_agent_set_speed_bgd),
    FUNC("G3D_NAV_AGENT_X", "I", TYPE_FLOAT, g3d_nav_agent_x_bgd),
    FUNC("G3D_NAV_AGENT_Y", "I", TYPE_FLOAT, g3d_nav_agent_y_bgd),
    FUNC("G3D_NAV_AGENT_Z", "I", TYPE_FLOAT, g3d_nav_agent_z_bgd),
    FUNC("G3D_NAV_AGENT_VX", "I", TYPE_FLOAT, g3d_nav_agent_vx_bgd),
    FUNC("G3D_NAV_AGENT_VY", "I", TYPE_FLOAT, g3d_nav_agent_vy_bgd),
    FUNC("G3D_NAV_AGENT_VZ", "I", TYPE_FLOAT, g3d_nav_agent_vz_bgd),
    FUNC("G3D_NAV_AGENT_STATE", "I", TYPE_INT, g3d_nav_agent_state_bgd),
    FUNC("G3D_NAV_UPDATE", "F", TYPE_INT, g3d_nav_update_bgd),
    FUNC("G3D_NAV_DEBUG", "I", TYPE_INT, g3d_nav_debug_bgd),
    FUNC("G3D_DEBUG_LINE", "FFFFFFIII", TYPE_INT, g3d_debug_line_bgd),
    FUNC("G3D_DEBUG_CLEAR", "", TYPE_INT, g3d_debug_clear_bgd),
    FUNC("G3D_WEATHER_SET", "IF", TYPE_INT, g3d_weather_set_bgd),
    FUNC("G3D_WEATHER_PUDDLE", "FF", TYPE_FLOAT, g3d_weather_puddle_bgd),
    FUNC("G3D_WEATHER_WETNESS", "FFF", TYPE_INT, g3d_weather_wetness_bgd),
    FUNC("G3D_WEATHER_WIND", "FF", TYPE_INT, g3d_weather_wind_bgd),
    FUNC("G3D_WEATHER_STYLE", "FFFFFF", TYPE_INT, g3d_weather_style_bgd),
    FUNC("G3D_WEATHER_COVER", "FFF", TYPE_FLOAT, g3d_weather_cover_bgd),
    FUNC("G3D_WEATHER_SHELTER", "", TYPE_FLOAT, g3d_weather_shelter_bgd),
    FUNC("G3D_JOLT_GROUND", "I", TYPE_INT, g3d_jolt_ground_bgd),
    FUNC("G3D_WATER_CREATE", "FFI", TYPE_INT, g3d_water_create_bgd),
    FUNC("G3D_FLUID_ADD", "FFFFFF", TYPE_INT, g3d_fluid_add_bgd),
    FUNC("G3D_FLUID_CLEAR", "", TYPE_INT, g3d_fluid_clear_bgd),
    FUNC("G3D_FLUID_STYLE", "FFFFFFFFFF", TYPE_INT, g3d_fluid_style_bgd),
    FUNC("G3D_FLUID_KIND", "I", TYPE_INT, g3d_fluid_kind_bgd),
    FUNC("G3D_FLUID_ADD_FILE", "SF", TYPE_INT, g3d_fluid_add_file_bgd),
    FUNC("G3D_WATER_LEVEL_AT", "FF", TYPE_FLOAT, g3d_water_level_at_bgd),
    FUNC("G3D_WATER_SURF_HEIGHT", "FF", TYPE_FLOAT, g3d_water_surf_height_bgd),
    FUNC("G3D_WATER_HULL", "IFFFFF", TYPE_INT, g3d_water_hull_bgd),
    FUNC("G3D_WATER_WAKE_ENABLE", "FI", TYPE_INT, g3d_water_wake_enable_bgd),
    FUNC("G3D_WATER_WAKE_CENTER", "FF", TYPE_INT, g3d_water_wake_center_bgd),
    FUNC("G3D_WATER_WAKE_PUSH", "FFFFFFF", TYPE_INT, g3d_water_wake_push_bgd),
    FUNC("G3D_WATER_WAKE_IMPULSE", "FFFF", TYPE_INT, g3d_water_wake_impulse_bgd),
    FUNC("G3D_ENTITY_SET_WAKE", "IFFF", TYPE_INT, g3d_entity_set_wake_bgd),
    FUNC("G3D_WATER_WAKE_HEIGHT", "FF", TYPE_FLOAT, g3d_water_wake_height_bgd),
    FUNC("G3D_WATER_WAKE_FOAM", "FF", TYPE_FLOAT, g3d_water_wake_foam_bgd),
    FUNC("G3D_WATER_WAKE_SET_STYLE", "FFF", TYPE_INT, g3d_water_wake_set_style_bgd),
    FUNC("G3D_LAKE_ADD", "FFFF", TYPE_INT, g3d_lake_add_bgd),
    FUNC("G3D_LAKE_ADD_R", "FFFFF", TYPE_INT, g3d_lake_add_r_bgd),
    FUNC("G3D_LAKE_SPILL_LEVEL", "FF", TYPE_FLOAT, g3d_lake_spill_level_bgd),
    FUNC("G3D_RIVER_BEGIN", "FF", TYPE_INT, g3d_river_begin_bgd),
    FUNC("G3D_RIVER_POINT", "FF", TYPE_INT, g3d_river_point_bgd),
    FUNC("G3D_FLUID_BLOCK_RESET", "", TYPE_INT, g3d_fluid_block_reset_bgd),
    FUNC("G3D_RIVER_BLOCK", "", TYPE_INT, g3d_river_block_bgd),
    FUNC("G3D_RIVER_FALLS", "", TYPE_INT, g3d_river_falls_bgd),
    FUNC("G3D_RIVER_END", "", TYPE_INT, g3d_river_end_bgd),
    FUNC("G3D_WATER_SET_WAVES", "FFF", TYPE_INT, g3d_water_set_waves_bgd),
    FUNC("G3D_WATER_SET_COLOR", "FFFFFF", TYPE_INT, g3d_water_set_color_bgd),
    FUNC("G3D_WATER_SET_ENABLED", "I", TYPE_INT, g3d_water_set_enabled_bgd),
    FUNC("G3D_WATER_DESTROY", "", TYPE_INT, g3d_water_destroy_bgd),
    FUNC("G3D_WATER_SET_TEXTURE", "I", TYPE_INT, g3d_water_set_texture_bgd),
    FUNC("G3D_FLUID_SET_TEXTURE", "I", TYPE_INT, g3d_fluid_set_texture_bgd),
    FUNC("G3D_WATER_SET_REFLECTION", "IF", TYPE_INT, g3d_water_set_reflection_bgd),
    FUNC("G3D_WATER_SET_REFLECTION_FLIP", "I", TYPE_INT, g3d_water_set_reflection_flip_bgd),
    FUNC("G3D_WATER_RIPPLE", "FFF", TYPE_INT, g3d_water_ripple_bgd),
    FUNC("G3D_WATER_ADD_RIPPLE_SOURCE", "FFF", TYPE_INT, g3d_water_add_ripple_source_bgd),
    FUNC("G3D_WATER_CLEAR_RIPPLE_SOURCES", "", TYPE_INT, g3d_water_clear_ripple_sources_bgd),
    FUNC("G3D_WATER_SPLASH", "FFFF", TYPE_INT, g3d_water_splash_bgd),
    FUNC("G3D_MIRROR_CREATE", "FFFFFFFF", TYPE_INT, g3d_mirror_create_bgd),
    FUNC("G3D_MIRROR_SET_FLIP", "II", TYPE_INT, g3d_mirror_set_flip_bgd),
    FUNC("G3D_MIRROR_SET_TINT", "IFFF", TYPE_INT, g3d_mirror_set_tint_bgd),
    FUNC("G3D_MIRROR_CLEAR", "", TYPE_INT, g3d_mirror_clear_bgd),
    FUNC("G3D_MIRROR_SET_DISTANCE", "F", TYPE_INT, g3d_mirror_set_distance_bgd),
    FUNC("G3D_INSTANCES_CREATE", "II", TYPE_INT, g3d_instances_create_bgd),
    FUNC("G3D_INSTANCES_ADD", "IFFFFF", TYPE_INT, g3d_instances_add_bgd),
    FUNC("G3D_INSTANCES_SET", "IIFFFFF", TYPE_INT, g3d_instances_set_bgd),
    FUNC("G3D_INSTANCES_CREATE_SKINNED", "III", TYPE_INT, g3d_instances_create_skinned_bgd),
    FUNC("G3D_MODEL_SET_GPU_SKIN", "II", TYPE_INT, g3d_model_set_gpu_skin_bgd),
    FUNC("G3D_MODEL_SUBMESH_LOD", "III", TYPE_INT, g3d_model_submesh_lod_bgd),
    FUNC("G3D_INSTANCES_SET_WIND", "IF", TYPE_INT, g3d_instances_set_wind_bgd),
    FUNC("G3D_INSTANCES_SET_ALPHA_CUT", "II", TYPE_INT, g3d_instances_set_alpha_cut_bgd),
    FUNC("G3D_SET_LOD", "F", TYPE_INT, g3d_set_lod_bgd),
    FUNC("G3D_SET_LOD_SCREEN", "F", TYPE_INT, g3d_set_lod_screen_bgd),
    FUNC("G3D_SET_IMPOSTOR_SCREEN", "F", TYPE_INT, g3d_set_impostor_screen_bgd),
    FUNC("G3D_SET_SHADOW_LOD", "F", TYPE_INT, g3d_set_shadow_lod_bgd),
    FUNC("G3D_SET_CULLING", "I", TYPE_INT, g3d_set_culling_bgd),
    FUNC("G3D_SET_BACKFACE_CULL", "I", TYPE_INT, g3d_set_backface_cull_bgd),
    FUNC("G3D_WORLD_REBASE", "FFF", TYPE_INT, g3d_world_rebase_bgd),
    FUNC("G3D_STREAM_INIT", "FI", TYPE_INT, g3d_stream_init_bgd),
    FUNC("G3D_STREAM_UPDATE", "FF", TYPE_INT, g3d_stream_update_bgd),
    FUNC("G3D_STREAM_LOAD_COUNT", "", TYPE_INT, g3d_stream_load_count_bgd),
    FUNC("G3D_STREAM_LOAD_X", "I", TYPE_INT, g3d_stream_load_x_bgd),
    FUNC("G3D_STREAM_LOAD_Z", "I", TYPE_INT, g3d_stream_load_z_bgd),
    FUNC("G3D_STREAM_UNLOAD_COUNT", "", TYPE_INT, g3d_stream_unload_count_bgd),
    FUNC("G3D_STREAM_UNLOAD_X", "I", TYPE_INT, g3d_stream_unload_x_bgd),
    FUNC("G3D_STREAM_UNLOAD_Z", "I", TYPE_INT, g3d_stream_unload_z_bgd),
    FUNC("G3D_STREAM_LOADED_COUNT", "", TYPE_INT, g3d_stream_loaded_count_bgd),
    FUNC("G3D_WORLDGEN_SET", "IFFF", TYPE_INT, g3d_worldgen_set_bgd),
    FUNC("G3D_WORLDGEN_HEIGHT", "FF", TYPE_FLOAT, g3d_worldgen_height_bgd),
    FUNC("G3D_WORLDGEN_TILE", "IIIFIFFI", TYPE_INT, g3d_worldgen_tile_bgd),
    FUNC("G3D_WORLDGEN_TILE_FREE", "I", TYPE_INT, g3d_worldgen_tile_free_bgd),
    FUNC("G3D_WORLDGEN_SET_WATER_DEPTH", "F", TYPE_INT, g3d_worldgen_set_water_depth_bgd),
    FUNC("G3D_WORLDGEN_SET_BIOME_TEXTURES", "IIIIF", TYPE_INT, g3d_worldgen_set_biome_textures_bgd),
    FUNC("G3D_INSTANCES_SET_DISTANCE", "IF", TYPE_INT, g3d_instances_set_distance_bgd),
    FUNC("G3D_INSTANCES_SET_SHADOW", "IF", TYPE_INT, g3d_instances_set_shadow_bgd),
    FUNC("G3D_INSTANCES_SET_LOD", "IF", TYPE_INT, g3d_instances_set_lod_bgd),
    FUNC("G3D_INSTANCES_CLEAR", "I", TYPE_INT, g3d_instances_clear_bgd),
    FUNC("G3D_INSTANCES_COUNT", "I", TYPE_INT, g3d_instances_count_bgd),
    FUNC("G3D_SCATTER_MODEL", "IIIFFFFI", TYPE_INT, g3d_scatter_model_bgd),
    FUNC("G3D_SCATTER_MESH", "IIIIFFFFI", TYPE_INT, g3d_scatter_mesh_bgd),
    FUNC("G3D_PREFAB_CREATE", "S", TYPE_INT, g3d_prefab_create_bgd),
    FUNC("G3D_PREFAB_ADD_BOX", "IFFFFFFFFFFFFI", TYPE_INT, g3d_prefab_add_box_bgd),
    FUNC("G3D_PREFAB_PIECE_TEXTURE", "IS", TYPE_INT, g3d_prefab_piece_texture_bgd),
    FUNC("G3D_PREFAB_SAVE", "IS", TYPE_INT, g3d_prefab_save_bgd),
    FUNC("G3D_PREFAB_LOAD", "S", TYPE_INT, g3d_prefab_load_bgd),
    FUNC("G3D_PREFAB_INSTANTIATE", "IIFFFF", TYPE_INT, g3d_prefab_instantiate_bgd),
    FUNC("G3D_PREFAB_COUNT", "I", TYPE_INT, g3d_prefab_count_bgd),
    FUNC("G3D_SCENE_LOAD", "S", TYPE_INT, g3d_scene_load_bgd),
    FUNC("G3D_SCENE_TERRAIN_HEIGHT", "FF", TYPE_FLOAT, g3d_scene_terrain_height_bgd),
    FUNC("G3D_SCENE_WATER_LEVEL", "", TYPE_FLOAT, g3d_scene_water_level_bgd),
    FUNC("G3D_VOXTERRAIN_FLOOR", "FFF", TYPE_FLOAT, g3d_voxterrain_floor_bgd),
    FUNC("G3D_VOXTERRAIN_SOLID", "FFF", TYPE_INT, g3d_voxterrain_solid_bgd),
    FUNC("G3D_VOXTERRAIN_BLOCKED", "FFFFF", TYPE_INT, g3d_voxterrain_blocked_bgd),
    FUNC("G3D_VOXTERRAIN_WORLDSIZE", "", TYPE_FLOAT, g3d_voxterrain_worldsize_bgd),
    FUNC("G3D_VOXTERRAIN_WALK", "FFFFFFFF", TYPE_INT, g3d_voxterrain_walk_bgd),
    FUNC("G3D_VOXTERRAIN_WALKX", "", TYPE_FLOAT, g3d_voxterrain_walkx_bgd),
    FUNC("G3D_VOXTERRAIN_WALKY", "", TYPE_FLOAT, g3d_voxterrain_walky_bgd),
    FUNC("G3D_VOXTERRAIN_WALKZ", "", TYPE_FLOAT, g3d_voxterrain_walkz_bgd),
    FUNC("G3D_SCENE_HAS_SPAWN", "", TYPE_INT, g3d_scene_has_spawn_bgd),
    FUNC("G3D_SCENE_SPAWN_X", "", TYPE_FLOAT, g3d_scene_spawn_x_bgd),
    FUNC("G3D_SCENE_SPAWN_Y", "", TYPE_FLOAT, g3d_scene_spawn_y_bgd),
    FUNC("G3D_SCENE_SPAWN_Z", "", TYPE_FLOAT, g3d_scene_spawn_z_bgd),
    FUNC("G3D_SCENE_PLAYER_RADIUS", "", TYPE_FLOAT, g3d_scene_player_radius_bgd),
    FUNC("G3D_SCENE_PLAYER_HEIGHT", "", TYPE_FLOAT, g3d_scene_player_height_bgd),
    FUNC("G3D_SCENE_PLAYER_CLIMB", "", TYPE_FLOAT, g3d_scene_player_climb_bgd),
    FUNC("G3D_PICK_TERRAIN", "IFFFFI", TYPE_INT, g3d_pick_terrain_bgd),
    FUNC("G3D_PICK_ENTITY", "IFFFF", TYPE_INT, g3d_pick_entity_bgd),
    FUNC("G3D_PICK_X", "", TYPE_FLOAT, g3d_pick_x_bgd),
    FUNC("G3D_PICK_Y", "", TYPE_FLOAT, g3d_pick_y_bgd),
    FUNC("G3D_PICK_Z", "", TYPE_FLOAT, g3d_pick_z_bgd),
    FUNC("G3D_PAINT_CREATE", "II", TYPE_INT, g3d_paint_create_bgd),
    FUNC("G3D_PAINT_FILL", "IIF", TYPE_INT, g3d_paint_fill_bgd),
    FUNC("G3D_TERRAIN_PAINT", "IIIFFFFF", TYPE_INT, g3d_terrain_paint_bgd),
    FUNC("G3D_PAINT_GET_TEXTURE", "I", TYPE_INT, g3d_paint_get_texture_bgd),
    FUNC("G3D_PAINT_SAVE", "IS", TYPE_INT, g3d_paint_save_bgd),
    FUNC("G3D_CLOTH_CREATE", "FFIIFFF", TYPE_INT, g3d_cloth_create_bgd),
    FUNC("G3D_CLOTH_CREATE_ORIENTED", "FFIIFFFFF", TYPE_INT, g3d_cloth_create_oriented_bgd),
    FUNC("G3D_CLOTH_PIN", "II", TYPE_INT, g3d_cloth_pin_bgd),
    FUNC("G3D_CLOTH_SET_WIND", "IFFFF", TYPE_INT, g3d_cloth_set_wind_bgd),
    FUNC("G3D_CLOTH_SET_COLLIDER", "IFFFF", TYPE_INT, g3d_cloth_set_collider_bgd),
    FUNC("G3D_CLOTH_SET_CAPSULE", "IIFFFFFFF", TYPE_INT, g3d_cloth_set_capsule_bgd),
    FUNC("G3D_CLOTH_SET_WAY_OUT", "IFFF", TYPE_INT, g3d_cloth_set_way_out_bgd),
    FUNC("G3D_CLOTH_SET_PUSHES", "II", TYPE_INT, g3d_cloth_set_pushes_bgd),
    FUNC("G3D_CLOTH_CLEAR_COLLIDER", "I", TYPE_INT, g3d_cloth_clear_collider_bgd),
    FUNC("G3D_CLOTH_SET_TEXTURE", "II", TYPE_INT, g3d_cloth_set_texture_bgd),
    FUNC("G3D_CLOTH_UPDATE", "IF", TYPE_INT, g3d_cloth_update_bgd),
    /* global push: called by whoever must push cloths aside, once per frame */
    FUNC("G3D_CLOTH_PUSH", "FFFF", TYPE_INT, g3d_cloth_push_bgd),
    FUNC("G3D_CLOTH_PUSH_CAPSULE", "FFFFFFF", TYPE_INT, g3d_cloth_push_capsule_bgd),
    FUNC("G3D_CLOTH_PIN_MOVE", "IIIFFF", TYPE_INT, g3d_cloth_pin_move_bgd),
    /* ---- ropes: cloth in one dimension, drawn as a tube ---- */
    FUNC("G3D_ROPE_CREATE", "FFFFFFIFF", TYPE_INT, g3d_rope_create_bgd),
    FUNC("G3D_ROPE_PIN", "III", TYPE_INT, g3d_rope_pin_bgd),
    FUNC("G3D_ROPE_PIN_MOVE", "IIFFF", TYPE_INT, g3d_rope_pin_move_bgd),
    FUNC("G3D_ROPE_SET_TEXTURE", "II", TYPE_INT, g3d_rope_set_texture_bgd),
    FUNC("G3D_ROPE_POINTS", "I", TYPE_INT, g3d_rope_points_bgd),
    FUNC("G3D_ROPE_X", "II", TYPE_FLOAT, g3d_rope_x_bgd),
    FUNC("G3D_ROPE_Y", "II", TYPE_FLOAT, g3d_rope_y_bgd),
    FUNC("G3D_ROPE_Z", "II", TYPE_FLOAT, g3d_rope_z_bgd),
    FUNC("G3D_ROPE_UPDATE", "IF", TYPE_INT, g3d_rope_update_bgd),
    FUNC("G3D_ROPE_LOAD", "IIF", TYPE_INT, g3d_rope_load_bgd),
    FUNC("G3D_ROPE_SET_WIND", "IFFFF", TYPE_INT, g3d_rope_set_wind_bgd),
    FUNC("G3D_ROPE_DESTROY", "I", TYPE_INT, g3d_rope_destroy_bgd),
    FUNC("G3D_ROPE_SET", "IIF", TYPE_INT, g3d_rope_set_bgd),
    FUNC("G3D_ROPE_GET", "II", TYPE_FLOAT, g3d_rope_get_bgd),
    FUNC("G3D_ROPE_SET_MODEL", "II", TYPE_INT, g3d_rope_set_model_bgd),
    FUNC("G3D_ROPE_SET_PIECE_LENGTH", "IF", TYPE_INT, g3d_rope_set_piece_length_bgd),
    FUNC("G3D_ROPE_GRAB", "FFFFFFFF", TYPE_INT, g3d_rope_grab_bgd),
    FUNC("G3D_ROPE_HANG", "IFFFF", TYPE_INT, g3d_rope_hang_bgd),
    FUNC("G3D_ROPE_HANG_PUSH", "IFF", TYPE_INT, g3d_rope_hang_push_bgd),
    FUNC("G3D_ROPE_RELEASE", "I", TYPE_INT, g3d_rope_release_bgd),
    FUNC("G3D_ANIMATOR_NODE_X", "II", TYPE_FLOAT, g3d_animator_node_x_bgd),
    FUNC("G3D_ANIMATOR_NODE_Y", "II", TYPE_FLOAT, g3d_animator_node_y_bgd),
    FUNC("G3D_ANIMATOR_NODE_Z", "II", TYPE_FLOAT, g3d_animator_node_z_bgd),
    FUNC("G3D_FLOW_ADD", "FFFFFFFFF", TYPE_INT, g3d_flow_add_bgd),
    /* scenery waterfall: edge (x,y,z), where it leaves towards (dx,dz), width, fall height -> id */
    FUNC("G3D_CASCADE_ADD", "FFFFFFF", TYPE_INT, g3d_cascade_add_bgd),
    FUNC("G3D_CASCADE_SET_STYLE", "IFFF", TYPE_INT, g3d_cascade_set_style_bgd),   /* flow, mist, foam */
    FUNC("G3D_CASCADE_SET_LAUNCH", "IF", TYPE_INT, g3d_cascade_set_launch_bgd),   /* m/s: arcing jump; 0 = from the flow */
    FUNC("G3D_SET_TIME_SCALE", "F", TYPE_INT, g3d_set_time_scale_bgd),   /* 0 = everything still, 0.25 = slow motion */
    FUNC("G3D_GET_TIME_SCALE", "", TYPE_FLOAT, g3d_get_time_scale_bgd),
    FUNC("G3D_WEATHER_SNOW", "F", TYPE_INT, g3d_weather_snow_bgd),   /* nieve cuajada 0..1 */
    FUNC("G3D_WEATHER_HOLE", "FFFF", TYPE_INT, g3d_weather_hole_bgd),
    FUNC("G3D_ENTITY_SET_SNOW", "IF", TYPE_INT, g3d_entity_set_snow_bgd),   /* entity, how much snow settles (1 normal, 0 none, 2 double) */   /* x, y, z, radius: nothing falls there */
    FUNC("G3D_REPLAY_REC", "IIF", TYPE_INT, g3d_replay_rec_bgd),   /* pistas, valores, hz */
    FUNC("G3D_REPLAY_TRACK", "II", TYPE_INT, g3d_replay_track_bgd),   /* pista, entidad */
    FUNC("G3D_REPLAY_VALUE", "IF", TYPE_INT, g3d_replay_value_bgd),
    FUNC("G3D_REPLAY_CAPTURE", "F", TYPE_INT, g3d_replay_capture_bgd),   /* t en segundos */
    FUNC("G3D_REPLAY_STOP", "", TYPE_INT, g3d_replay_stop_bgd),
    FUNC("G3D_REPLAY_CLEAR", "", TYPE_INT, g3d_replay_clear_bgd),
    FUNC("G3D_REPLAY_RECORDING", "", TYPE_INT, g3d_replay_recording_bgd),
    FUNC("G3D_REPLAY_SAVE", "SS", TYPE_INT, g3d_replay_save_bgd),   /* archivo, info */
    FUNC("G3D_REPLAY_LOAD", "S", TYPE_INT, g3d_replay_load_bgd),
    FUNC("G3D_REPLAY_INFO", "", TYPE_STRING, g3d_replay_info_bgd),
    FUNC("G3D_REPLAY_PEEK", "S", TYPE_STRING, g3d_replay_peek_bgd),   /* info about a file without loading it */
    FUNC("G3D_REPLAY_START", "", TYPE_FLOAT, g3d_replay_start_bgd),
    FUNC("G3D_REPLAY_LENGTH", "", TYPE_FLOAT, g3d_replay_length_bgd),
    FUNC("G3D_REPLAY_FRAMES", "", TYPE_INT, g3d_replay_frames_bgd),
    FUNC("G3D_REPLAY_APPLY", "F", TYPE_INT, g3d_replay_apply_bgd),   /* places the attached entities at t */
    FUNC("G3D_REPLAY_GET", "IF", TYPE_FLOAT, g3d_replay_get_bgd),   /* valor interpolado */
    FUNC("G3D_REPLAY_GET_STEP", "IF", TYPE_FLOAT, g3d_replay_get_step_bgd),   /* value without interpolation */
    FUNC("G3D_CASCADE_SET_COLOR", "IFFF", TYPE_INT, g3d_cascade_set_color_bgd),
    FUNC("G3D_CASCADE_SET_OBSTACLE", "IFFFF", TYPE_INT, g3d_cascade_set_obstacle_bgd),
    FUNC("G3D_CASCADE_SET_VOLUME", "IF", TYPE_INT, g3d_cascade_set_volume_bgd),   /* half thickness; 0 = sheets */
    FUNC("G3D_CASCADE_REMOVE", "I", TYPE_INT, g3d_cascade_remove_bgd),
    FUNC("G3D_CASCADE_CLEAR", "", TYPE_INT, g3d_cascade_clear_bgd),
    FUNC("G3D_FLOW_ADD_RIVER", "IFFFFFFFF", TYPE_INT, g3d_flow_add_river_bgd),
    FUNC("G3D_FLOW_SET_TEXTURE", "I", TYPE_INT, g3d_flow_set_texture_bgd),
    FUNC("G3D_FLOW_SET_COLOR", "FFF", TYPE_INT, g3d_flow_set_color_bgd),
    FUNC("G3D_FLOW_SET_FOAM", "F", TYPE_INT, g3d_flow_set_foam_bgd),
    FUNC("G3D_FLOW_SET_SPEED", "F", TYPE_INT, g3d_flow_set_speed_bgd),
    FUNC("G3D_WATERFALL_ADD", "FFFFFFF", TYPE_INT, g3d_waterfall_add_bgd),
    FUNC("G3D_FLOW_CLEAR", "", TYPE_INT, g3d_flow_clear_bgd),
    FUNC("G3D_FLOW_SET_CLIP", "F", TYPE_INT, g3d_flow_set_clip_bgd),
    FUNC("G3D_PARTICLES_CREATE", "FFFFFFFFFFFFFI", TYPE_INT, g3d_particles_create_bgd),
    FUNC("G3D_PARTICLES_SET_COLOR", "IFFF", TYPE_INT, g3d_particles_set_color_bgd),
    FUNC("G3D_PARTICLES_SET_FLOOR", "IF", TYPE_INT, g3d_particles_set_floor_bgd),
    FUNC("G3D_PARTICLES_CLEAR", "", TYPE_INT, g3d_particles_clear_bgd),
    FUNC("G3D_PARTICLES_SET_ORIGIN", "IFFF", TYPE_INT, g3d_particles_set_origin_bgd),
    FUNC("G3D_PARTICLES_SET_VELOCITY", "IFFF", TYPE_INT, g3d_particles_set_velocity_bgd),
    FUNC("G3D_PARTICLES_SET_RATE", "IF", TYPE_INT, g3d_particles_set_rate_bgd),
    FUNC("G3D_PARTICLES_SET_STYLE", "IFF", TYPE_INT, g3d_particles_set_style_bgd),
    FUNC("G3D_RAYCAST", "FFFFFFPPP", TYPE_INT, g3d_raycast_bgd),
    FUNC("G3D_PRIMITIVE_CUBE", "", TYPE_INT, g3d_primitive_cube_bgd),
    FUNC("G3D_PRIMITIVE_COLUMN", "I", TYPE_INT, g3d_primitive_column_bgd),
    FUNC("G3D_PRIMITIVE_WEDGE", "", TYPE_INT, g3d_primitive_wedge_bgd),
    FUNC("G3D_SET_SPAWN_PARENT", "I", TYPE_INT, g3d_set_spawn_parent_bgd),
    FUNC("G3D_LVL_LOAD", "S", TYPE_INT, g3d_lvl_load_bgd),
    FUNC("G3D_LVL_FREE", "I", TYPE_INT, g3d_lvl_free_bgd),
    FUNC("G3D_LVL_PLANES", "I", TYPE_INT, g3d_lvl_planes_bgd),
    FUNC("G3D_LVL_W", "II", TYPE_INT, g3d_lvl_w_bgd),
    FUNC("G3D_LVL_H", "II", TYPE_INT, g3d_lvl_h_bgd),
    FUNC("G3D_LVL_CELL", "IIIII", TYPE_INT, g3d_lvl_cell_bgd),
    FUNC("G3D_LVL_LINKS", "I", TYPE_STRING, g3d_lvl_links_bgd),
    FUNC("G3D_PRIMITIVE_SPHERE", "I", TYPE_INT, g3d_primitive_sphere_bgd),
    FUNC("G3D_PRIMITIVE_PLANE", "", TYPE_INT, g3d_primitive_plane_bgd),
    FUNC("G3D_PRIMITIVE_TERRAIN", "IFFFI", TYPE_INT, g3d_primitive_terrain_bgd),
    FUNC("G3D_TERRAIN_GET_HEIGHT", "IFF", TYPE_FLOAT, g3d_terrain_get_height_bgd),
    FUNC("G3D_TERRAIN_RAISE", "IFFFF", TYPE_INT, g3d_terrain_raise_bgd),
    FUNC("G3D_TERRAIN_HOLE", "IFFFI", TYPE_INT, g3d_terrain_hole_bgd),
    FUNC("G3D_TERRAIN_SMOOTH", "IFFFF", TYPE_INT, g3d_terrain_smooth_bgd),
    FUNC("G3D_TERRAIN_FLATTEN", "IFFFFF", TYPE_INT, g3d_terrain_flatten_bgd),
    FUNC("G3D_TERRAIN_LOAD", "IS", TYPE_INT, g3d_terrain_load_bgd),
    FUNC("G3D_SET_TERRAIN_COLLIDER", "I", TYPE_INT, g3d_scene_set_terrain_collider_bgd),
    FUNC("G3D_ZONE_INIT", "IF", TYPE_INT, g3d_zone_init_bgd),
    FUNC("G3D_ZONE_LOAD", "S", TYPE_INT, g3d_zone_load_bgd),
    FUNC("G3D_ZONE_BLOCKED", "FFI", TYPE_INT, g3d_zone_blocked_bgd),
    FUNC("G3D_PRIMITIVE_CLIFFS", "IFFFIFF", TYPE_INT, g3d_primitive_cliffs_bgd),
    FUNC("G3D_PRIMITIVE_MOUNTAIN", "IFFFIF", TYPE_INT, g3d_primitive_mountain_bgd),
    FUNC("G3D_ENTITY_SET_MESH", "II", TYPE_INT, g3d_entity_set_mesh_bgd),
    FUNC("G3D_ENTITY_SET_MATERIAL", "II", TYPE_INT, g3d_entity_set_material_bgd),
    FUNC("G3D_ENTITY_SET_ALPHA", "II", TYPE_INT, g3d_entity_set_alpha_bgd),
    FUNC("G3D_ENTITY_SET_COLOR", "IIII", TYPE_INT, g3d_entity_set_color_bgd),
    FUNC("G3D_ENTITY_SET_XRAY", "II", TYPE_INT, g3d_entity_set_xray_bgd),
    FUNC("G3D_XRAY_UPDATE", "FFFFFFFFF", TYPE_INT, g3d_xray_update_bgd),
    FUNC("G3D_ENTITY_SET_BLEND", "II", TYPE_INT, g3d_entity_set_blend_bgd),
    FUNC("G3D_MATERIAL_SET_TEXTURE", "III", TYPE_INT, g3d_material_set_texture_bgd),
    FUNC("G3D_MATERIAL_SET_MAP", "III", TYPE_INT, g3d_material_set_map_bgd),
    FUNC("G3D_MATERIAL_SET_PARALLAX", "IF", TYPE_INT, g3d_material_set_parallax_bgd),
    FUNC("G3D_MATERIAL_SET_WORLD_UV", "IF", TYPE_INT, g3d_material_set_world_uv_bgd),
    FUNC("G3D_MATERIAL_SET_NOTILE", "IF", TYPE_INT, g3d_material_set_notile_bgd),
    FUNC("G3D_MATERIAL_SET_TRANSLUCENCY", "IF", TYPE_INT, g3d_material_set_translucency_bgd),
    FUNC("G3D_MATERIAL_SET_OUTLINE", "II", TYPE_INT, g3d_material_set_outline_bgd),
    FUNC("G3D_MODEL_SUBMESH_MAP", "III", TYPE_INT, g3d_model_submesh_map_bgd),
    FUNC("G3D_MODEL_SET_MATERIAL_MAP", "ISII", TYPE_INT, g3d_model_set_material_map_bgd),
    FUNC("G3D_MODEL_SET_MATERIAL_PARALLAX", "ISF", TYPE_INT, g3d_model_set_material_parallax_bgd),
    FUNC("G3D_MODEL_SET_MATERIAL_WORLD_UV", "ISF", TYPE_INT, g3d_model_set_material_world_uv_bgd),
    FUNC("G3D_MODEL_SET_MATERIAL_NOTILE", "ISF", TYPE_INT, g3d_model_set_material_notile_bgd),
    FUNC("G3D_MODEL_SET_MATERIAL_SPLAT", "ISIIIIIF", TYPE_INT, g3d_model_set_material_splat_bgd),
    FUNC("G3D_MODEL_SET_TERRAIN_RULES", "ISFFFF", TYPE_INT, g3d_model_set_terrain_rules_bgd),
    FUNC("G3D_MODEL_SUBMESH_MATERIAL", "II", TYPE_STRING, g3d_model_submesh_material_bgd),
    FUNC("G3D_SET_AUTO_RELIEF", "F", TYPE_INT, g3d_set_auto_relief_bgd),
    FUNC("G3D_SET_RAYTRACING", "I", TYPE_INT, g3d_set_raytracing_bgd),
    FUNC("G3D_RAYTRACING_AVAILABLE", "", TYPE_INT, g3d_raytracing_available_bgd),
    FUNC("G3D_GPU_INTEGRATED", "", TYPE_INT, g3d_gpu_integrated_bgd),
    FUNC("G3D_SET_DETAIL_CULL", "F", TYPE_INT, g3d_set_detail_cull_bgd),
    FUNC("G3D_SET_AUTO_LIGHTS", "F", TYPE_INT, g3d_set_auto_lights_bgd),
    FUNC("G3D_ERROR", "", TYPE_STRING, g3d_error_bgd),
    FUNC("G3D_SET_STRICT", "I", TYPE_INT, g3d_set_strict_bgd),
    FUNC("G3D_SET_CHECK", "I", TYPE_INT, g3d_set_check_bgd),
    FUNC("G3D_SET_SKY_OCCLUSION", "F", TYPE_INT, g3d_set_sky_occlusion_bgd),
    FUNC("G3D_SET_LOG_LEVEL", "I", TYPE_INT, g3d_set_log_level_bgd),     /* 0 off, 1 errors, 2 + warnings (default), 3 + info, 4 + debug (PERF, TIMING); returns the previous one */
    FUNC(NULL, NULL, 0, NULL)};

/* In BennuGD3 the locals of the 3D processes (x, y, z, graph, file, alpha, flags...) are defined by libmod_gfx:
   importing libmod_3d loads it too, as the interpreter does. Without this, bgd3c -t c failed with
   "local variable 'x' does not exist" when the game did not import libmod_gfx. Empty in BennuGD2, but always
   defined: the static builds (web, Vita) reference it from their generated module table. */
char * __bgdexport( libmod_3d, modules_dependency )[] = {
#ifdef __BGD3__
    "libmod_gfx",
#endif
    NULL
};

/* Module hooks */
void __bgdexport( libmod_3d, module_initialize )();
void __bgdexport( libmod_3d, module_finalize )();

#endif /* __LIBMOD_3D_EXPORTS */
