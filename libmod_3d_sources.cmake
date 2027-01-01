# libmod_3d sources (paths from the repository root): used by the BennuGD2 build (CMakeLists.txt) and the BennuGD3 one (the fork's bgdmodules/libmod_3d/CMakeLists.txt).
# libmod_3d.c is the module (wrappers for the interpreter); everything else is the engine (g3d).
set(SOURCES_LIBMOD_3D
    src/libmod_3d.c
    src/g3d_api.c
    src/libmod_3d_math.c
    src/libmod_3d_glcaps.c
    src/libmod_3d_shader.c
    src/libmod_3d_texture.c
    src/libmod_3d_rhi_gl.c
    src/libmod_3d_mesh.c
    src/libmod_3d_gltf.c
    src/libmod_3d_trlevel.c
    src/libmod_3d_obj.c
    src/libmod_3d_wld.c
    src/libmod_3d_wldmap.c
    src/libmod_3d_wad.c
    src/libmod_3d_build.c
    src/libmod_3d_bsp.c
    src/libmod_3d_wldedit.c
    src/libmod_3d_wldobj.c
    src/libmod_3d_fbx.c
    third_party/ufbx.c
    src/libmod_3d_camera.c
    src/libmod_3d_renderer.c
    src/libmod_3d_scene.c
    src/libmod_3d_entity.c
    src/libmod_3d_jobs.c
    src/libmod_3d_gi.c
    src/libmod_3d_material.c
    src/libmod_3d_light.c
    src/libmod_3d_primitives.c
    src/libmod_3d_terrain.c
    src/libmod_3d_zone.c
    src/libmod_3d_lvl.c
    src/libmod_3d_handle.c
    src/libmod_3d_paint.c
    src/libmod_3d_water.c
    src/libmod_3d_flow.c
    src/libmod_3d_cascade.c
    src/libmod_3d_particles.c
    src/libmod_3d_fire.c
    src/libmod_3d_fx.c
    src/libmod_3d_heat.c
    src/libmod_3d_decal.c
    src/libmod_3d_weather.c
    src/libmod_3d_replay.c
    src/libmod_3d_rt.c
    src/libmod_3d_sprite.c
    src/libmod_3d_sky.c
    src/libmod_3d_atmosphere.c
    src/libmod_3d_grass.c
    src/libmod_3d_clouds.c
    src/libmod_3d_ibl.c
    src/libmod_3d_occlusion.c
    src/libmod_3d_softocc.c
    src/libmod_3d_bench.c
    src/libmod_3d_smaa.c
    src/libmod_3d_fsr.c
    src/libmod_3d_anim.c
    src/libmod_3d_animator.c
    src/libmod_3d_taa.c
    src/libmod_3d_fsr3.c
    src/libmod_3d_dlss.c
    src/libmod_3d_post.c
    src/libmod_3d_cluster.c
    src/libmod_3d_collide.c
    src/libmod_3d_physics.c
    src/libmod_3d_road.c
    src/libmod_3d_mirror.c
    src/libmod_3d_instance.c
    src/libmod_3d_stream.c
    src/libmod_3d_worldgen.c
    src/libmod_3d_prefab.c
    src/libmod_3d_scenefile.c
    src/libmod_3d_pick.c
    src/libmod_3d_cloth.c
    src/libmod_3d_rope.c
    src/libmod_3d_ledge.c
    src/libmod_3d_chunkterrain.c
    src/libmod_3d_fluidfill.c
    src/libmod_3d_watersim.c
    src/libmod_3d_water_field.c
    src/libmod_3d_water_render.c
    src/libmod_3d_water_spectrum.c
    src/libmod_3d_water_falls.c
    src/libmod_3d_water_splash.c
    src/libmod_3d_water_wake.c
    src/libmod_3d_erosion.c
    src/libmod_3d_scatter.c
    src/libmod_3d_cave.c
    src/libmod_3d_voxterrain.c
    src/libmod_3d_nav.cpp
    # Recast/Detour/DetourCrowd 1.6.0, zlib license in third_party/recast/LICENSE: AI navigation
    third_party/recast/Recast.cpp third_party/recast/RecastAlloc.cpp third_party/recast/RecastArea.cpp third_party/recast/RecastAssert.cpp third_party/recast/RecastContour.cpp
    third_party/recast/RecastFilter.cpp third_party/recast/RecastLayers.cpp third_party/recast/RecastMesh.cpp third_party/recast/RecastMeshDetail.cpp
    third_party/recast/RecastRasterization.cpp third_party/recast/RecastRegion.cpp
    third_party/recast/DetourAlloc.cpp third_party/recast/DetourAssert.cpp third_party/recast/DetourCommon.cpp third_party/recast/DetourNavMesh.cpp
    third_party/recast/DetourNavMeshBuilder.cpp third_party/recast/DetourNavMeshQuery.cpp third_party/recast/DetourNode.cpp
    third_party/recast/DetourCrowd.cpp third_party/recast/DetourLocalBoundary.cpp third_party/recast/DetourObstacleAvoidance.cpp third_party/recast/DetourPathCorridor.cpp
    third_party/recast/DetourPathQueue.cpp third_party/recast/DetourProximityGrid.cpp
)
