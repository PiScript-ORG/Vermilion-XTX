// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Our code: WindowServer GPU present on every monitor of the kernel's table of lit monitors (kext b136, selectors 22..26 through
   RADV's radv_darwin_n48n_call). Included at the end of nvmtl_vk.c, after nvmtl_scanout.c, which stays the way for a monitor
   the firmware lit. Rules: nvmtl_headscan.h; tests/mock/scanheads_test.sh runs this file against the kernel's rules.

   One engine per head: its own lock, command pool, three slots, worker thread and counters; what goes wrong on one monitor
   stays there. The caller's thread submits the copy (so it runs after the work that drew the frame and before whatever is
   submitted next); the head's worker waits for it and asks the kernel to flip. A frame that finds no free slot waits in
   `want`, where a newer one replaces it: the last frame before the desktop stands still is always shown.

   An engine that gives up releases the head: the kernel keeps its last frame on the screen until PhxAccel has copied a whole
   one, so there is no black and no old picture in between. */
#include <pthread.h>
#include "scan_head_spv.h"   /* glslangValidator -V --vn scan_head_spv scan_head.comp -o scan_head_spv.h */

enum { HS_ACQUIRE = 22, HS_REGISTER = 23, HS_PRESENT = 24, HS_STATUS = 25, HS_RELEASE = 26 };
struct nvmtl_hs_reg { uint32_t handle, reserved0; uint64_t offset; uint32_t pitch_bytes, height, width, format; };
typedef struct { const void *ref; uint32_t sid; void *base; uint32_t w, h, pitch; int l10r, sure; uint64_t seq; } nvmtl_hs_frame;
typedef struct {
    pthread_mutex_t lock; pthread_cond_t wake, idle;
    int thread, waiting;                         /* the worker runs; it waits for a fence without the lock */
    int state;                                   /* 0 not started (or trying again at retryAt), 1 presenting, -1 off for this process */
    unsigned head; uint32_t restarts; uint64_t retryAt;
    nvmtl_hs_geo geo;
    VkCommandPool pool; VkDescriptorPool dp; VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkPipeline conv;
    struct { VkBuffer buf; VkDeviceMemory mem; uint32_t tag; VkCommandBuffer cb; VkFence fence; VkDescriptorSet ds; uint32_t sid; } slot[NVMTL_HS_SLOTS];
    int busy[NVMTL_HS_SLOTS];
    unsigned order[NVMTL_HS_SLOTS], running, next;   /* the copies on their way, oldest first */
    struct { const void *ref; uint32_t sid; void *base; nvk_buffer buf; } src[8];
    unsigned srcNext;
    nvmtl_hs_frame want; uint64_t wantAt;
    uint64_t lastSeq;                            /* of the newest frame taken: an older one that comes late is dropped */
    uint32_t refused;
    uint64_t presents, late, drops;
} nvmtl_hs;
static nvmtl_hs g_hs[NVMTL_HM_HEADS] = {
    { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER, .idle = PTHREAD_COND_INITIALIZER, .head = 0 },
    { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER, .idle = PTHREAD_COND_INITIALIZER, .head = 1 },
    { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER, .idle = PTHREAD_COND_INITIALIZER, .head = 2 },
    { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER, .idle = PTHREAD_COND_INITIALIZER, .head = 3 },
};
static int (*g_hs_call)(VkDevice, uint32_t, const uint64_t *, uint32_t, const void *, size_t, uint64_t *, uint32_t *, void *, size_t *);
static int (*g_hs_handle)(VkDevice, VkDeviceMemory, uint32_t *);

static uint64_t nvmtl_hs_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static int nvmtl_hs_ask(uint32_t sel, unsigned head, uint64_t a, uint64_t b, uint32_t nin, uint64_t *out, uint32_t nout)
{
    const uint64_t in[3] = { head, a, b }; uint32_t n = nout;
    return g_hs_call ? g_hs_call(g_dev, sel, in, nin, NULL, 0, out, &n, NULL, NULL) : -1;
}
static int nvmtl_hs_status(unsigned head, struct nvmtl_scan_status *st, nvmtl_hs_geo *geo)
{
    const uint64_t in[1] = { head }; uint64_t out[4] = { 0, 0, 0, 0 }; uint32_t n = 4; size_t sz = sizeof *st;
    memset(st, 0, sizeof *st);
    const int r = g_hs_call ? g_hs_call(g_dev, HS_STATUS, in, 1, NULL, 0, out, &n, st, &sz) : -1;
    *geo = nvmtl_hs_geometry(out);
    return r;
}
static void nvmtl_hs_frame_free(nvmtl_hs_frame *f) { if (f->ref) CFRelease(f->ref); memset(f, 0, sizeof *f); }

