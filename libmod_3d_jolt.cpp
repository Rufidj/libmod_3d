/*
 * libmod_3d_jolt.cpp - OPTIONAL Jolt Physics backend for the rigid body API.
 *
 * Compiled only when the module is built with -DUSE_JOLT. It implements the same
 * g3d_rigidbody_* C API as libmod_3d_physics.c (whose rigid body section is then
 * #ifndef USE_JOLT'd out), so the BGD scripts and demos are identical either way.
 *
 * Backed by Jolt Physics (github.com/jrouwe/JoltPhysics, MIT). The scene terrain
 * heightmap is fed to Jolt as a HeightFieldShape so bodies collide with it.
 */
#include <cstdio>
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <thread>
#include <cstring>
#include <cmath>

/* Engine C API (rigid body decls + heightmap). NOTE: we deliberately do NOT
   include libmod_3d_math.h here — its Vec3/Quat clash with Jolt's. The one
   quaternion->Euler conversion we need is reimplemented below to match. */
extern "C" {
#include "libmod_3d_physics.h"
#include "libmod_3d_log.h"
int g3d_scene_heightfield(const float **H, int *side, float *world_size);
}
#include <vector>

using namespace JPH;

/* ---- collision layers (static vs dynamic) ---- */
namespace Layers { static constexpr ObjectLayer NON_MOVING = 0, MOVING = 1, NUM = 2; }
namespace BPL     { static constexpr BroadPhaseLayer NON_MOVING(0), MOVING(1); static constexpr uint NUM = 2; }

class BPImpl final : public BroadPhaseLayerInterface {
    BroadPhaseLayer m[Layers::NUM];
public:
    BPImpl() { m[Layers::NON_MOVING] = BPL::NON_MOVING; m[Layers::MOVING] = BPL::MOVING; }
    uint GetNumBroadPhaseLayers() const override { return BPL::NUM; }
    BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer l) const override { return m[l]; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char *GetBroadPhaseLayerName(BroadPhaseLayer) const override { return "l"; }
#endif
};
class OvBImpl : public ObjectVsBroadPhaseLayerFilter {
public: bool ShouldCollide(ObjectLayer o, BroadPhaseLayer b) const override {
    return o == Layers::NON_MOVING ? b == BPL::MOVING : true; } };
class OLPImpl : public ObjectLayerPairFilter {
public: bool ShouldCollide(ObjectLayer a, ObjectLayer b) const override {
    return a == Layers::NON_MOVING ? b == Layers::MOVING : true; } };

/* ---- global world ---- */
#define JRB_MAX 4096
static PhysicsSystem     *g_ps   = nullptr;
static TempAllocatorImpl *g_temp = nullptr;
static JobSystemThreadPool *g_job = nullptr;
static BPImpl  g_bp;
static OvBImpl g_ovb;
static OLPImpl g_olp;
static bool    g_inited   = false;
static bool    g_terrain_added = false;
static bool    g_terrain_has = false;      /* hay un cuerpo de terreno creado */
static BodyID  g_terrain_bid;
static float   g_gravity  = 24.0f;

struct JRBody { BodyID id; float hx, hy, hz; float ox, oy, oz; int active; float upright;
                float mass; float buoy_y, buoy_dens; };
static JRBody g_rb[JRB_MAX];
static int    g_mesh_count = 0;   /* # of static trimesh colliders (level geometry) */

static void jolt_init() {
    if (g_inited) return;
    RegisterDefaultAllocator();
    Factory::sInstance = new Factory();
    RegisterTypes();
    g_temp = new TempAllocatorImpl(24 * 1024 * 1024);
    int nthreads = (int)std::thread::hardware_concurrency() - 1; if (nthreads < 1) nthreads = 1;
#if defined(__EMSCRIPTEN__) || defined(__vita__)
    nthreads = 0;   // web sin pthreads / Vita (sus hilos abortan al arrancar): los trabajos se ejecutan en el hilo que espera la barrera
#endif
    g_job = new JobSystemThreadPool(cMaxPhysicsJobs, cMaxPhysicsBarriers, nthreads);
    g_ps  = new PhysicsSystem();
    g_ps->Init(8192, 0, 16384, 8192, g_bp, g_ovb, g_olp);
    g_ps->SetGravity(Vec3(0.0f, -g_gravity, 0.0f));
    g_inited = true;
}

/* Build the scene heightmap as a static HeightFieldShape (cropped to 256, a
   multiple of Jolt's block size). Called lazily on the first step. */
