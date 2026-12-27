# Fuentes de libmod_3d: las usan el build de BennuGD2 (CMakeLists.txt) y el de BennuGD3 (bgdmodules/libmod_3d/CMakeLists.txt del fork).
# libmod_3d.c es el modulo (envolturas para el interprete); todo lo demas es el motor (g3d).
set(SOURCES_LIBMOD_3D
    libmod_3d.c
    g3d_api.c
    libmod_3d_math.c
    libmod_3d_glcaps.c
    libmod_3d_shader.c
    libmod_3d_texture.c
    libmod_3d_rhi_gl.c
    libmod_3d_mesh.c
    libmod_3d_gltf.c
    libmod_3d_trlevel.c
    libmod_3d_obj.c
    libmod_3d_fbx.c
    third_party/ufbx.c
    libmod_3d_camera.c
    libmod_3d_renderer.c
    libmod_3d_scene.c
    libmod_3d_entity.c
    libmod_3d_material.c
    libmod_3d_light.c
    libmod_3d_primitives.c
    libmod_3d_terrain.c
    libmod_3d_zone.c
    libmod_3d_lvl.c
    libmod_3d_handle.c
    libmod_3d_paint.c
    libmod_3d_water.c
    libmod_3d_flow.c
    libmod_3d_cascade.c
    libmod_3d_particles.c
    libmod_3d_fire.c
    libmod_3d_fx.c
    libmod_3d_decal.c
    libmod_3d_weather.c
    libmod_3d_replay.c
    libmod_3d_rt.c
    libmod_3d_sprite.c
    libmod_3d_sky.c
    libmod_3d_ibl.c
    libmod_3d_occlusion.c
    libmod_3d_smaa.c
    libmod_3d_fsr.c
    libmod_3d_anim.c
    libmod_3d_animator.c
    libmod_3d_taa.c
    libmod_3d_fsr3.c
    libmod_3d_dlss.c
    libmod_3d_post.c
    libmod_3d_cluster.c
    libmod_3d_collide.c
    libmod_3d_physics.c
    libmod_3d_road.c
    libmod_3d_mirror.c
    libmod_3d_instance.c
    libmod_3d_stream.c
    libmod_3d_worldgen.c
    libmod_3d_prefab.c
    libmod_3d_scenefile.c
    libmod_3d_pick.c
    libmod_3d_cloth.c
    libmod_3d_rope.c
    libmod_3d_chunkterrain.c
    libmod_3d_fluidfill.c
    libmod_3d_watersim.c
    libmod_3d_water_field.c
    libmod_3d_water_render.c
    libmod_3d_water_spectrum.c
    libmod_3d_water_falls.c
    libmod_3d_water_splash.c
    libmod_3d_water_wake.c
    libmod_3d_erosion.c
    libmod_3d_scatter.c
    libmod_3d_cave.c
    libmod_3d_voxterrain.c
    libmod_3d_nav.cpp
    # Recast/Detour/DetourCrowd 1.6.0, licencia zlib en third_party/recast/LICENSE: navegacion de la IA
    third_party/recast/Recast.cpp third_party/recast/RecastAlloc.cpp third_party/recast/RecastArea.cpp third_party/recast/RecastAssert.cpp third_party/recast/RecastContour.cpp
    third_party/recast/RecastFilter.cpp third_party/recast/RecastLayers.cpp third_party/recast/RecastMesh.cpp third_party/recast/RecastMeshDetail.cpp
    third_party/recast/RecastRasterization.cpp third_party/recast/RecastRegion.cpp
    third_party/recast/DetourAlloc.cpp third_party/recast/DetourAssert.cpp third_party/recast/DetourCommon.cpp third_party/recast/DetourNavMesh.cpp
    third_party/recast/DetourNavMeshBuilder.cpp third_party/recast/DetourNavMeshQuery.cpp third_party/recast/DetourNode.cpp
    third_party/recast/DetourCrowd.cpp third_party/recast/DetourLocalBoundary.cpp third_party/recast/DetourObstacleAvoidance.cpp third_party/recast/DetourPathCorridor.cpp
    third_party/recast/DetourPathQueue.cpp third_party/recast/DetourProximityGrid.cpp
)
