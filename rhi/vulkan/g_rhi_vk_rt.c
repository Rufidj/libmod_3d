/*
 * g_rhi_vk_rt.c - Trazado de rayos del backend Vulkan (se incluye desde g_rhi_vk.c: usa su estado V).
 *
 * Solo consultas de rayos (VK_KHR_ray_query) desde los shaders de siempre, sin pipelines de trazado: es lo que hay en las
 * graficas de PC con RT y lo que funciona en la PS5 (su RADV pasa todo ray_query, pero no ofrece ray_tracing_pipeline).
 *   - BLAS: una por malla (triangulos opacos). Estatica: se construye una vez. Dinamica (piel por CPU): se reajusta
 *     (refit) cada vez que cambian sus posiciones, misma topologia.
 *   - TLAS: una para la escena, rehecha en cada fotograma con las instancias (malla + matriz) que mande el motor.
 *   - Los shaders la ven como `uniform accelerationStructureEXT nombre;` (glsl2spv.py la pone en el set 1, linea 'a' del
 *     .meta); el backend enlaza ahi la TLAS del fotograma.
 * Todo se graba en el command buffer del fotograma, fuera de las pasadas, con barreras: lectura de los shaders del
 * fotograma anterior -> construccion -> lectura de los shaders de este.
 */

typedef uint32_t rt_mem;   /* trozo de memoria del RT (ver rt_sub_alloc) */

struct rhi_blas {
    VkAccelerationStructureKHR as; VkBuffer buf; rt_mem mem; VkDeviceAddress addr;
    uint32_t nv, ntri; int dynamic, built;
    /* solo dinamicas: posiciones (una copia por fotograma en vuelo), indices y memoria de trabajo propias */
    VkBuffer vb[FRAMES]; rt_mem vm[FRAMES]; void *vmap[FRAMES]; VkDeviceAddress vaddr[FRAMES];
    VkBuffer sb; rt_mem sm; VkDeviceAddress saddr;
    int last_f;                               /* dinamicas: copia de posiciones del ultimo reajuste */
    /* geometria en la memoria de la GPU (entrada de la construccion y lo que leen los reflejos al chocar):
       [posiciones xyz (solo estaticas)][indices uint32][uv] */
    VkBuffer gb; rt_mem gm; VkDeviceAddress gpos, gidx, guv;
};

static struct {
    int on;                                   /* dispositivo creado con las extensiones */
    VkDeviceSize scratch_align;
    VkAccelerationStructureKHR tlas; VkBuffer tbuf; rt_mem tmem; uint32_t tcap;   /* TLAS y su capacidad (instancias) */
    VkBuffer tsb; rt_mem tsm; VkDeviceAddress tsaddr; VkDeviceSize tscap;         /* su memoria de trabajo */
    VkBuffer ib[FRAMES]; rt_mem im[FRAMES]; void *imap[FRAMES]; VkDeviceAddress iaddr[FRAMES]; uint32_t icap[FRAMES];
    VkAccelerationStructureInstanceKHR *inst; uint32_t ninst, capinst;
    uint64_t pre_frame;                       /* fotograma en que ya se puso la barrera previa a las construcciones */
    /* reflejos: tabla de instancias (una por fotograma en vuelo) y texturas sin enlazar (indexadas en el shader), en el set 2 */
    int refl; uint32_t maxtex;
    VkDescriptorSetLayout dsl2; VkDescriptorPool dpool2; VkDescriptorSet set2[FRAMES];
    VkBuffer xb[FRAMES]; rt_mem xm[FRAMES]; void *xmap[FRAMES];
    uint32_t ntex, *tfree, ntfree; struct { uint32_t slot; uint64_t frame; } *tpend; uint32_t ntpend, captpend;
    int nbuild_blas, nrefit;                  /* estadistica del fotograma (G3D_VK_FPS) */
} RT;
/* Memoria del RT: subasignada de bloques grandes. Con un vkAllocateMemory por buffer (4 por BLAS, ~1500 en la seleccion de
   Karts) la PS5 se quedaba sin memoria: alli cada reserva con direccion de dispositivo ocupa mucho mas de lo pedido.
   Un rt_mem es el indice (+1) de un trozo; se libera aplazado (D_RTSUB) cuando la GPU ya no lo usa. */