/* Locked. The head back to the kernel, then everything this engine made. `tryAgain`: 1 = after a while, 2 = at once, 0 = never. */
static void nvmtl_hs_stop_locked(nvmtl_hs *e, const char *why, int tryAgain)
{
    while (e->waiting) pthread_cond_wait(&e->idle, &e->lock);
    const int was = e->state;
    int hung = 0;
    if (was == 1) {
        for (unsigned i = 0; i < e->running && !hung; i++)
            if (pvkWaitForFences(g_dev, 1, &e->slot[e->order[i]].fence, VK_TRUE, 1000000000ull) != VK_SUCCESS) hung = 1;
        (void)nvmtl_hs_ask(HS_RELEASE, e->head, 0, 0, 1, NULL, 0);
    }
    if (hung) tryAgain = 0;
    if (tryAgain == 1 && ++e->restarts >= NVMTL_HS_RESTARTS) tryAgain = 0;
    e->state = tryAgain ? 0 : -1;
    e->retryAt = tryAgain == 1 ? nvmtl_hs_now() + NVMTL_HS_RETRY_NS : 0;
    nvlog("ws gpu present: head %u OFF%s (%s), %llu presents, %llu late, %llu dropped", e->head, tryAgain ? " for now" : "", why,
          (unsigned long long)e->presents, (unsigned long long)e->late, (unsigned long long)e->drops);
    if (!hung) {   /* a copy the GPU never finished keeps its memory: nothing may be freed under it */
        if (e->pool) pvkDestroyCommandPool(g_dev, e->pool, NULL);
        if (e->conv) pvkDestroyPipeline(g_dev, e->conv, NULL);
        if (e->pl) pvkDestroyPipelineLayout(g_dev, e->pl, NULL);
        if (e->dp) pvkDestroyDescriptorPool(g_dev, e->dp, NULL);
        if (e->dsl) pvkDestroyDescriptorSetLayout(g_dev, e->dsl, NULL);
        for (unsigned k = 0; k < NVMTL_HS_SLOTS; k++) {
            if (e->slot[k].fence) pvkDestroyFence(g_dev, e->slot[k].fence, NULL);
            if (e->slot[k].buf) pvkDestroyBuffer(g_dev, e->slot[k].buf, NULL);
            if (e->slot[k].mem) pvkFreeMemory(g_dev, e->slot[k].mem, NULL);
        }
        for (unsigned i = 0; i < 8; i++) {
            if (e->src[i].buf.buf) nvmtl_vk_buffer_destroy(&e->src[i].buf);
            if (e->src[i].ref) CFRelease(e->src[i].ref);
        }
    }
    e->pool = VK_NULL_HANDLE; e->conv = VK_NULL_HANDLE; e->pl = VK_NULL_HANDLE; e->dp = VK_NULL_HANDLE; e->dsl = VK_NULL_HANDLE;
    memset(e->slot, 0, sizeof e->slot); memset(e->src, 0, sizeof e->src); memset(e->busy, 0, sizeof e->busy);
    e->running = 0; e->next = 0; e->refused = 0;
    nvmtl_hs_frame_free(&e->want);
}

