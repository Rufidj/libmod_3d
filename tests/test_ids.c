/* Object ids: they start at 1 (0 means all / none) and a failed create is -1. */
#include <stdio.h>
#include "g3d.h"
#include "libmod_3d_prefab.h"
#include "libmod_3d_handle.h"
#include "libmod_3d_mesh.h"
#include <stdlib.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    int scene = (int)g3d_scene_create("ids");
    CHECK(scene == 1);
    CHECK(!g3d_scene_set_active(0));
    CHECK(g3d_scene_set_active(scene));

    CHECK(g3d_entity_spawn(scene, 0, 0, 0, 0) == 1);
    CHECK(g3d_material_create() == 1);
    CHECK(!g3d_entity_destroy(0));
    CHECK(!g3d_entity_destroy(-1));
    CHECK(!g3d_material_destroy(0));

    int light = (int)g3d_light_create(0, 1, 1, 1);
    CHECK(light == 1);
    CHECK(!g3d_light_set_intensity(0, 1.0f));
    CHECK(g3d_light_set_intensity(light, 1.0f));
    CHECK(!g3d_light_destroy(-1));
    CHECK(g3d_light_destroy(light));
    CHECK(g3d_light_create(0, 1, 1, 1) == 1);                  /* the free slot is used again */

    int cam = (int)g3d_camera_create();
    CHECK(cam == 1);
    CHECK(!g3d_camera_release(0));
    CHECK(!g3d_camera_release(-1));
    CHECK(g3d_camera_release(cam));
    CHECK(!g3d_camera_release(cam));
    int last = 0, id;
    while ((id = (int)g3d_camera_create()) != -1) { CHECK(id >= 1); if (++last > 100) break; }
    CHECK(id == -1);                                            /* full pool */

    CHECK(g3d_collider_add_box(0, 0, 0, 1, 1, 1) == 1);
    CHECK(g3d_char_create(0, 0, 0, 0.4f, 1.8f) == 1);
    CHECK(g3d_prefab_create("p") == 1);

    /* a scene that does not exist (never created or destroyed) is refused, without raising */
    CHECK(!g3d_scene_set_active(99));
    CHECK(g3d_entity_spawn(99, 0, 0, 0, 0) == -1);
    CHECK(g3d_scene_destroy(scene));
    CHECK(!g3d_scene_destroy(scene));
    CHECK(!g3d_scene_set_active(scene));
    CHECK(g3d_entity_spawn(scene, 0, 0, 0, 0) == -1);
    CHECK(g3d_light_create(0, 1, 1, 1) >= 1);                  /* no active scene: the light is still created */

    /* a value that is not a live object is refused without raising, and G3D_ERROR() says why */
    CHECK(g3d_handle_get(G3D_HT_G3DModel, 12345, "test") == NULL);
    CHECK(g3d_last_error()[0] != '\0');

    /* the meshes of a model are known once the program asks for them, until the model is freed */
    G3DModel *model = g3d_model_create("m", "");
    model->meshes = (G3DMesh *)calloc(2, sizeof(G3DMesh));
    model->mesh_count = 2;
    G3DMesh *second = &model->meshes[1];
    CHECK(!g3d_handle_valid(G3D_HT_G3DMesh, second));
    CHECK(g3d_model_submesh(model, 1) == (int64_t)(intptr_t)second);
    CHECK(g3d_handle_valid(G3D_HT_G3DMesh, second));
    g3d_model_free(model);
    CHECK(!g3d_handle_valid(G3D_HT_G3DMesh, second));

    /* many objects, so that buckets are shared: removing some must not lose the others */
    enum { N = 200000 };
    static char objects[N];
    for (int i = 0; i < N; i++) g3d_handle_add(G3D_HT_G3DTexture, &objects[i]);
    for (int i = 0; i < N; i += 2) g3d_handle_del(&objects[i]);
    int wrong = 0;
    for (int i = 0; i < N; i++) wrong += g3d_handle_valid(G3D_HT_G3DTexture, &objects[i]) != (i & 1);
    CHECK(wrong == 0);
    CHECK(!g3d_handle_valid(G3D_HT_G3DModel, &objects[1]));      /* another type */
    for (int i = 1; i < N; i += 2) g3d_handle_del(&objects[i]);
    CHECK(!g3d_handle_valid(G3D_HT_G3DTexture, &objects[1]));

    /* G3D_SET_CHECK(0): the value is taken as the address, without looking it up */
    static char unknown;
    CHECK(g3d_handle_get(G3D_HT_G3DTexture, (int64_t)(intptr_t)&unknown, "x") == NULL);
    g3d_set_check(0);
    CHECK(g3d_handle_get(G3D_HT_G3DTexture, (int64_t)(intptr_t)&unknown, "x") == &unknown);
    CHECK(g3d_handle_get(G3D_HT_G3DTexture, 0, "x") == NULL && g3d_handle_get(G3D_HT_G3DTexture, -1, "x") == NULL);
    g3d_set_check(1);
    CHECK(g3d_handle_get(G3D_HT_G3DTexture, (int64_t)(intptr_t)&unknown, "x") == NULL);

    printf("%s\n", fails ? "test_ids: FAILED" : "test_ids: OK");
    return fails ? 1 : 0;
}