#define RT_BLOCK ((VkDeviceSize)64 << 20)
typedef struct { VkDeviceSize off, size; } rt_range;
static struct rt_blk { VkDeviceMemory mem; VkDeviceSize size; uint32_t type; int host; char *map; rt_range *fr; int nfr, capfr; } *rtb;
static int nrtb;
static struct rt_sub { int blk; VkDeviceSize off, size; } *rts;
static uint32_t nrts, caprts, *rts_libres, nlibres;
static struct { long long bytes, reservado; int n; } RTM;   /* estadistica (G3D_VK_FPS / RT-MEM) */

/* p = realloc(p, n) loses p when memory runs out and the next write crashes far away: stop here and say why. */
static void *rt_xrealloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q && n) { rhi_log(1, "VK: out of memory (%lu bytes) in the ray tracing tables", (unsigned long)n); abort(); }
    return q;
}

static void rt_fr_insert(struct rt_blk *k, int at, VkDeviceSize off, VkDeviceSize size) {
    if (k->nfr == k->capfr) { k->capfr = k->capfr ? k->capfr * 2 : 16; k->fr = rt_xrealloc(k->fr, k->capfr * sizeof(rt_range)); }
    memmove(k->fr + at + 1, k->fr + at, (k->nfr - at) * sizeof(rt_range)); k->fr[at].off = off; k->fr[at].size = size; k->nfr++;
}
static void rt_fr_remove(struct rt_blk *k, int at) { memmove(k->fr + at, k->fr + at + 1, (k->nfr - at - 1) * sizeof(rt_range)); k->nfr--; }
/* primer hueco que quepa (alineado) en un bloque del tipo; -1 si no hay */
static int rt_blk_take(int bi, VkDeviceSize size, VkDeviceSize al, VkDeviceSize *off) {
    struct rt_blk *k = &rtb[bi];
    for (int i = 0; i < k->nfr; i++) {
        VkDeviceSize a = (k->fr[i].off + al - 1) / al * al, e = k->fr[i].off + k->fr[i].size;
        if (a + size > e) continue;
        VkDeviceSize ro = k->fr[i].off;
        rt_fr_remove(k, i);
        if (a + size < e) rt_fr_insert(k, i, a + size, e - (a + size));
        if (a > ro) rt_fr_insert(k, i, ro, a - ro);
        *off = a; return 0;
    }
    return -1;
}
static rt_mem rt_sub_alloc(VkDeviceSize size, VkDeviceSize al, uint32_t type, int host) {
    int bi = -1; VkDeviceSize off = 0;
    for (int i = 0; i < nrtb && bi < 0; i++) if (rtb[i].mem && rtb[i].type == type && rtb[i].host == host && !rt_blk_take(i, size, al, &off)) bi = i;
    if (bi < 0) {   /* bloque nuevo */
        VkDeviceSize bs = size > RT_BLOCK ? (size + 0xFFFF) & ~(VkDeviceSize)0xFFFF : RT_BLOCK;
        VkMemoryAllocateFlagsInfo fi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, 0, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fi, bs, type };
        VkDeviceMemory m;
        if (vkAllocateMemory(V.dev, &ai, NULL, &m) != VK_SUCCESS) { rhi_log(1, "VK: ray tracing out of memory (block of %.0f MB, %.0f MB already)\n", bs / 1048576.0, RTM.reservado / 1048576.0); return 0; }
        rtb = rt_xrealloc(rtb, (nrtb + 1) * sizeof(*rtb)); bi = nrtb++;
        memset(&rtb[bi], 0, sizeof(rtb[bi])); rtb[bi].mem = m; rtb[bi].size = bs; rtb[bi].type = type; rtb[bi].host = host;
        if (host) VKC(vkMapMemory(V.dev, m, 0, VK_WHOLE_SIZE, 0, (void **)&rtb[bi].map));
        rt_fr_insert(&rtb[bi], 0, 0, bs); RTM.reservado += (long long)bs;
        rt_blk_take(bi, size, al, &off);
    }
    uint32_t id;
    if (nlibres) id = rts_libres[--nlibres];
    else { if (nrts == caprts) { caprts = caprts ? caprts * 2 : 256; rts = rt_xrealloc(rts, caprts * sizeof(*rts)); rts_libres = rt_xrealloc(rts_libres, caprts * sizeof(uint32_t)); } id = nrts++; }
    rts[id].blk = bi; rts[id].off = off; rts[id].size = size; RTM.bytes += (long long)size; RTM.n++;
    return id + 1;
}
static void rt_sub_free(uint32_t t) {
    if (!t) return;
    struct rt_sub *u = &rts[t - 1]; struct rt_blk *k = &rtb[u->blk];
    int at = 0; while (at < k->nfr && k->fr[at].off < u->off) at++;
    rt_fr_insert(k, at, u->off, u->size);
    if (at + 1 < k->nfr && k->fr[at].off + k->fr[at].size == k->fr[at + 1].off) { k->fr[at].size += k->fr[at + 1].size; rt_fr_remove(k, at + 1); }
    if (at > 0 && k->fr[at - 1].off + k->fr[at - 1].size == k->fr[at].off) { k->fr[at - 1].size += k->fr[at].size; rt_fr_remove(k, at); }
    RTM.bytes -= (long long)u->size; RTM.n--;
    rts_libres[nlibres++] = t - 1;
}