static int nvmtl_hs_make_locked(nvmtl_hs *e, const char **why)
{
    const nvmtl_hs_geo *g = &e->geo;
    const VkDeviceSize size = (VkDeviceSize)g->pitch * g->h;
    VkCommandPoolCreateInfo cpci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g_qfam };
    VkShaderModuleCreateInfo smci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof scan_head_spv, scan_head_spv };
    VkDescriptorSetLayoutBinding b[2] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
                                          { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo dslci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, b };
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 20 };
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * NVMTL_HS_SLOTS };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, NVMTL_HS_SLOTS, 1, &ps };
    VkShaderModule sm = VK_NULL_HANDLE;
    *why = "the copy pipeline would not build";
    int ok = pvkCreateCommandPool(g_dev, &cpci, NULL, &e->pool) == VK_SUCCESS && pvkCreateShaderModule(g_dev, &smci, NULL, &sm) == VK_SUCCESS &&
             pvkCreateDescriptorSetLayout(g_dev, &dslci, NULL, &e->dsl) == VK_SUCCESS && pvkCreateDescriptorPool(g_dev, &dpci, NULL, &e->dp) == VK_SUCCESS;
    if (ok) { VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &e->dsl, 1, &pcr };
              ok = pvkCreatePipelineLayout(g_dev, &plci, NULL, &e->pl) == VK_SUCCESS; }
    if (ok) { VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", NULL }, e->pl, VK_NULL_HANDLE, 0 };
              ok = pvkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &ci, NULL, &e->conv) == VK_SUCCESS; }
    if (sm) pvkDestroyShaderModule(g_dev, sm, NULL);
    for (unsigned k = 0; ok && k < NVMTL_HS_SLOTS; k++) {
        VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0 };
        VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, e->dp, 1, &e->dsl };
        ok = pvkCreateFence(g_dev, &fci, NULL, &e->slot[k].fence) == VK_SUCCESS && pvkAllocateDescriptorSets(g_dev, &dsai, &e->slot[k].ds) == VK_SUCCESS;
        if (!ok) break;
        *why = "no memory for a slot"; ok = 0;
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
        if (pvkCreateBuffer(g_dev, &bci, NULL, &e->slot[k].buf) != VK_SUCCESS) break;
        VkMemoryRequirements mr; pvkGetBufferMemoryRequirements(g_dev, e->slot[k].buf, &mr);
        const int mt = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, (uint32_t)(mt < 0 ? 0 : mt) };
        if (mt < 0 || pvkAllocateMemory(g_dev, &mai, NULL, &e->slot[k].mem) != VK_SUCCESS || pvkBindBufferMemory(g_dev, e->slot[k].buf, e->slot[k].mem, 0) != VK_SUCCESS) break;
        *why = "the kernel refused a slot";
        struct nvmtl_hs_reg reg = { 0, 0, 0, g->pitch, g->h, g->w, 8 /* ARGB8888 */ };
        const uint64_t in[1] = { e->head }; uint64_t out[2] = { 0, 0 }; uint32_t n = 2;
        if (g_hs_handle(g_dev, e->slot[k].mem, &reg.handle) || g_hs_call(g_dev, HS_REGISTER, in, 1, &reg, sizeof reg, out, &n, NULL, NULL)) break;
        if ((out[0] >> 4) != e->head || (out[0] & 15u) >= NVMTL_HS_SLOTS) break;
        e->slot[k].tag = (uint32_t)out[0];
        ok = 1;
        *why = "the copy pipeline would not build";
    }
    return ok ? 0 : -1;
}

static void *nvmtl_hs_worker(void *p);
/* Locked. 1 = presenting. */
static int nvmtl_hs_start_locked(nvmtl_hs *e, const nvmtl_hs_frame *f)
{
    if (e->state || nvmtl_hs_now() < e->retryAt) return e->state == 1;
    if (!g_hs_call) {
        g_hs_handle = dlsym(g_lib, "radv_darwin_n48n_bo_handle");
        if (g_hs_handle) g_hs_call = dlsym(g_lib, "radv_darwin_n48n_call");
        if (!g_hs_call) { nvmtl_hs_stop_locked(e, "the Vulkan driver has no selectors 22 to 26", 0); return 0; }
    }
    struct nvmtl_scan_status st; nvmtl_hs_geo geo;
    if (nvmtl_hs_status(e->head, &st, &geo)) { nvmtl_hs_stop_locked(e, "the kernel does not know this head (kext before b136?)", 1); return 0; }
    e->geo = geo;
    if (!geo.allowed || !nvmtl_hs_fits(&geo, f->w, f->h, f->pitch)) {   /* not a fault: looked at again with a later frame */
        nvlog("ws gpu present: head %u is %ux%u, the surface %ux%u: %s", e->head, geo.w, geo.h, f->w, f->h, geo.allowed ? "left to the CPU copy" : "debug.phxscan is 0");
        e->retryAt = nvmtl_hs_now() + NVMTL_HS_RETRY_NS;
        return 0;
    }
    if (!e->thread) {
        pthread_t t;
        if (pthread_create(&t, NULL, nvmtl_hs_worker, e)) { nvmtl_hs_stop_locked(e, "no thread", 0); return 0; }
        pthread_detach(t);
        e->thread = 1;
    }
    uint64_t out[3] = { 0, 0, 0 };
    const int r = nvmtl_hs_ask(HS_ACQUIRE, e->head, 0, 0, 2, out, 3);
    if (r) {
        nvlog("ws gpu present: head %u: acquire -> %d (sysctl debug.phxscan_heads says why)", e->head, r);
        nvmtl_hs_stop_locked(e, "the kernel keeps the head", 1);
        return 0;
    }
    e->state = 1;
    const char *why = NULL;
    if (nvmtl_hs_make_locked(e, &why)) { nvmtl_hs_stop_locked(e, why, 0); return 0; }
    nvlog("ws gpu present: head %u ON - %ux%u, %u bytes a line", e->head, geo.w, geo.h, geo.pitch);
    return 1;
}