static void jolt_add_terrain() {
    if (g_terrain_added) return;
    g_terrain_added = true;
    const float *H = nullptr; int side = 0; float ws = 0.0f;
    if (!g3d_scene_heightfield(&H, &side, &ws) || side < 2) return;

    const int N = (side - 1 < 256) ? side - 1 : 256;   /* samples per side (<=256) */
    float *samples = (float *)malloc(sizeof(float) * N * N);
    if (!samples) return;
    for (int iz = 0; iz < N; iz++)
        for (int ix = 0; ix < N; ix++)
            samples[iz * N + ix] = H[iz * side + ix];

    float cell = ws / (float)(side - 1);
    HeightFieldShapeSettings hs(samples, Vec3(-ws * 0.5f, 0.0f, -ws * 0.5f),
                                Vec3(cell, 1.0f, cell), (uint32)N);
    ShapeSettings::ShapeResult r = hs.Create();
    free(samples);
    if (r.HasError()) return;

    BodyCreationSettings bcs(r.Get(), RVec3::sZero(), Quat::sIdentity(),
                             EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.6f;
    g_terrain_bid = g_ps->GetBodyInterface().CreateAndAddBody(bcs, EActivation::DontActivate);
    g_terrain_has = true;
    g_ps->OptimizeBroadPhase();
}

static int jrb_slot() { for (int i = 0; i < JRB_MAX; i++) if (!g_rb[i].active) return i; return -1; }
static inline bool jrb_ok(int id) { return id >= 0 && id < JRB_MAX && g_rb[id].active; }

/* ============================ C API ==================================== */
extern "C" {

/* Terreno de la escena como suelo de Jolt: on = 1 (por defecto) lo crea al primer paso; on = 0 lo quita y no lo vuelve a crear.
   Hace falta apagarlo cuando el nivel es una malla con zonas POR DEBAJO de y = 0 (tuneles, trincheras): un terreno plano en
   y = 0 haria de tapa sobre la carretera. */
void g3d_jolt_set_ground(int on) {
    if (on) { if (!g_terrain_has) g_terrain_added = false; return; }
    g_terrain_added = true;
    if (g_terrain_has && g_ps) {
        BodyInterface &bi = g_ps->GetBodyInterface();
        bi.RemoveBody(g_terrain_bid); bi.DestroyBody(g_terrain_bid);
        g_terrain_has = false;
    }
}

/* Called by g3d_physics_set_gravity (which lives in libmod_3d_physics.c and also
   drives the char controller / vehicle). */
void g3d_jolt_set_gravity(float g) {
    g_gravity = g;
    if (g_ps) g_ps->SetGravity(Vec3(0.0f, -g, 0.0f));
}

/* Create a dynamic body from a ready-made shape and register it in a slot. The
   default model offset (0, oy, 0) suits a bottom-origin model; callers override
   with g3d_rigidbody_set_model_offset. NOTE: callers MUST have run jolt_init()
   before constructing `shape` (shapes need Jolt's types registered first). */
static int jrb_add_dynamic(Shape *shape, float x, float y, float z, float mass,
                           float hx, float hy, float hz, float oy) {
    int s = jrb_slot();
    if (s < 0) return -1;
    /* masa 0 = cuerpo FIJO: choca con todo pero no lo mueve nada. Es lo que hace
       falta para el decorado solido (un barco, una roca, un cajon que no se
       empuja) sin tener que ponerle un muro invisible a mano encima. Antes se
       creaba dinamico igualmente y salia flotando a la deriva. */
    bool fijo = (mass <= 0.0f);
    BodyCreationSettings bcs(shape, RVec3(x, y, z), Quat::sIdentity(),
                             fijo ? EMotionType::Static  : EMotionType::Dynamic,
                             fijo ? Layers::NON_MOVING   : Layers::MOVING);
    bcs.mRestitution = 0.12f;
    bcs.mFriction    = 0.55f;
    if (!fijo) {
        bcs.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
        bcs.mMassPropertiesOverride.mMass = mass;
    }
    BodyID bid = g_ps->GetBodyInterface().CreateAndAddBody(bcs, EActivation::Activate);
    g_rb[s].id = bid; g_rb[s].hx = hx; g_rb[s].hy = hy; g_rb[s].hz = hz;
    g_rb[s].ox = 0.0f; g_rb[s].oy = oy; g_rb[s].oz = 0.0f;
    g_rb[s].upright = 0.0f; g_rb[s].mass = mass > 0.0f ? mass : 1.0f;
    g_rb[s].buoy_dens = 0.0f; g_rb[s].buoy_y = 0.0f;
    g_rb[s].active = 1;
    return s;
}

int g3d_rigidbody_create(float x, float y, float z,
                         float hx, float hy, float hz, float mass) {
    jolt_init();   /* must precede shape construction (Jolt types registered) */
    if (hx < 0.01f) hx = 0.5f; if (hy < 0.01f) hy = 0.5f; if (hz < 0.01f) hz = 0.5f;
    return jrb_add_dynamic(new BoxShape(Vec3(hx, hy, hz)), x, y, z, mass, hx, hy, hz, hy);
}

int g3d_rigidbody_create_sphere(float x, float y, float z, float radius, float mass) {
    jolt_init();
    if (radius < 0.01f) radius = 0.5f;
    return jrb_add_dynamic(new SphereShape(radius), x, y, z, mass,
                           radius, radius, radius, radius);
}

int g3d_rigidbody_create_capsule(float x, float y, float z,
                                 float radius, float half_height, float mass) {
    jolt_init();
    if (radius < 0.01f) radius = 0.5f; if (half_height < 0.01f) half_height = 0.5f;
    /* Jolt capsule: half-height of the CYLINDER part; total half-height = hh+r */
    return jrb_add_dynamic(new CapsuleShape(half_height, radius), x, y, z, mass,
                           radius, half_height + radius, radius, half_height + radius);
}

int g3d_rigidbody_create_cylinder(float x, float y, float z,
                                  float radius, float half_height, float mass) {
    jolt_init();
    if (radius < 0.01f) radius = 0.5f; if (half_height < 0.01f) half_height = 0.5f;
    return jrb_add_dynamic(new CylinderShape(half_height, radius), x, y, z, mass,
                           radius, half_height, radius, half_height);
}

int g3d_rigidbody_create_convex(float x, float y, float z,
                                void *model, int submesh, float scale, float mass) {
    jolt_init();
    const float *pos = nullptr; int stride = 0;
    int vcount = g3d_physics_submesh_geom(model, submesh, &pos, &stride, nullptr, nullptr);
    if (vcount < 4 || !pos) return -1;   /* need a real hull */
    if (scale <= 0.0f) scale = 1.0f;

    /* Centroid (in model space) so the hull is built around the chunk centre;
       the body sits at world centroid and rotates about it, like the box path. */
    float cx = 0, cy = 0, cz = 0;
    for (int i = 0; i < vcount; i++) {
        cx += pos[i*stride + 0]; cy += pos[i*stride + 1]; cz += pos[i*stride + 2];
    }
    cx /= vcount; cy /= vcount; cz /= vcount;

    Array<Vec3> pts; pts.reserve(vcount);
    for (int i = 0; i < vcount; i++)
        pts.push_back(Vec3((pos[i*stride+0]-cx)*scale,
                           (pos[i*stride+1]-cy)*scale,
                           (pos[i*stride+2]-cz)*scale));

    ConvexHullShapeSettings hs(pts);
    ShapeSettings::ShapeResult r = hs.Create();
    if (r.HasError()) return -1;

    int s = jrb_add_dynamic(r.Get().GetPtr(), x + cx*scale, y + cy*scale, z + cz*scale,
                            mass, 0.5f, 0.5f, 0.5f, 0.0f);
    if (s >= 0) { g_rb[s].ox = cx*scale; g_rb[s].oy = cy*scale; g_rb[s].oz = cz*scale; }
    return s;
}

void g3d_rigidbody_set_ccd(int id, int enabled) {
    if (!jrb_ok(id)) return;
    g_ps->GetBodyInterface().SetMotionQuality(
        g_rb[id].id, enabled ? EMotionQuality::LinearCast : EMotionQuality::Discrete);
}

/* Static triangle-mesh collider from a model submesh (level geometry). */
/* ---- El MODELO ENTERO, de una vez ----
   Un objeto del editor es un modelo con sus submallas (una silla trae asiento,
   patas y respaldo). Las dos funciones de arriba trabajan submalla a submalla,
   asi que para poner la colision de un objeto completo habia que llamarlas en
   bucle y salian N cuerpos. Estas dos juntan todas las submallas en UNA forma:
   la exacta para lo que no se mueve, y la envolvente para lo que si. */

/* Malla exacta (triangulo a triangulo) de todas las submallas: paredes, suelos,
   escaleras, un nivel entero. No se mueve nunca (Jolt no admite malla movil). */
int g3d_collider_add_model_yaw(void *model, float x, float y, float z, float scale, float yaw_deg);
int g3d_collider_add_model(void *model, float x, float y, float z, float scale) {
    return g3d_collider_add_model_yaw(model, x, y, z, scale, 0.0f);
}
/* Igual, con la malla girada yaw_deg grados alrededor de Y (una pista importada que hay que orientar) */
int g3d_collider_add_model_yaw(void *model, float x, float y, float z, float scale, float yaw_deg) {
    jolt_init();
    int nsub = g3d_physics_submesh_count(model);
    if (nsub <= 0) return -1;
    if (scale <= 0.0f) scale = 1.0f;

    Ref<Shape> forma;
#ifdef __vita__
    /* la malla del mapa del modo historia (cientos de miles de triangulos) se construye una vez y se guarda: rehacerla al
       volver de una carrera pide decenas de MB de golpe y la consola se quedaba sin memoria. Los modelos asi no se liberan. */
    static void *g_mapa_modelo = nullptr; static float g_mapa_escala = 0.0f; static Ref<Shape> g_mapa_forma;
    if (model == g_mapa_modelo && scale == g_mapa_escala) {
        forma = g_mapa_forma;
        g3d_log(G3D_LOG_INFO, "map collision reused\n");
    }
#endif
    if (forma == nullptr) {
    VertexList verts;
    IndexedTriangleList tris;
    for (int sm = 0; sm < nsub; sm++) {
        /* las piezas animadas no entran en la malla estatica del nivel: su choque no podria seguir a la animacion
           (una roca que se rompe o una puerta que se abre taparian el paso para siempre). El juego cierra esos pasos
           con cajas (g3d_collider_add_box) mientras estan cerrados. */
        if (g3d_physics_submesh_animated(model, sm)) continue;
        const float *pos = nullptr; const unsigned int *idx = nullptr;
        int stride = 0, icount = 0;
        int vcount = g3d_physics_submesh_geom(model, sm, &pos, &stride, &idx, &icount);
        if (vcount < 3 || icount < 3 || !pos || !idx) continue;
        unsigned int base = (unsigned int)verts.size();
        for (int i = 0; i < vcount; i++)
            verts.push_back(Float3(pos[i*stride+0]*scale, pos[i*stride+1]*scale, pos[i*stride+2]*scale));
        for (int i = 0; i + 2 < icount; i += 3)
            tris.push_back(IndexedTriangle(base + idx[i], base + idx[i+1], base + idx[i+2], 0));
    }
    if (verts.size() < 3 || tris.empty()) return -1;

    MeshShapeSettings ms(verts, tris);
    ShapeSettings::ShapeResult r = ms.Create();
    if (r.HasError()) return -1;
    forma = r.Get();
#ifdef __vita__
    /* solo el mapa pasa de aqui (371.780 triangulos): el circuito mas grande tiene 202.596. Con un umbral mas bajo un
       circuito desalojaba al mapa y la consola se caia al reconstruirlo; ademas los circuitos se liberan y su puntero
       puede reutilizarse. */
    if (tris.size() > 250000) { g_mapa_modelo = model; g_mapa_escala = scale; g_mapa_forma = forma; }
#endif
    }

    BodyCreationSettings bcs(forma, RVec3(x, y, z), Quat::sRotation(Vec3::sAxisY(), yaw_deg * 0.017453292f),
                             EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.6f;
    BodyInterface &bi = g_ps->GetBodyInterface();
    BodyID bid = bi.CreateAndAddBody(bcs, EActivation::DontActivate);
    g_ps->OptimizeBroadPhase();
    int s = jrb_slot();
    if (s < 0) return -1;
    g_rb[s].id = bid; g_rb[s].hx = g_rb[s].hy = g_rb[s].hz = 0.0f;
    g_rb[s].ox = g_rb[s].oy = g_rb[s].oz = 0.0f;
    g_rb[s].upright = 0.0f; g_rb[s].mass = 1.0f;
    g_rb[s].buoy_dens = 0.0f; g_rb[s].buoy_y = 0.0f; g_rb[s].active = 1;
    g_mesh_count++;
    return s;
}

/* Envolvente convexa de TODAS las submallas: la forma del modelo, sin huecos ni
   concavidades. Es lo que hay que usar para lo que se mueve (un barril, una
   caja, una roca que rueda): se ajusta al modelo sin tener que dar tamanios. */
int g3d_rigidbody_create_convex_model(float x, float y, float z,
                                      void *model, float scale, float mass) {
    jolt_init();
    int nsub = g3d_physics_submesh_count(model);
    if (nsub <= 0) return -1;
    if (scale <= 0.0f) scale = 1.0f;

    /* Una envolvente solo necesita PUNTOS, asi que juntar las submallas es tan
       simple como amontonar sus vertices: no hay indices que rehacer. */
    Array<Vec3> pts;
    double cx = 0, cy = 0, cz = 0; int total = 0;
    for (int sm = 0; sm < nsub; sm++) {
        const float *pos = nullptr; int stride = 0;
        int vcount = g3d_physics_submesh_geom(model, sm, &pos, &stride, nullptr, nullptr);
        if (vcount < 1 || !pos) continue;
        for (int i = 0; i < vcount; i++) {
            cx += pos[i*stride+0]; cy += pos[i*stride+1]; cz += pos[i*stride+2];
            total++;
        }
    }
    if (total < 4) return -1;
    cx /= total; cy /= total; cz /= total;
    /* el centro, para que el cuerpo gire por donde debe (igual que la caja) */
    for (int sm = 0; sm < nsub; sm++) {
        const float *pos = nullptr; int stride = 0;
        int vcount = g3d_physics_submesh_geom(model, sm, &pos, &stride, nullptr, nullptr);
        if (vcount < 1 || !pos) continue;
        for (int i = 0; i < vcount; i++)
            pts.push_back(Vec3((float)((pos[i*stride+0]-cx)*scale),
                               (float)((pos[i*stride+1]-cy)*scale),
                               (float)((pos[i*stride+2]-cz)*scale)));
    }
    if (pts.size() < 4) return -1;

    ConvexHullShapeSettings hs(pts);
    ShapeSettings::ShapeResult r = hs.Create();
    if (r.HasError()) return -1;

    int s = jrb_add_dynamic(r.Get().GetPtr(),
                            x + (float)cx*scale, y + (float)cy*scale, z + (float)cz*scale,
                            mass, 0.5f, 0.5f, 0.5f, 0.0f);
    if (s >= 0) { g_rb[s].ox = (float)cx*scale; g_rb[s].oy = (float)cy*scale; g_rb[s].oz = (float)cz*scale; }
    return s;
}

int g3d_collider_add_mesh(void *model, int submesh, float x, float y, float z, float scale) {
    jolt_init();
    const float *pos = nullptr; const unsigned int *idx = nullptr;
    int stride = 0, icount = 0;
    int vcount = g3d_physics_submesh_geom(model, submesh, &pos, &stride, &idx, &icount);
    if (vcount < 3 || icount < 3 || !pos || !idx) {
        g3d_log(G3D_LOG_ERROR, "jolt: add_mesh submesh %d FAILED (v=%d i=%d pos=%p idx=%p)\n",
               submesh, vcount, icount, (void*)pos, (void*)idx);
        return -1;
    }
    if (scale <= 0.0f) scale = 1.0f;

    VertexList verts; verts.reserve(vcount);
    for (int i = 0; i < vcount; i++)
        verts.push_back(Float3(pos[i*stride+0]*scale, pos[i*stride+1]*scale, pos[i*stride+2]*scale));
    IndexedTriangleList tris; tris.reserve(icount / 3);
    for (int i = 0; i + 2 < icount; i += 3)
        tris.push_back(IndexedTriangle(idx[i], idx[i+1], idx[i+2], 0));

    MeshShapeSettings ms(verts, tris);
    ShapeSettings::ShapeResult r = ms.Create();
    if (r.HasError()) return -1;

    BodyCreationSettings bcs(r.Get(), RVec3(x, y, z), Quat::sIdentity(),
                             EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.6f;
    BodyInterface &bi = g_ps->GetBodyInterface();
    BodyID bid = bi.CreateAndAddBody(bcs, EActivation::DontActivate);
    g_ps->OptimizeBroadPhase();
    int s = jrb_slot();
    if (s < 0) return -1;
    g_rb[s].id = bid; g_rb[s].hx = g_rb[s].hy = g_rb[s].hz = 0.0f;
    g_rb[s].ox = g_rb[s].oy = g_rb[s].oz = 0.0f;
    g_rb[s].upright = 0.0f; g_rb[s].mass = 1.0f;
    g_rb[s].buoy_dens = 0.0f; g_rb[s].buoy_y = 0.0f; g_rb[s].active = 1;
    g_mesh_count++;
    return s;
}

/* Malla estatica a partir de triangulos sueltos (xyz consecutivos + indices). Devuelve un
   identificador PROPIO (no ocupa hueco de g3d_rigidbody_*, asi g3d_rigidbody_clear no lo quita
   y nadie reutiliza su hueco) o 0xFFFFFFFF si falla. Lo usa la carretera cuando cuenta como suelo. */
unsigned int g3d_jolt_static_mesh_add(const float *xyz, int nverts, const unsigned int *idx, int nidx) {
    jolt_init();
    if (!xyz || !idx || nverts < 3 || nidx < 3) return 0xFFFFFFFFu;
    VertexList verts; verts.reserve(nverts);
    for (int i = 0; i < nverts; i++) verts.push_back(Float3(xyz[i*3+0], xyz[i*3+1], xyz[i*3+2]));
    IndexedTriangleList tris; tris.reserve(nidx / 3);
    for (int i = 0; i + 2 < nidx; i += 3) tris.push_back(IndexedTriangle(idx[i], idx[i+1], idx[i+2], 0));
    MeshShapeSettings ms(verts, tris);
    ShapeSettings::ShapeResult r = ms.Create();
    if (r.HasError()) return 0xFFFFFFFFu;
    BodyCreationSettings bcs(r.Get(), RVec3(0, 0, 0), Quat::sIdentity(), EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.8f;
    BodyInterface &bi = g_ps->GetBodyInterface();
    BodyID bid = bi.CreateAndAddBody(bcs, EActivation::DontActivate);
    if (bid.IsInvalid()) return 0xFFFFFFFFu;
    g_ps->OptimizeBroadPhase();
    return bid.GetIndexAndSequenceNumber();
}
void g3d_jolt_static_mesh_remove(unsigned int handle) {
    if (handle == 0xFFFFFFFFu || !g_ps) return;
    BodyID bid(handle);
    BodyInterface &bi = g_ps->GetBodyInterface();
    if (!bi.IsAdded(bid)) return;
    bi.RemoveBody(bid); bi.DestroyBody(bid);
}

void g3d_rigidbody_destroy(int id) {
    if (!jrb_ok(id)) return;
    BodyInterface &bi = g_ps->GetBodyInterface();
    bi.RemoveBody(g_rb[id].id); bi.DestroyBody(g_rb[id].id);
    g_rb[id].active = 0;
}
void g3d_rigidbody_clear(void) { for (int i = 0; i < JRB_MAX; i++) g3d_rigidbody_destroy(i); g_mesh_count = 0; }

/* Adrizamiento: lleva el "arriba" del cuerpo hacia el "arriba" del mundo.
   El par correcto es cross(arriba_del_cuerpo, arriba_del_mundo): eje y magnitud
   salen a la vez y funciona con cualquier orientacion. Hacerlo con angulos de
   Euler desde el script no vale, porque con giro combinado el eje no apunta
   donde debe y el cuerpo acaba dando vueltas en vez de enderezarse. */
static void jolt_apply_upright(float dt) {
    BodyInterface &bi = g_ps->GetBodyInterface();
    for (int i = 0; i < JRB_MAX; i++) {
        if (!g_rb[i].active || g_rb[i].upright <= 0.0f) continue;
        Vec3 up = bi.GetRotation(g_rb[i].id) * Vec3(0, 1, 0);
        Vec3 tor = up.Cross(Vec3(0, 1, 0));            /* (-up.z, 0, up.x); 0 si ya esta derecho */
        if (tor.LengthSq() < 1.0e-8f) continue;
        bi.ActivateBody(g_rb[i].id);
        bi.AddAngularImpulse(g_rb[i].id, tor * (g_rb[i].upright * dt));
    }
}
/* Flotacion REAL: el empuje no se aplica en el centro, se reparte por el volumen
   sumergido. El cuerpo se divide en 8 celdas y cada una empuja segun lo hundida
   que este, en su propia posicion. De ahi salen solos el par que endereza y la
   estabilidad: uno ancho y bajo aguanta, uno alto y estrecho vuelca, y un
   empujon suficientemente fuerte tumba a cualquiera. Nada de esto esta escrito
   en ninguna parte, es consecuencia de donde empuja el agua.

   densidad es relativa al agua: <1 flota, 1 queda a flor, >1 se hunde. */
void g3d_rigidbody_set_buoyancy(int id, float water_y, float rel_density) {
    if (!jrb_ok(id)) return;
    g_rb[id].buoy_y = water_y;
    g_rb[id].buoy_dens = rel_density > 0.0f ? rel_density : 0.0f;
}
static void jolt_apply_buoyancy(float dt) {
    const int N = 4;                    /* 4x4x4 = 64 celdas */
    const float inv = 1.0f / (float)(N*N*N);
    BodyInterface &bi = g_ps->GetBodyInterface();
    for (int i = 0; i < JRB_MAX; i++) {
        JRBody &b = g_rb[i];
        if (!b.active || b.buoy_dens <= 0.0f) continue;
        float hx = b.hx > 0.01f ? b.hx : 0.5f;
        float hy = b.hy > 0.01f ? b.hy : 0.5f;
        float hz = b.hz > 0.01f ? b.hz : 0.5f;
        RVec3 pos = bi.GetPosition(b.id);
        Quat  rot = bi.GetRotation(b.id);
        /* Empuje a inmersion total = peso / densidad relativa: con densidad 0.5 el
           cuerpo aguanta el doble de su peso, o sea flota a media agua. */
        float cellF = b.mass * g_gravity / b.buoy_dens * inv;
        float ramp  = 2.0f * hy / (float)N;         /* altura de una celda */
        /* Se acumulan fuerza y par y se aplican de una vez: es lo mismo que 64
           impulsos en 64 puntos, pero sin 64 bloqueos del cuerpo. */
        float Fy = 0.0f; float Tx = 0.0f, Tz = 0.0f;
        for (int ix = 0; ix < N; ix++)
        for (int iy = 0; iy < N; iy++)
        for (int iz = 0; iz < N; iz++) {
            /* centro de la celda en coordenadas del cuerpo */
            Vec3 loc(hx * (2.0f*(ix+0.5f)/N - 1.0f),
                     hy * (2.0f*(iy+0.5f)/N - 1.0f),
                     hz * (2.0f*(iz+0.5f)/N - 1.0f));
            Vec3 r = rot * loc;                     /* brazo respecto al centro */
            float f = (b.buoy_y - (pos.GetY() + r.GetY())) / ramp + 0.5f;
            if (f <= 0.0f) continue; if (f > 1.0f) f = 1.0f;
            float J = cellF * f * dt;
            Fy += J;
            /* par = r x (0,J,0) = (-r.z*J, 0, +r.x*J) */
            Tx -= r.GetZ() * J;
            Tz += r.GetX() * J;
        }
        if (Fy <= 0.0f) continue;                   /* fuera del agua */
        /* Si el empuje supera al peso el cuerpo deberia subir: hay que despertarlo,
           porque dormido ignoraria los impulsos y se quedaria hundido. */
        if (Fy > b.mass * g_gravity * dt) bi.ActivateBody(b.id);
        bi.AddImpulse(b.id, Vec3(0.0f, Fy, 0.0f));
        bi.AddAngularImpulse(b.id, Vec3(Tx, 0.0f, Tz));
    }
}
/* El personaje empuja los cuerpos. No es un cuerpo de Jolt (es un controlador
   propio con su deslizamiento en pendiente, su ground snap y su modo nado), asi
   que el contacto no sale solo: se busca que cuerpos toca la capsula y se les
   iguala la velocidad hacia donde empuja, sin pasarse. Asi un barril flotando se
   deja empujar y uno pesado apenas se mueve, que es lo que uno espera. */
void g3d_jolt_char_push(float *px, float py, float *pz, float radius, float height,
                        float cvx, float cvz, float fuerza, float dt) {
    if (!g_inited || !g_ps || dt <= 0.0f) return;
    BodyInterface &bi = g_ps->GetBodyInterface();
    for (int i = 0; i < JRB_MAX; i++) {
        JRBody &b = g_rb[i];
        if (!b.active) continue;
        /* Las mallas estaticas del nivel (g3d_collider_add_model/mesh) tambien estan en g_rb, con tamano 0
           y en el origen del mundo: sin este filtro actuaban como un poste invisible en (0,0) que
           impedia al personaje pasar a menos de su radio cuando su altura era <= 0 (dependia del ruido
           de coma flotante). El nivel ya lo resuelven el deslizamiento de la capsula y el rayo al suelo. */
        if (bi.GetMotionType(b.id) == EMotionType::Static) continue;
        RVec3 bp = bi.GetPosition(b.id);
        float dx = (float)bp.GetX() - *px, dz = (float)bp.GetZ() - *pz;
        float br = b.hx > b.hz ? b.hx : b.hz;
        float reach = radius + br;
        float d2 = dx*dx + dz*dz;
        if (d2 > reach*reach) continue;
        float by = (float)bp.GetY();
        if (by + b.hy < py || by - b.hy > py + height) continue;   /* no se solapan en altura */
        float d = sqrtf(d2);
        float nx, nz;
        if (d < 1.0e-4f) { nx = 1.0f; nz = 0.0f; d = 0.0f; }       /* justo encima: aparta a un lado */
        else             { nx = dx/d; nz = dz/d; }

        /* El cuerpo frena al personaje: sin esto lo atravesaba y el empujon duraba
           dos frames. Se saca al personaje del solape, y por eso el cuerpo va
           delante mientras siga andando contra el. */
        float dentro = reach - d;
        if (dentro > 0.0f) { *px -= nx * dentro; *pz -= nz * dentro; }

        float hacia = cvx*nx + cvz*nz;              /* velocidad del personaje hacia el cuerpo */
        if (hacia <= 0.0f) continue;                /* se aleja: no empuja */
        Vec3 v = bi.GetLinearVelocity(b.id);
        float vn = v.GetX()*nx + v.GetZ()*nz;
        if (vn >= hacia) continue;                  /* ya va mas rapido que el empuje */
        /* La masa tiene que importar: el personaje solo puede hacer una fuerza,
           no igualar velocidades. Sin este tope, un barril de 50 kg salia
           disparado igual que uno de 1 kg. Lo pesado apenas se mueve y encima le
           corta el paso, porque de el si que lo aparta siempre. */
        float J = (hacia - vn) * b.mass;            /* el que haria falta */
        float Jmax = fuerza * dt;                   /* el que puede hacer */
        if (J > Jmax) J = Jmax;
        bi.ActivateBody(b.id);
        bi.AddImpulse(b.id, Vec3(nx*J, 0.0f, nz*J));
    }
}
void g3d_rigidbody_set_upright(int id, float strength) {
    if (!jrb_ok(id)) return;
    g_rb[id].upright = strength > 0.0f ? strength : 0.0f;
}
void g3d_rigidbody_step(float dt) {
    if (!g_inited) return;
    jolt_add_terrain();
    if (dt <= 0.0f) return; if (dt > 0.05f) dt = 0.05f;
    jolt_apply_upright(dt);
    jolt_apply_buoyancy(dt);
    g_ps->Update(dt, 1, g_temp, g_job);
}

void g3d_rigidbody_apply_impulse(int id, float ix, float iy, float iz) {
    if (!jrb_ok(id)) return;
    /* Jolt duerme los cuerpos que se quedan quietos, y un cuerpo dormido IGNORA
       los impulsos. Sin despertarlo, cosas como la flotacion no funcionaban: un
       barril se hundia, se posaba en el fondo, se dormia y ya no habia empuje
       que lo sacara. Si alguien aplica un impulso, espera que el cuerpo
       reaccione. */
    BodyInterface &bi = g_ps->GetBodyInterface();
    bi.ActivateBody(g_rb[id].id);
    bi.AddImpulse(g_rb[id].id, Vec3(ix, iy, iz));
}
/* Impulso angular: gira el cuerpo sin moverlo de sitio. Hace falta, por ejemplo,
   para enderezar lo que flota: la flotacion empuja desde el centro y por si sola
   no endereza nada, asi que un barril se quedaria inclinado como cayo. */
void g3d_rigidbody_apply_angular_impulse(int id, float ax, float ay, float az) {
    if (!jrb_ok(id)) return;
    BodyInterface &bi = g_ps->GetBodyInterface();
    bi.ActivateBody(g_rb[id].id);
    bi.AddAngularImpulse(g_rb[id].id, Vec3(ax, ay, az));
}
void g3d_rigidbody_set_velocity(int id, float vx, float vy, float vz) {
    if (!jrb_ok(id)) return;
    BodyInterface &bi = g_ps->GetBodyInterface();
    bi.ActivateBody(g_rb[id].id);      /* un cuerpo dormido ignoraria la velocidad */
    bi.SetLinearVelocity(g_rb[id].id, Vec3(vx, vy, vz));
}
void g3d_rigidbody_set_angular_velocity(int id, float wx, float wy, float wz) {
    if (!jrb_ok(id)) return;
    BodyInterface &bi = g_ps->GetBodyInterface();
    bi.ActivateBody(g_rb[id].id);      /* idem: si duerme, no haria caso */
    bi.SetAngularVelocity(g_rb[id].id, Vec3(wx, wy, wz));
}
/* Resistencia del medio. Jolt la aplica el mismo en cada substep, que es mucho
   mejor que frenar a mano desde el script una vez por frame. */
void g3d_rigidbody_set_damping(int id, float lin, float ang) {
    if (!jrb_ok(id)) return;
    BodyLockWrite lock(g_ps->GetBodyLockInterface(), g_rb[id].id);
    if (!lock.Succeeded()) return;
    MotionProperties *mp = lock.GetBody().GetMotionProperties();
    if (!mp) return;
    if (lin >= 0.0f) mp->SetLinearDamping(lin);
    if (ang >= 0.0f) mp->SetAngularDamping(ang);
}
void g3d_rigidbody_set_bounce(int id, float restitution, float friction) {
    if (!jrb_ok(id)) return;
    BodyInterface &bi = g_ps->GetBodyInterface();
    if (restitution >= 0.0f) bi.SetRestitution(g_rb[id].id, restitution);
    if (friction >= 0.0f)    bi.SetFriction(g_rb[id].id, friction);
}
/* offset from body centre to the model's origin (for render_*). default (0,hy,0). */
void g3d_rigidbody_set_model_offset(int id, float ox, float oy, float oz) {
    if (!jrb_ok(id)) return;
    g_rb[id].ox = ox; g_rb[id].oy = oy; g_rb[id].oz = oz;
}

static RVec3 jrb_pos(int id) { return g_ps->GetBodyInterface().GetPosition(g_rb[id].id); }
static Quat  jrb_rot(int id) { return g_ps->GetBodyInterface().GetRotation(g_rb[id].id); }

float g3d_rigidbody_x(int id) { return jrb_ok(id) ? (float)jrb_pos(id).GetX() : 0.0f; }
float g3d_rigidbody_y(int id) { return jrb_ok(id) ? (float)jrb_pos(id).GetY() : 0.0f; }
float g3d_rigidbody_z(int id) { return jrb_ok(id) ? (float)jrb_pos(id).GetZ() : 0.0f; }
int   g3d_rigidbody_grounded(int id) {
    if (!jrb_ok(id)) return 0;
    return g_ps->GetBodyInterface().IsActive(g_rb[id].id) ? 0 : 1;   /* asleep ~ at rest */
}

/* orientation as engine Euler (replicates libmod_3d_math.c quat_to_euler so the
   result matches g3d_entity_set_rotation exactly, like the custom backend) */
static void jrb_euler(int id, float *pitch, float *yaw, float *roll) {
    Quat q = jrb_rot(id);
    float x = q.GetX(), y = q.GetY(), z = q.GetZ(), w = q.GetW();
    *roll  = std::atan2(2.0f*(w*x + y*z), 1.0f - 2.0f*(x*x + y*y));
    float sinp = 2.0f*(w*y - z*x);
    *pitch = std::fabs(sinp) >= 1.0f ? std::copysign(1.57079633f, sinp) : std::asin(sinp);
    *yaw   = std::atan2(2.0f*(w*z + x*y), 1.0f - 2.0f*(y*y + z*z));
}
float g3d_rigidbody_angle_x(int id) { if(!jrb_ok(id))return 0.0f; float p,y,r; jrb_euler(id,&p,&y,&r); return p; }
float g3d_rigidbody_angle_y(int id) { if(!jrb_ok(id))return 0.0f; float p,y,r; jrb_euler(id,&p,&y,&r); return y; }
float g3d_rigidbody_angle_z(int id) { if(!jrb_ok(id))return 0.0f; float p,y,r; jrb_euler(id,&p,&y,&r); return r; }

/* place a bottom-origin model centred on the body: centre - R*(0,hy,0) */
static Vec3 jrb_render(int id) {
    RVec3 p = jrb_pos(id);
    Vec3 off = jrb_rot(id) * Vec3(g_rb[id].ox, g_rb[id].oy, g_rb[id].oz);
    return Vec3((float)p.GetX() - off.GetX(), (float)p.GetY() - off.GetY(), (float)p.GetZ() - off.GetZ());
}
float g3d_rigidbody_render_x(int id) { return jrb_ok(id) ? jrb_render(id).GetX() : 0.0f; }
float g3d_rigidbody_render_y(int id) { return jrb_ok(id) ? jrb_render(id).GetY() : 0.0f; }
float g3d_rigidbody_render_z(int id) { return jrb_ok(id) ? jrb_render(id).GetZ() : 0.0f; }

/* ========================================================================= */
/*  Character-controller queries against the Jolt world (used by the custom   */
/*  capsule controller in libmod_3d_physics.c so it collides with level mesh  */
/*  colliders added via g3d_collider_add_mesh). No world Update() is needed -  */
/*  these are narrow-phase queries against the static bodies already present.  */
/* ========================================================================= */

/* How many static trimesh colliders (level geometry) exist. The char only
   consults Jolt when this is > 0, so scenes that never call add_mesh (all the
   heightmap demos) behave exactly as before. */
int g3d_jolt_mesh_count(void) { return g_mesh_count; }

/* Triangulos en el mundo de todos los cuerpos ESTATICOS (mallas de nivel, carreteras, cajas...), sin el relieve
   (la navegacion lo toma de g3d_scene_heightfield a resolucion completa: aqui va recortado a 256). Para la malla de
   navegacion: lo que es suelo o pared para la fisica lo es tambien para la IA. Devuelve el numero de triangulos y en
   *out un bloque de malloc (9 floats por triangulo) que libera quien llama; 0 si no hay. */
int g3d_jolt_static_triangles(float **out) {
    *out = nullptr;
    if (!g_inited || !g_ps) return 0;
    BodyIDVector ids; g_ps->GetBodies(ids);
    std::vector<float> v;
    const BodyLockInterface &li = g_ps->GetBodyLockInterfaceNoLock();
    const int K = Shape::cGetTrianglesMinTrianglesRequested;
    Float3 tri[K * 3];
    for (const BodyID &id : ids) {
        if (g_terrain_has && id == g_terrain_bid) continue;
        BodyLockRead lock(li, id);
        if (!lock.Succeeded()) continue;
        const Body &b = lock.GetBody();
        if (!b.IsStatic() || b.IsSensor()) continue;
        const Shape *s = b.GetShape();
        Shape::GetTrianglesContext ctx;
        s->GetTrianglesStart(ctx, AABox::sBiggest(), b.GetCenterOfMassPosition(), b.GetRotation(), Vec3::sReplicate(1.0f));
        for (;;) {
            int n = s->GetTrianglesNext(ctx, K, tri, nullptr);
            if (n <= 0) break;
            for (int i = 0; i < n * 3; i++) { v.push_back(tri[i].x); v.push_back(tri[i].y); v.push_back(tri[i].z); }
        }
    }
    if (v.empty()) return 0;
    *out = (float *)malloc(v.size() * sizeof(float));
    if (!*out) return 0;
    memcpy(*out, v.data(), v.size() * sizeof(float));
    return (int)(v.size() / 9);
}

/* Highest solid Y directly under (x,z), searching down from y_top to y_min.
   Returns -1e30 if the ray hits nothing (open air below the character). */
float g3d_jolt_ground_below(float x, float z, float y_top, float y_min) {
    if (!g_inited || !g_ps || g_mesh_count <= 0) return -1e30f;
    RVec3 from(x, y_top, z);
    Vec3  dir(0.0f, y_min - y_top, 0.0f);              /* straight down */
    RRayCast ray{ from, dir };
    RayCastResult hit;
    if (g_ps->GetNarrowPhaseQuery().CastRay(ray, hit))
        return (float)from.GetY() + hit.mFraction * (float)dir.GetY();
    return -1e30f;
}

/* Distance along a ray (unit dir) to the first level collider, or maxd if nothing is hit (used by the kart AI to see walls). */
float g3d_jolt_ray_dist(float ox, float oy, float oz, float dx, float dy, float dz, float maxd) {
    if (!g_inited || !g_ps || g_mesh_count <= 0) return maxd;
    float l = sqrtf(dx*dx + dy*dy + dz*dz); if (l < 1e-6f) return maxd;
    RRayCast ray{ RVec3(ox, oy, oz), Vec3(dx / l * maxd, dy / l * maxd, dz / l * maxd) };
    RayCastResult hit;
    if (g_ps->GetNarrowPhaseQuery().CastRay(ray, hit)) return hit.mFraction * maxd;
    return maxd;
}

/* Push a vertical capsule (feet..feet+height, ignoring the low `step` part so
   small ledges are climbable, not walls) out of the level walls. Moves (*x,*z)
   in XZ and returns 1 if it had to. Floor/ceiling contacts (near-vertical
   penetration axis) are left to the ground query. */
int g3d_jolt_slide_capsule(float *x, float *z, float feet,
                           float radius, float height, float step) {
    if (!g_inited || !g_ps || g_mesh_count <= 0) return 0;
    if (radius < 0.02f) radius = 0.02f;
    float bottom = feet + (step > 0.0f ? step : 0.0f);
    float top    = feet + height;
    if (top - bottom < 2.0f * radius + 0.04f) top = bottom + 2.0f * radius + 0.04f;
    float halfcyl = (top - bottom) * 0.5f - radius; if (halfcyl < 0.02f) halfcyl = 0.02f;
    float cy = (bottom + top) * 0.5f;

    /* heap Ref: Jolt shapes are ref-counted; a stack shape (refcount 0) can make
       the narrow-phase query misbehave. */
    RefConst<Shape> cap = new CapsuleShape(halfcyl, radius);
    RMat44 xf = RMat44::sTranslation(RVec3(*x, cy, *z));
    CollideShapeSettings s;
    s.mBackFaceMode = EBackFaceMode::CollideWithBackFaces;   /* TR walls are 1-sided */
    AllHitCollisionCollector<CollideShapeCollector> col;
    g_ps->GetNarrowPhaseQuery().CollideShape(cap, Vec3::sReplicate(1.0f), xf, s,
                                             RVec3::sZero(), col);
    if (col.mHits.empty()) return 0;

    /* resolve the single deepest wall contact (corners settle over a few frames) */
    float bx = 0.0f, bz = 0.0f, bd = 0.0f;
    for (const CollideShapeResult &h : col.mHits) {
        Vec3 ax = h.mPenetrationAxis.NormalizedOr(Vec3::sZero());
        float d = h.mPenetrationDepth;
        if (fabsf(ax.GetY()) > 0.7f) continue;             /* floor/ceiling, not a wall */
        if (d <= bd) continue;
        bd = d; bx = -ax.GetX() * d; bz = -ax.GetZ() * d;  /* move capsule out */
    }
    if (bd <= 0.0f) return 0;
    *x += bx; *z += bz;
    return 1;
}

} /* extern "C" */