int rhi_vk_rt_supported(void) { return V.ready && RT.on && !getenv("G3D_VK_NORT"); }

static int rt_buf(VkDeviceSize size, VkBufferUsageFlags use, int host, VkBuffer *b, rt_mem *m, void **map, VkDeviceAddress *addr) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size ? size : 256, use | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(V.dev, &bi, NULL, b) != VK_SUCCESS) return -1;
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(V.dev, *b, &mr);
    uint32_t type = find_mem(mr.memoryTypeBits, host ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkDeviceSize al = mr.alignment > 256 ? mr.alignment : 256;
    *m = rt_sub_alloc(mr.size, al, type, host);
    if (!*m) { vkDestroyBuffer(V.dev, *b, NULL); *b = VK_NULL_HANDLE; return -1; }
    struct rt_sub *u = &rts[*m - 1];
    VKC(vkBindBufferMemory(V.dev, *b, rtb[u->blk].mem, u->off));
    if (map) *map = host ? rtb[u->blk].map + u->off : NULL;
    VkBufferDeviceAddressInfo da = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, 0, *b };
    if (addr) *addr = vkGetBufferDeviceAddress(V.dev, &da);
    return 0;
}
static void rt_buf_defer(VkBuffer *b, rt_mem *m, void **map) {
    if (!*b) return;
    if (map) *map = NULL;
    defer_destroy(D_RTSUB, (uint64_t)*b, (uint64_t)*m); *b = VK_NULL_HANDLE; *m = 0;
}
static VkDeviceAddress rt_align(VkDeviceAddress a) { VkDeviceSize al = RT.scratch_align ? RT.scratch_align : 256; return (a + al - 1) / al * al; }
static void rt_barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, sa, da };
    vkCmdPipelineBarrier(cb, src, dst, 0, 1, &mb, 0, NULL, 0, NULL); dbg_barriers++;
}
#define RT_SHADER_STAGES (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)
/* antes de la primera construccion del fotograma: lo que los shaders del fotograma anterior lean de las estructuras ha terminado */
static VkCommandBuffer rt_begin(void) {
    VkCommandBuffer cb = rec_begin();
    if (RT.pre_frame != V.frame_no + 1) {
        rt_barrier(cb, RT_SHADER_STAGES | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                   VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
        RT.pre_frame = V.frame_no + 1;
    }
    return cb;
}
static void rt_pack(float *dst, const float *pos, size_t stride, uint32_t nv) {
    size_t sf = stride / sizeof(float);
    for (uint32_t i = 0; i < nv; i++) { dst[i * 3] = pos[i * sf]; dst[i * 3 + 1] = pos[i * sf + 1]; dst[i * 3 + 2] = pos[i * sf + 2]; }
}
static void rt_blas_record(rhi_blas *b, VkDeviceAddress vaddr, VkDeviceAddress iaddr, VkDeviceAddress saddr, int update) {
    VkAccelerationStructureGeometryKHR geo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    geo.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR; geo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    VkAccelerationStructureGeometryTrianglesDataKHR *t = &geo.geometry.triangles;
    t->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    t->vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; t->vertexData.deviceAddress = vaddr; t->vertexStride = 12; t->maxVertex = b->nv ? b->nv - 1 : 0;
    t->indexType = VK_INDEX_TYPE_UINT32; t->indexData.deviceAddress = iaddr;
    VkAccelerationStructureBuildGeometryInfoKHR bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bi.flags = b->dynamic ? (VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR) : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi.mode = update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.srcAccelerationStructure = update ? b->as : VK_NULL_HANDLE; bi.dstAccelerationStructure = b->as;
    bi.geometryCount = 1; bi.pGeometries = &geo; bi.scratchData.deviceAddress = saddr;
    VkAccelerationStructureBuildRangeInfoKHR r = { b->ntri, 0, 0, 0 }; const VkAccelerationStructureBuildRangeInfoKHR *pr = &r;
    vkCmdBuildAccelerationStructuresKHR(rt_begin(), 1, &bi, &pr);
    if (update) RT.nrefit++; else RT.nbuild_blas++;
}

/* pos: x,y,z de cada vertice cada 'stride' bytes (G3DVertex: 32); uv: u,v con el mismo paso (NULL: sin textura en los
   reflejos); idx: triangulos (nidx multiplo de 3) */
rhi_blas *rhi_vk_blas_create(const float *pos, const float *uv, size_t stride, uint32_t nv, const uint32_t *idx, uint32_t nidx, int dynamic) {
    if (!rhi_vk_rt_supported() || !pos || !idx || nv < 3 || nidx < 3) return NULL;
    rhi_blas *b = calloc(1, sizeof(*b)); b->nv = nv; b->ntri = nidx / 3; b->dynamic = dynamic;
    /* tamanos */
    VkAccelerationStructureGeometryKHR geo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    geo.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR; geo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geo.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geo.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; geo.geometry.triangles.vertexStride = 12; geo.geometry.triangles.maxVertex = nv - 1;
    geo.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
    VkAccelerationStructureBuildGeometryInfoKHR bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bi.flags = dynamic ? (VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR) : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi.geometryCount = 1; bi.pGeometries = &geo;
    VkAccelerationStructureBuildSizesInfoKHR sz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    vkGetAccelerationStructureBuildSizesKHR(V.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &b->ntri, &sz);
    /* la estructura */
    if (rt_buf(sz.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, 0, &b->buf, &b->mem, NULL, NULL)) { free(b); return NULL; }
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, 0, 0, b->buf, 0, sz.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, 0 };
    if (vkCreateAccelerationStructureKHR(V.dev, &ci, NULL, &b->as) != VK_SUCCESS) { rt_buf_defer(&b->buf, &b->mem, NULL); free(b); return NULL; }
    VkAccelerationStructureDeviceAddressInfoKHR ai = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, 0, b->as };
    b->addr = vkGetAccelerationStructureDeviceAddressKHR(V.dev, &ai);
    /* geometria: se escribe en un buffer intermedio y se copia a la memoria de la GPU, de donde la lee la construccion
       (y los reflejos: indices y uv para la textura del punto de choque, posiciones para su normal) */
    VkDeviceSize opos = 0, oidx = dynamic ? 0 : ((VkDeviceSize)nv * 12 + 15) & ~(VkDeviceSize)15;
    VkDeviceSize ouv = (oidx + (VkDeviceSize)nidx * 4 + 15) & ~(VkDeviceSize)15, gsz = ouv + (uv ? (VkDeviceSize)nv * 8 : 0);
    VkBuffer st, vb = VK_NULL_HANDLE, sb; rt_mem stm, vm = 0, sm; void *stmap, *vmap = NULL; VkDeviceAddress sta, va = 0, sa;
    VkDeviceSize scr = (dynamic && sz.updateScratchSize > sz.buildScratchSize ? sz.updateScratchSize : sz.buildScratchSize) + RT.scratch_align;
    if (rt_buf(gsz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1, &st, &stm, &stmap, &sta)) { rhi_log(1, "VK: out of memory for a BLAS\n"); return b; }
    if (rt_buf(gsz, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, &b->gb, &b->gm, NULL, &b->gpos)
        || (dynamic && rt_buf((VkDeviceSize)nv * 12, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1, &vb, &vm, &vmap, &va))
        || rt_buf(scr, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, &sb, &sm, NULL, &sa)) { rt_buf_defer(&st, &stm, &stmap); rhi_log(1, "VK: out of memory for a BLAS\n"); return b; }
    char *g = (char *)stmap;
    if (!dynamic) rt_pack((float *)(g + opos), pos, stride, nv);
    memcpy(g + oidx, idx, (size_t)b->ntri * 12);
    if (uv) { float *u = (float *)(g + ouv); size_t sf = stride / sizeof(float); for (uint32_t i = 0; i < nv; i++) { u[i * 2] = uv[i * sf]; u[i * 2 + 1] = uv[i * sf + 1]; } }
    VkDeviceAddress g0 = b->gpos; b->gidx = g0 + oidx; b->guv = uv ? g0 + ouv : 0; if (dynamic) b->gpos = 0;
    VkCommandBuffer cb = rt_begin();
    VkBufferCopy cr = { 0, 0, gsz }; vkCmdCopyBuffer(cb, st, b->gb, 1, &cr);
    rt_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | RT_SHADER_STAGES,
               VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT);
    rt_buf_defer(&st, &stm, &stmap);
    if (dynamic) rt_pack(vmap, pos, stride, nv);
    rt_blas_record(b, dynamic ? va : g0 + opos, b->gidx, rt_align(sa), 0); b->built = 1;
    if (dynamic) {   /* se queda con la memoria de trabajo (reajustes); la copia de posiciones de este fotograma es la primera */
        int f = V.cur; b->vb[f] = vb; b->vm[f] = vm; b->vmap[f] = vmap; b->vaddr[f] = va; b->last_f = f;
        b->sb = sb; b->sm = sm; b->saddr = rt_align(sa);
    } else rt_buf_defer(&sb, &sm, NULL);   /* estatica: la memoria de trabajo se suelta cuando la GPU haya construido */
    return b;
}
/* dinamica: posiciones nuevas (misma topologia y mismo numero de vertices) -> refit en este fotograma */
void rhi_vk_blas_update(rhi_blas *b, const float *pos, size_t stride) {
    if (!b || !b->dynamic || !b->built || !pos) return;
    int f = V.cur;
    if (!b->vb[f] && rt_buf((VkDeviceSize)b->nv * 12, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1, &b->vb[f], &b->vm[f], &b->vmap[f], &b->vaddr[f])) return;
    rt_pack(b->vmap[f], pos, stride, b->nv);
    rt_blas_record(b, b->vaddr[f], b->gidx, b->saddr, 1); b->last_f = f;
}
void rhi_vk_blas_destroy(rhi_blas *b) {
    if (!b) return;
    if (b->as) defer_destroy(D_AS, (uint64_t)b->as, 0);
    rt_buf_defer(&b->buf, &b->mem, NULL);
    for (int f = 0; f < FRAMES; f++) rt_buf_defer(&b->vb[f], &b->vm[f], &b->vmap[f]);
    rt_buf_defer(&b->gb, &b->gm, NULL); rt_buf_defer(&b->sb, &b->sm, NULL);
    free(b);
}