static nvk_buffer *nvmtl_hs_source_locked(nvmtl_hs *e, const nvmtl_hs_frame *f)
{
    /* by surface, id and address, and with a reference held, as nvmtl_scanout.c explains */
    for (unsigned i = 0; i < 8; i++) if (e->src[i].buf.buf && e->src[i].ref == f->ref && e->src[i].sid == f->sid && e->src[i].base == f->base) return &e->src[i].buf;
    /* no copy may be reading the entry that makes room: with 8 entries and 3 copies the oldest one is done, but look */
    for (unsigned i = 0; i < e->running; i++) if (e->slot[e->order[i]].sid == e->src[e->srcNext % 8].sid) return NULL;
    const unsigned i = e->srcNext++ % 8;
    if (e->src[i].buf.buf) nvmtl_vk_buffer_destroy(&e->src[i].buf);
    if (e->src[i].ref) CFRelease(e->src[i].ref);
    memset(&e->src[i], 0, sizeof e->src[i]);
    const size_t bytes = ((size_t)f->pitch * f->h + g_host_align - 1) & ~(size_t)(g_host_align - 1);
    if (nvmtl_vk_buffer_import_host(f->base, bytes, &e->src[i].buf)) { memset(&e->src[i], 0, sizeof e->src[i]); return NULL; }
    e->src[i].ref = CFRetain(f->ref); e->src[i].sid = f->sid; e->src[i].base = f->base;
    return &e->src[i].buf;
}