/* --- texturas de los reflejos: un hueco por textura en un array del set 2 (sin enlazar: el shader indexa con el de la
   instancia). Un hueco liberado no se reusa hasta que la GPU ha acabado los fotogramas que podian leerlo. */
static void rt_tex_forget(rhi_texture *t) {
    if (!t || !t->rt_slot) return;
    if (RT.ntpend == RT.captpend) { RT.captpend = RT.captpend ? RT.captpend * 2 : 64; RT.tpend = rt_xrealloc(RT.tpend, RT.captpend * sizeof(*RT.tpend)); }
    RT.tpend[RT.ntpend].slot = (uint32_t)t->rt_slot - 1; RT.tpend[RT.ntpend].frame = V.frame_no; RT.ntpend++;
    t->rt_slot = 0;
}
int rhi_vk_rt_texture_slot(rhi_texture *t) {
    if (!RT.refl || !t || !t->view || t->cube || t->depth || t->layers > 1) return -1;
    if (t->rt_slot) return t->rt_slot - 1;
    for (uint32_t i = 0; i < RT.ntpend; ) {    /* huecos ya fuera de uso */
        if (RT.tpend[i].frame + FRAMES < V.frame_no) { RT.tfree = rt_xrealloc(RT.tfree, (RT.ntfree + 1) * sizeof(uint32_t)); RT.tfree[RT.ntfree++] = RT.tpend[i].slot; RT.tpend[i] = RT.tpend[--RT.ntpend]; }
        else i++;
    }
    uint32_t slot;
    if (RT.ntfree) slot = RT.tfree[--RT.ntfree];
    else if (RT.ntex < RT.maxtex) slot = RT.ntex++;
    else return -1;
    VkDescriptorImageInfo ii = { t->smp, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr[FRAMES];
    for (int f = 0; f < FRAMES; f++) wr[f] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, RT.set2[f], 1, slot, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, NULL, NULL };
    vkUpdateDescriptorSets(V.dev, FRAMES, wr, 0, NULL);
    t->rt_slot = (int)slot + 1;
    return (int)slot;
}
int rhi_vk_rt_reflections(void) { return rhi_vk_rt_supported() && RT.refl; }

void rhi_vk_tlas_begin(void) { RT.ninst = 0; }
/* Lo que el shader de reflejos lee de cada instancia (std430, 48 bytes; ver g3d_rt_reflejo en libmod_3d_shader.c) */
typedef struct { VkDeviceAddress pos, idx, uv; uint32_t tex, color, flags, em[2], pad; } rt_inst_gpu;   /* em: emisivo RGB en medios flotantes */
static uint16_t rt_half(float f) {   /* float -> half (sin NaN; satura a 65504) */
    if (!(f > 0.0f)) return 0;
    if (f > 65504.0f) f = 65504.0f;
    union { float f; uint32_t u; } v = { f };
    int e = (int)((v.u >> 23) & 0xFF) - 127 + 15;
    if (e <= 0) return 0;
    return (uint16_t)((e << 10) | ((v.u >> 13) & 0x3FF));
}
#define RT_MAXINST 16384
/* m: matriz 4x4 por columnas (Mat4 del motor); mask: para filtrar en el shader (0xFF = todo);
   tex: hueco de rhi_vk_rt_texture_slot (-1 = sin textura); rgba: color del material (canales en raiz cuadrada); flags: 1 = emisivo */
void rhi_vk_tlas_add(rhi_blas *b, const float *m, uint32_t mask, int tex, uint32_t rgba, uint32_t flags, const float *emis) {
    if (!b || !b->built || RT.ninst >= RT_MAXINST) return;
    if (RT.ninst == RT.capinst) { RT.capinst = RT.capinst ? RT.capinst * 2 : 1024; RT.inst = rt_xrealloc(RT.inst, RT.capinst * sizeof(*RT.inst)); }
    uint32_t k = RT.ninst++;
    VkAccelerationStructureInstanceKHR *in = &RT.inst[k]; memset(in, 0, sizeof(*in));
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) in->transform.matrix[r][c] = m[c * 4 + r];
    in->instanceCustomIndex = k; in->mask = mask & 0xFF; in->instanceShaderBindingTableRecordOffset = 0;
    in->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR; in->accelerationStructureReference = b->addr;
    if (RT.refl && RT.xmap[V.cur]) {
        rt_inst_gpu *x = (rt_inst_gpu *)RT.xmap[V.cur] + k;
        x->pos = b->dynamic ? b->vaddr[b->last_f] : b->gpos; x->idx = b->gidx; x->uv = b->guv;
        x->tex = tex >= 0 ? (uint32_t)tex : 0xFFFFFFFFu; x->color = rgba; x->flags = flags;
        x->em[0] = emis ? (uint32_t)rt_half(emis[0]) | ((uint32_t)rt_half(emis[1]) << 16) : 0; x->em[1] = emis ? rt_half(emis[2]) : 0;
    }
}
/* (re)hace la TLAS con las instancias anadidas; con cb = VK_NULL_HANDLE graba en el command buffer del fotograma */
static void rt_tlas_build_cb(VkCommandBuffer cb) {
    int f = V.cur; uint32_t n = RT.ninst;
    /* instancias: una copia por fotograma en vuelo (la CPU escribe la de este mientras la GPU puede leer la del anterior) */
    if (n > RT.icap[f] || !RT.ib[f]) {
        rt_buf_defer(&RT.ib[f], &RT.im[f], &RT.imap[f]);
        RT.icap[f] = n > 64 ? n + n / 2 : 64;
        if (rt_buf((VkDeviceSize)RT.icap[f] * sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, 1, &RT.ib[f], &RT.im[f], &RT.imap[f], &RT.iaddr[f])) { RT.icap[f] = 0; return; }
    }
    if (n) memcpy(RT.imap[f], RT.inst, n * sizeof(VkAccelerationStructureInstanceKHR));
    VkAccelerationStructureGeometryKHR geo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geo.geometry.instances.arrayOfPointers = VK_FALSE; geo.geometry.instances.data.deviceAddress = RT.iaddr[f];
    VkAccelerationStructureBuildGeometryInfoKHR bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR; bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR; bi.geometryCount = 1; bi.pGeometries = &geo;
    /* la TLAS crece si hacen falta mas instancias (la vieja se suelta cuando la GPU ya no la usa) */
    if (!RT.tlas || n > RT.tcap) {
        uint32_t cap = n > 64 ? n + n / 2 : 64;
        VkAccelerationStructureBuildSizesInfoKHR sz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
        vkGetAccelerationStructureBuildSizesKHR(V.dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &cap, &sz);
        if (RT.tlas) { defer_destroy(D_AS, (uint64_t)RT.tlas, 0); RT.tlas = VK_NULL_HANDLE; rt_buf_defer(&RT.tbuf, &RT.tmem, NULL); }
        if (rt_buf(sz.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, 0, &RT.tbuf, &RT.tmem, NULL, NULL)) return;
        VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, 0, 0, RT.tbuf, 0, sz.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0 };
        if (vkCreateAccelerationStructureKHR(V.dev, &ci, NULL, &RT.tlas) != VK_SUCCESS) { RT.tlas = VK_NULL_HANDLE; return; }
        RT.tcap = cap;
        if (sz.buildScratchSize + RT.scratch_align > RT.tscap) {
            rt_buf_defer(&RT.tsb, &RT.tsm, NULL); RT.tscap = sz.buildScratchSize + RT.scratch_align;
            if (rt_buf(RT.tscap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, &RT.tsb, &RT.tsm, NULL, &RT.tsaddr)) { RT.tscap = 0; return; }
        }
    }
    bi.dstAccelerationStructure = RT.tlas; bi.scratchData.deviceAddress = rt_align(RT.tsaddr);
    VkAccelerationStructureBuildRangeInfoKHR r = { n, 0, 0, 0 }; const VkAccelerationStructureBuildRangeInfoKHR *pr = &r;
    if (!cb) cb = rt_begin();
    /* las BLAS de este fotograma terminadas -> TLAS -> la leen los shaders */
    rt_barrier(cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
               VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    vkCmdBuildAccelerationStructuresKHR(cb, 1, &bi, &pr);
    rt_barrier(cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
               RT_SHADER_STAGES, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    pq_mark("RT: TLAS");
}
void rhi_vk_tlas_build(void) {
    if (!rhi_vk_rt_supported()) return;
    rt_tlas_build_cb(VK_NULL_HANDLE);
    static int fps = -1, k; if (fps < 0) fps = getenv("G3D_VK_FPS") != NULL;
    if (fps && k++ % 300 == 0) fprintf(stderr, "RT-MEM: %d chunks, %.1f MB in use, %.0f MB in %d blocks, %u instances\n", RTM.n, RTM.bytes / 1048576.0, RTM.reservado / 1048576.0, nrtb, RT.ninst);
}
int rhi_vk_rt_stats(int *blas_built, int *refits) { if (blas_built) *blas_built = RT.nbuild_blas; if (refits) *refits = RT.nrefit; int n = (int)RT.ninst; RT.nbuild_blas = RT.nrefit = 0; return n; }

/* --- enganche con el resto del backend --- */
/* al crear el dispositivo: que hay y que se pide (encadena las estructuras de caracteristicas en *next) */
static VkPhysicalDeviceVulkan12Features rt_f12;
static VkPhysicalDeviceAccelerationStructureFeaturesKHR rt_fas;
static VkPhysicalDeviceRayQueryFeaturesKHR rt_frq;
static int rt_device_ext(const char **dext, int n, void **next) {
    RT.on = 0;
    if (getenv("G3D_VK_NORT")) return n;
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(V.pd, NULL, &ne, NULL);
    VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof(*ep)); vkEnumerateDeviceExtensionProperties(V.pd, NULL, &ne, ep);
    int has_as = 0, has_rq = 0, has_dho = 0;
    for (uint32_t i = 0; i < ne; i++) {
        if (!strcmp(ep[i].extensionName, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)) has_as = 1;
        else if (!strcmp(ep[i].extensionName, VK_KHR_RAY_QUERY_EXTENSION_NAME)) has_rq = 1;
        else if (!strcmp(ep[i].extensionName, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)) has_dho = 1;
    }
    free(ep);
    if (!has_as || !has_rq || !has_dho) { rhi_log(3, "VK: no ray tracing (ray_query=%d acceleration_structure=%d)\n", has_rq, has_as); return n; }
    VkPhysicalDeviceRayQueryFeaturesKHR q_rq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR q_as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &q_rq };
    VkPhysicalDeviceVulkan12Features q12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &q_as };
    VkPhysicalDeviceFeatures2 q = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q12 };
    vkGetPhysicalDeviceFeatures2(V.pd, &q);
    if (!q12.bufferDeviceAddress || !q_as.accelerationStructure || !q_rq.rayQuery) { rhi_log(3, "VK: no ray tracing (features)\n"); return n; }
    VkPhysicalDeviceVulkan12Properties p12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES };
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR, &p12 };
    VkPhysicalDeviceProperties2 pp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &asp };
    vkGetPhysicalDeviceProperties2(V.pd, &pp);
    RT.scratch_align = asp.minAccelerationStructureScratchOffsetAlignment ? asp.minAccelerationStructureScratchOffsetAlignment : 256;
    memset(&rt_frq, 0, sizeof(rt_frq)); rt_frq.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR; rt_frq.rayQuery = VK_TRUE; rt_frq.pNext = *next;
    memset(&rt_fas, 0, sizeof(rt_fas)); rt_fas.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR; rt_fas.accelerationStructure = VK_TRUE; rt_fas.pNext = &rt_frq;
    memset(&rt_f12, 0, sizeof(rt_f12)); rt_f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES; rt_f12.bufferDeviceAddress = VK_TRUE; rt_f12.pNext = &rt_fas;
    /* reflejos: el shader lee la geometria por direccion y la textura del objeto tocado de un array sin enlazar */
    uint32_t lim = p12.maxPerStageDescriptorUpdateAfterBindSamplers < p12.maxDescriptorSetUpdateAfterBindSampledImages ? p12.maxPerStageDescriptorUpdateAfterBindSamplers : p12.maxDescriptorSetUpdateAfterBindSampledImages;
    RT.maxtex = lim > 4096 ? 4096 : lim;
    RT.refl = q12.shaderSampledImageArrayNonUniformIndexing && q12.descriptorBindingSampledImageUpdateAfterBind && q12.descriptorBindingPartiallyBound
              && RT.maxtex >= 4096 && !getenv("G3D_VK_NOREFL");
    if (RT.refl) { rt_f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE; rt_f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE; rt_f12.descriptorBindingPartiallyBound = VK_TRUE; }
    else rhi_log(3, "VK: ray tracing without reflections (descriptor indexing: %d %d %d, limit %u)\n", q12.shaderSampledImageArrayNonUniformIndexing, q12.descriptorBindingSampledImageUpdateAfterBind, q12.descriptorBindingPartiallyBound, lim);
    *next = &rt_f12;
    dext[n++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME; dext[n++] = VK_KHR_RAY_QUERY_EXTENSION_NAME; dext[n++] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
    RT.on = 1;
    return n;
}
/* con el dispositivo listo: una TLAS vacia, para que un shader que la pida tenga siempre algo valido enlazado */
static void rt_after_init(void) {
    if (!RT.on) return;
    RT.ninst = 0;
    VkCommandBuffer cb = one_begin();
    rt_tlas_build_cb(cb);
    one_end(cb);
    if (!RT.tlas) { RT.on = 0; rhi_log(2, "VK: cannot create the TLAS: no ray tracing\n"); return; }
    if (RT.refl) {   /* set 2: tabla de instancias (por fotograma) + array de texturas */
        VkDescriptorSetLayoutBinding lb[2] = {
            { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL, NULL },
            { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096, VK_SHADER_STAGE_ALL, NULL } };
        VkDescriptorBindingFlags bf[2] = { 0, VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT };
        VkDescriptorSetLayoutBindingFlagsCreateInfo lf = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, 0, 2, bf };
        VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &lf, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, 2, lb };
        VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, FRAMES }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096 * FRAMES } };
        VkDescriptorPoolCreateInfo pci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT, FRAMES, 2, ps };
        VkDescriptorSetLayout ls[FRAMES]; for (int f = 0; f < FRAMES; f++) ls[f] = VK_NULL_HANDLE;
        int ok = vkCreateDescriptorSetLayout(V.dev, &lci, NULL, &RT.dsl2) == VK_SUCCESS && vkCreateDescriptorPool(V.dev, &pci, NULL, &RT.dpool2) == VK_SUCCESS;
        for (int f = 0; f < FRAMES; f++) ls[f] = RT.dsl2;
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, RT.dpool2, FRAMES, ls };
        ok = ok && vkAllocateDescriptorSets(V.dev, &ai, RT.set2) == VK_SUCCESS;
        for (int f = 0; ok && f < FRAMES; f++) {
            if (rt_buf((VkDeviceSize)RT_MAXINST * sizeof(rt_inst_gpu), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1, &RT.xb[f], &RT.xm[f], &RT.xmap[f], NULL)) { ok = 0; break; }
            memset(RT.xmap[f], 0, (size_t)RT_MAXINST * sizeof(rt_inst_gpu));
            VkDescriptorBufferInfo bi = { RT.xb[f], 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet wr = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, RT.set2[f], 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
            vkUpdateDescriptorSets(V.dev, 1, &wr, 0, NULL);
        }
        if (!ok) { RT.refl = 0; rhi_log(2, "VK: cannot prepare the reflection table: no reflections\n"); }
    }
    rhi_log(3, "VK: ray tracing available (ray_query%s)\n", RT.refl ? ", reflections" : "");
}
static VkAccelerationStructureKHR rt_current_tlas(void) { return RT.tlas; }