/* Locked. 1 the copy is on its way, 0 no slot is free yet, -1 the CPU copy has this head (or the frame is out of date). */
static int nvmtl_hs_submit_locked(nvmtl_hs *e, const nvmtl_hs_frame *f)
{
    if (f->seq < e->lastSeq) return -1;
    if (!nvmtl_hs_start_locked(e, f)) return -1;
    struct nvmtl_scan_status st; nvmtl_hs_geo geo;
    if (nvmtl_hs_status(e->head, &st, &geo) || !st.acquired) { nvmtl_hs_stop_locked(e, "the kernel took the head back", 1); return -1; }
    if (!nvmtl_hs_same(&geo, &e->geo)) {
        nvmtl_hs_stop_locked(e, "the monitor's size changed", 2);
        if (!nvmtl_hs_start_locked(e, f) || nvmtl_hs_status(e->head, &st, &geo) || !st.acquired) return -1;
    }
    if (!nvmtl_hs_fits(&e->geo, f->w, f->h, f->pitch)) {
        nvmtl_hs_stop_locked(e, "the surface has another size than the monitor", 2);
        e->retryAt = nvmtl_hs_now() + NVMTL_HS_RETRY_NS;
        return -1;
    }
    const uint32_t flags[NVMTL_HS_SLOTS] = { st.slot[e->slot[0].tag & 15u].flags, st.slot[e->slot[1].tag & 15u].flags, st.slot[e->slot[2].tag & 15u].flags };
    const int k = nvmtl_hs_slot(flags, e->busy, e->next);
    if (k < 0) return 0;
    nvk_buffer *src = nvmtl_hs_source_locked(e, f);
    if (!src) { nvmtl_hs_stop_locked(e, "the display surface would not import", 0); return -1; }
    if (e->slot[k].cb) pvkFreeCommandBuffers(g_dev, e->pool, 1, &e->slot[k].cb);
    e->slot[k].cb = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, e->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    if (pvkAllocateCommandBuffers(g_dev, &cbai, &e->slot[k].cb) != VK_SUCCESS) { e->slot[k].cb = VK_NULL_HANDLE; nvmtl_hs_stop_locked(e, "no command buffer", 0); return -1; }
    const VkCommandBuffer cb = e->slot[k].cb;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    pvkBeginCommandBuffer(cb, &bi);
    VkMemoryBarrier before = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT };
    pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &before, 0, NULL, 0, NULL);
    VkDescriptorBufferInfo dbi[2] = { { (VkBuffer)src->buf, 0, (VkDeviceSize)f->pitch * f->h }, { e->slot[k].buf, 0, (VkDeviceSize)e->geo.pitch * e->geo.h } };
    VkWriteDescriptorSet wds[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, e->slot[k].ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &dbi[0], NULL },
                                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, e->slot[k].ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &dbi[1], NULL } };
    pvkUpdateDescriptorSets(g_dev, 2, wds, 0, NULL);   /* the slot is not busy: its last copy has finished */
    const uint32_t pc[5] = { f->w, f->h, f->pitch / 4, e->geo.pitch / 4, f->l10r != 0 };
    pvkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, e->conv);
    pvkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, e->pl, 0, 1, &e->slot[k].ds, 0, NULL);
    pvkCmdPushConstants(cb, e->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    pvkCmdDispatch(cb, (f->w + 7) / 8, (f->h + 7) / 8, 1);
    /* nobody waits for the copy before submitting more: later work that draws into the surface must not overtake it */
    VkMemoryBarrier after = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &after, 0, NULL, 0, NULL);
    pvkEndCommandBuffer(cb);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL };
    pvkResetFences(g_dev, 1, &e->slot[k].fence);
    pthread_mutex_lock(&nvmtl_submit_mutex);
    const VkResult sr = g_state == 1 ? pvkQueueSubmit(g_queue, 1, &si, e->slot[k].fence) : VK_ERROR_DEVICE_LOST;
    pthread_mutex_unlock(&nvmtl_submit_mutex);
    if (sr != VK_SUCCESS) { nvmtl_hs_stop_locked(e, "the copy was not taken", 0); return -1; }
    e->slot[k].sid = f->sid; e->busy[k] = 1; e->order[e->running++] = (unsigned)k; e->next = (unsigned)k + 1;
    e->lastSeq = f->seq;
    pthread_cond_signal(&e->wake);
    return 1;
}

/* Until something is to do, or `ms` have passed (0 = for as long as it takes). Locked. */
static void nvmtl_hs_sleep(nvmtl_hs *e, unsigned ms)
{
    if (!ms) { pthread_cond_wait(&e->wake, &e->lock); return; }
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (long)ms * 1000000; t.tv_sec += t.tv_nsec / 1000000000; t.tv_nsec %= 1000000000;
    pthread_cond_timedwait(&e->wake, &e->lock, &t);
}
static void *nvmtl_hs_worker(void *p)
{
    nvmtl_hs *e = p;
#ifdef __APPLE__
    pthread_setname_np("nvmtl.ws.head"); pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    pthread_mutex_lock(&e->lock);
    for (uint64_t seen = nvmtl_hs_now();;) {
        if (e->state == 1 && e->running) {
            const unsigned k = e->order[0];
            VkFence fence = e->slot[k].fence;
            e->waiting = 1;
            pthread_mutex_unlock(&e->lock);
            const VkResult r = pvkWaitForFences(g_dev, 1, &fence, VK_TRUE, 1000000000ull);
            pthread_mutex_lock(&e->lock);
            e->waiting = 0;
            pthread_cond_broadcast(&e->idle);
            if (r != VK_SUCCESS) { nvmtl_hs_stop_locked(e, "the copy did not complete", 0); continue; }
            for (unsigned i = 1; i < e->running; i++) e->order[i - 1] = e->order[i];
            e->running--; e->busy[k] = 0;
            uint64_t out[3];
            if (nvmtl_hs_ask(HS_PRESENT, e->head, e->slot[k].tag, e->slot[k].sid, 3, out, 3)) { nvmtl_hs_stop_locked(e, "the kernel refused a flip", 1); continue; }
            seen = nvmtl_hs_now();
            e->refused = 0;
            if (++e->presents % 3000 == 0) {
                e->restarts = 0;
                nvlog("ws gpu present: head %u: %llu presents, %llu waited for a slot, %llu dropped", e->head, (unsigned long long)e->presents,
                      (unsigned long long)e->late, (unsigned long long)e->drops);
            }
            continue;
        }
        if (e->want.ref) {   /* it found no free slot: one comes free at the next vblank */
            nvmtl_hs_frame f = e->want; memset(&e->want, 0, sizeof e->want);
            const int r = nvmtl_hs_submit_locked(e, &f);
            if (!r && nvmtl_hs_now() - e->wantAt < 200000000ull && !e->want.ref) { e->want = f; nvmtl_hs_sleep(e, 1); continue; }
            if (r == 1) e->late++; else e->drops++;
            nvmtl_hs_frame_free(&f);
            continue;
        }
        if (e->state != 1) { nvmtl_hs_sleep(e, 0); continue; }
        /* the kernel takes a head back after 5 s without a call; a still desktop presents nothing */
        if (nvmtl_hs_now() - seen >= 1000000000ull) {
            struct nvmtl_scan_status st; nvmtl_hs_geo geo;
            seen = nvmtl_hs_now();
            if (nvmtl_hs_status(e->head, &st, &geo) || !st.acquired) { nvmtl_hs_stop_locked(e, "the kernel took the head back", 1); continue; }
        }
        nvmtl_hs_sleep(e, 1000);
    }
    return NULL;
}

static void nvmtl_hs_present(nvmtl_hs *e, const nvmtl_hs_frame *f)
{
    pthread_mutex_lock(&e->lock);
    if (e->state >= 0 && nvmtl_hs_submit_locked(e, f) == 0) {
        nvmtl_hs_frame_free(&e->want);
        e->want = *f; CFRetain(f->ref);
        e->wantAt = nvmtl_hs_now(); e->lastSeq = f->seq;
        pthread_cond_signal(&e->wake);
    }
    pthread_mutex_unlock(&e->lock);
}

/* ---- whose frame it is. A new surface's first frame may finish on the GPU before the display transaction that tells the
   kernel its head: such a frame is held, asked about every 2 ms for 100 ms, and then not shown (PhxAccel notices a
   transaction whose frame never came up). */
#define NVMTL_HS_HELD 8u
static struct { pthread_mutex_t lock; pthread_cond_t wake; int thread; uint64_t seq; struct { nvmtl_hs_frame f; uint64_t until; } held[NVMTL_HS_HELD]; } g_hsr = {
    .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

static void nvmtl_hs_refuse(const nvmtl_hs_frame *f, int why)
{
    static _Atomic unsigned said;
    if (!f->sure && why == NVMTL_HM_UNKNOWN) return;   /* a SkyLight target: no display transaction will ever name it */
    if (atomic_fetch_add(&said, 1) < 20) nvlog("ws gpu present: surface %u (%ux%u) is not shown: %s", f->sid, f->w, f->h,
                                               why == NVMTL_HM_AMBIGUOUS ? "on two monitors at once" : why == NVMTL_HM_NOMAP ? "the kernel's table cannot be read" : "no monitor claims it");
    for (unsigned h = 0; h < NVMTL_HM_HEADS; h++) {
        nvmtl_hs *e = &g_hs[h];
        pthread_mutex_lock(&e->lock);
        if (e->state == 1 && e->geo.w == f->w && e->geo.h == f->h && nvmtl_hs_refused(&e->refused)) nvmtl_hs_stop_locked(e, "the kernel's table does not name this head's frames", 0);
        pthread_mutex_unlock(&e->lock);
    }
}
static void *nvmtl_hs_router(void *p)
{
    (void)p;
#ifdef __APPLE__
    pthread_setname_np("nvmtl.ws.route"); pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    pthread_mutex_lock(&g_hsr.lock);
    for (;;) {
        unsigned n = 0;
        for (unsigned i = 0; i < NVMTL_HS_HELD; i++) {
            if (!g_hsr.held[i].f.ref) continue;
            const int h = nvmtl_hm_head_of(g_hsr.held[i].f.sid);
            const int over = nvmtl_hs_now() >= g_hsr.held[i].until;
            if (h == -1 - NVMTL_HM_UNKNOWN && !over) { n++; continue; }
            nvmtl_hs_frame f = g_hsr.held[i].f; memset(&g_hsr.held[i], 0, sizeof g_hsr.held[i]);
            pthread_mutex_unlock(&g_hsr.lock);
            if (h >= 0) nvmtl_hs_present(&g_hs[h], &f); else nvmtl_hs_refuse(&f, -1 - h);
            nvmtl_hs_frame_free(&f);
            pthread_mutex_lock(&g_hsr.lock);
        }
        if (!n) { int any = 0; for (unsigned i = 0; i < NVMTL_HS_HELD; i++) any |= g_hsr.held[i].f.ref != NULL;
                  if (!any) pthread_cond_wait(&g_hsr.wake, &g_hsr.lock); continue; }
        pthread_mutex_unlock(&g_hsr.lock); usleep(2000); pthread_mutex_lock(&g_hsr.lock);
    }
    return NULL;
}

/* `ref` the IOSurfaceRef, `base` its pages in this process; call once the GPU work that drew the frame has finished. */
void nvmtl_vk_heads_present(const void *ref, uint32_t sid, void *base, uint32_t w, uint32_t h, uint32_t pitch, int l10r, int sure)
{
    if (!ref || !base || !sid || nvmtl_vk_init() || !g_lib) return;
    nvmtl_hs_frame f = { ref, sid, base, w, h, pitch, l10r, sure, 0 };
    const int head = nvmtl_hm_head_of(sid);
    pthread_mutex_lock(&g_hsr.lock);
    f.seq = ++g_hsr.seq;
    int hold = head == -1 - NVMTL_HM_UNKNOWN;
    unsigned at = NVMTL_HS_HELD;
    for (unsigned i = 0; i < NVMTL_HS_HELD; i++) {   /* a held frame of the same surface is out of date now */
        if (g_hsr.held[i].f.ref && g_hsr.held[i].f.sid == sid) nvmtl_hs_frame_free(&g_hsr.held[i].f);
        if (!g_hsr.held[i].f.ref) at = i;
    }
    if (hold && !g_hsr.thread) { pthread_t t; if (pthread_create(&t, NULL, nvmtl_hs_router, NULL) == 0) { pthread_detach(t); g_hsr.thread = 1; } }
    if (hold && at < NVMTL_HS_HELD && g_hsr.thread) {
        g_hsr.held[at].f = f; CFRetain(ref); g_hsr.held[at].until = nvmtl_hs_now() + 100000000ull;
        pthread_cond_signal(&g_hsr.wake);
    } else if (hold) hold = 2;
    pthread_mutex_unlock(&g_hsr.lock);
    if (head >= 0) nvmtl_hs_present(&g_hs[head], &f);
    else if (hold != 1) nvmtl_hs_refuse(&f, -1 - head);
}
void nvmtl_vk_heads_stop(const char *why)
{
    for (unsigned h = 0; h < NVMTL_HM_HEADS; h++) {
        pthread_mutex_lock(&g_hs[h].lock);
        if (g_hs[h].state >= 0) nvmtl_hs_stop_locked(&g_hs[h], why, 0);
        pthread_mutex_unlock(&g_hs[h].lock);
    }
}
/* every head of the table shows GPU frames: only then nobody needs WindowServer to wait for its commits */
int nvmtl_vk_heads_all_on(void)
{
    const unsigned n = nvmtl_hm_table();
    for (unsigned h = 0; h < n; h++) if (__atomic_load_n(&g_hs[h].state, __ATOMIC_RELAXED) != 1) return 0;
    return n != 0;
}
int nvmtl_vk_screen_size(uint32_t w, uint32_t h)
{
    static _Atomic uint64_t checked, size[NVMTL_HM_HEADS];
    const uint64_t now = nvmtl_hs_now();
    if (now - atomic_load(&checked) > 1000000000ull) {
        if (nvmtl_vk_init() || !g_lib) return 0;
        if (!g_hs_call) { g_hs_handle = dlsym(g_lib, "radv_darwin_n48n_bo_handle"); if (g_hs_handle) g_hs_call = dlsym(g_lib, "radv_darwin_n48n_call"); }
        for (unsigned i = 0; i < NVMTL_HM_HEADS; i++) {
            struct nvmtl_scan_status st; nvmtl_hs_geo g;
            atomic_store(&size[i], i < nvmtl_hm_table() && !nvmtl_hs_status(i, &st, &g) ? g.w | (uint64_t)g.h << 32 : 0);
        }
        atomic_store(&checked, now);
    }
    for (unsigned i = 0; i < NVMTL_HM_HEADS; i++) if (atomic_load(&size[i]) == (w | (uint64_t)h << 32)) return 1;
    return 0;
}
