/* SPDX-License-Identifier: MIT
 * scanheads_plugin.c: the Metal plugin's own nvmtl_scanout_heads.c, as it is, with a small Vulkan that really copies pixels. The kernel
 * and the screens are in scanheads_run.cpp. Built by scanheads_test.sh. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan_core.h>
#include "nvmtl_headscan.h"
#include "scanheads_status.inc"   /* struct nvmtl_scan_slot / _status, out of nvmtl_scanout.c */

#define CLOCK_UPTIME_RAW 8
uint64_t clock_gettime_nsec_np(int c) { (void)c; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
void nvlog(const char *f, ...);
typedef struct { void *buf, *mem; void *map; size_t size; } nvk_buffer;
static VkDevice g_dev = (VkDevice)1; static VkQueue g_queue = (VkQueue)1; static uint32_t g_qfam; static void *g_lib = (void *)1; static int g_state = 1;
static size_t g_host_align = 4096; static pthread_mutex_t nvmtl_submit_mutex = PTHREAD_MUTEX_INITIALIZER;
static int nvmtl_vk_init(void) { return 0; }
static int memtype(uint32_t bits, VkMemoryPropertyFlags want) { (void)bits; (void)want; return 0; }

/* surfaces are reference counted: freeing one that a copy still reads is an error the run looks for */
struct surface { atomic_int refs; };
atomic_int fake_bad;
static const void *CFRetain(const void *r) { atomic_fetch_add(&((struct surface *)r)->refs, 1); return r; }
static void CFRelease(const void *r) { if (atomic_fetch_sub(&((struct surface *)r)->refs, 1) <= 0) atomic_fetch_add(&fake_bad, 1); }
struct buf { uint32_t *p; uint32_t handle; atomic_int inUse; };
static atomic_uint next_handle = 1;
int fake_import_fails_w;
static int nvmtl_vk_buffer_import_host(void *p, size_t n, nvk_buffer *out)
{
    (void)n;
    if (fake_import_fails_w && *(int *)((char *)p - 64) == fake_import_fails_w) return -1;
    struct buf *b = calloc(1, sizeof *b); b->p = p; out->buf = b; return 0;
}
static void nvmtl_vk_buffer_destroy(nvk_buffer *b) { if (atomic_load(&((struct buf *)b->buf)->inUse)) atomic_fetch_add(&fake_bad, 1); free(b->buf); memset(b, 0, sizeof *b); }

/* ---- Vulkan. A slot's memory is what the kernel gave its handle (kernel_slot); one GPU thread runs the copies in order. */
extern uint32_t *kernel_slot(uint32_t handle);
extern void kernel_unbind(uint32_t handle);
struct cbuf { struct buf *s, *d; uint32_t pc[5], x, y; struct dset *set; };
struct dset { struct buf *s, *d; };
struct fence { atomic_int done; };
struct job { struct cbuf *c; struct fence *f; };
static struct job q_[64]; static unsigned qr, qw; static pthread_mutex_t ql = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t qc = PTHREAD_COND_INITIALIZER;
int fake_hang_w; unsigned fake_gpu_us = 300; atomic_int fake_gpu_hold;
static void *gpu(void *a)
{
    (void)a;
    for (;;) {
        pthread_mutex_lock(&ql); while (qr == qw) pthread_cond_wait(&qc, &ql); struct job j = q_[qr % 64]; pthread_mutex_unlock(&ql);
        const uint32_t *pc = j.c->pc;
        if (fake_hang_w != (int)pc[0]) {
            usleep(fake_gpu_us); while (atomic_load(&fake_gpu_hold)) usleep(50);
            if (j.c->x * 8 < pc[0] || j.c->y * 8 < pc[1]) atomic_fetch_add(&fake_bad, 1);
            uint32_t *d = kernel_slot(j.c->d->handle);
            for (uint32_t y = 0; d && y < pc[1]; y++) for (uint32_t x = 0; x < pc[0]; x++) d[y * pc[3] + x] = j.c->s->p[y * pc[2] + x];
            atomic_fetch_sub(&j.c->s->inUse, 1); atomic_store(&j.f->done, 1);
        }
        pthread_mutex_lock(&ql); qr++; pthread_mutex_unlock(&ql);
    }
}
#define OK(...) { __VA_ARGS__; return VK_SUCCESS; }
static VkResult pvkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo *i, const void *a, VkCommandPool *o) OK((void)d; (void)i; (void)a; *o = (VkCommandPool)malloc(1))
static void pvkDestroyCommandPool(VkDevice d, VkCommandPool p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *i, const void *a, VkShaderModule *o) OK((void)d; (void)i; (void)a; *o = (VkShaderModule)malloc(1))
static void pvkDestroyShaderModule(VkDevice d, VkShaderModule p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo *i, const void *a, VkDescriptorSetLayout *o) OK((void)d; (void)i; (void)a; *o = (VkDescriptorSetLayout)malloc(1))
static void pvkDestroyDescriptorSetLayout(VkDevice d, VkDescriptorSetLayout p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkCreateDescriptorPool(VkDevice d, const VkDescriptorPoolCreateInfo *i, const void *a, VkDescriptorPool *o) OK((void)d; (void)i; (void)a; *o = (VkDescriptorPool)calloc(8, sizeof(struct dset)))
static void pvkDestroyDescriptorPool(VkDevice d, VkDescriptorPool p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo *i, const void *a, VkPipelineLayout *o) OK((void)d; (void)a; if (i->pPushConstantRanges->size != 20) atomic_fetch_add(&fake_bad, 1); *o = (VkPipelineLayout)malloc(1))
static void pvkDestroyPipelineLayout(VkDevice d, VkPipelineLayout p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkCreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, const void *a, VkPipeline *o) OK((void)d; (void)c; (void)n; (void)i; (void)a; *o = (VkPipeline)malloc(1))
static void pvkDestroyPipeline(VkDevice d, VkPipeline p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkCreateFence(VkDevice d, const VkFenceCreateInfo *i, const void *a, VkFence *o) OK((void)d; (void)i; (void)a; *o = (VkFence)calloc(1, sizeof(struct fence)))
static void pvkDestroyFence(VkDevice d, VkFence p, const void *a) { (void)d; (void)a; free((void *)p); }
static VkResult pvkResetFences(VkDevice d, uint32_t n, const VkFence *f) OK((void)d; (void)n; atomic_store(&((struct fence *)*f)->done, 0))
static VkResult pvkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t ns)
{
    (void)d; (void)n; (void)all; const uint64_t t = clock_gettime_nsec_np(0) + (ns > 200000000ull ? 200000000ull : ns);   /* a second is 0.2 here */
    while (!atomic_load(&((struct fence *)*f)->done)) { if (clock_gettime_nsec_np(0) > t) return VK_TIMEOUT; usleep(50); }
    return VK_SUCCESS;
}
static atomic_uint sets;
static VkResult pvkAllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo *i, VkDescriptorSet *o) OK((void)d; *o = (VkDescriptorSet)((struct dset *)i->descriptorPool + atomic_fetch_add(&sets, 1) % 8))
static void pvkUpdateDescriptorSets(VkDevice d, uint32_t n, const VkWriteDescriptorSet *w, uint32_t c, const void *p)
{ (void)d; (void)n; (void)c; (void)p; struct dset *s = (struct dset *)w[0].dstSet; s->s = (struct buf *)w[0].pBufferInfo->buffer; s->d = (struct buf *)w[1].pBufferInfo->buffer; }
static VkResult pvkCreateBuffer(VkDevice d, const VkBufferCreateInfo *i, const void *a, VkBuffer *o) OK((void)d; (void)i; (void)a; *o = (VkBuffer)calloc(1, sizeof(struct buf)))
static void pvkDestroyBuffer(VkDevice d, VkBuffer b, const void *a) { (void)d; (void)a; free((void *)b); }
static void pvkGetBufferMemoryRequirements(VkDevice d, VkBuffer b, VkMemoryRequirements *r) { (void)d; (void)b; r->size = 4096; r->memoryTypeBits = 1; r->alignment = 1; }
struct mem { uint32_t handle; };
static VkResult pvkAllocateMemory(VkDevice d, const VkMemoryAllocateInfo *i, const void *a, VkDeviceMemory *o) OK((void)d; (void)i; (void)a; struct mem *m = malloc(sizeof *m); m->handle = atomic_fetch_add(&next_handle, 1); *o = (VkDeviceMemory)m)
static void pvkFreeMemory(VkDevice d, VkDeviceMemory m, const void *a) { (void)d; (void)a; kernel_unbind(((struct mem *)m)->handle); free((void *)m); }
static VkResult pvkBindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) OK((void)d; (void)o; ((struct buf *)b)->handle = ((struct mem *)m)->handle)
static VkResult pvkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *o) OK((void)d; (void)i; *o = (VkCommandBuffer)calloc(1, sizeof(struct cbuf)))
static void pvkFreeCommandBuffers(VkDevice d, VkCommandPool p, uint32_t n, const VkCommandBuffer *c) { (void)d; (void)p; (void)n; free((void *)*c); }
static VkResult pvkBeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *i) OK((void)c; (void)i)
static VkResult pvkEndCommandBuffer(VkCommandBuffer c) OK((void)c)
static void pvkCmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags a, VkPipelineStageFlags b, VkDependencyFlags d, uint32_t n, const VkMemoryBarrier *m, uint32_t x, const void *y, uint32_t z, const void *w)
{ (void)c; (void)a; (void)b; (void)d; (void)n; (void)m; (void)x; (void)y; (void)z; (void)w; }
static void pvkCmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint b, VkPipeline p) { (void)c; (void)b; (void)p; }
static void pvkCmdBindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t f, uint32_t n, const VkDescriptorSet *s, uint32_t dn, const uint32_t *dy)
{ (void)b; (void)l; (void)f; (void)n; (void)dn; (void)dy; ((struct cbuf *)c)->s = ((struct dset *)*s)->s; ((struct cbuf *)c)->d = ((struct dset *)*s)->d; }
static void pvkCmdPushConstants(VkCommandBuffer c, VkPipelineLayout l, VkShaderStageFlags s, uint32_t o, uint32_t n, const void *p) { (void)l; (void)s; (void)o; memcpy(((struct cbuf *)c)->pc, p, n); }
static void pvkCmdDispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) { (void)z; ((struct cbuf *)c)->x = x; ((struct cbuf *)c)->y = y; }
static VkResult pvkQueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
    (void)q; (void)n; static pthread_once_t once = PTHREAD_ONCE_INIT; extern void start_gpu(void); pthread_once(&once, start_gpu);
    struct cbuf *c = (struct cbuf *)s->pCommandBuffers[0]; atomic_fetch_add(&c->s->inUse, 1);
    pthread_mutex_lock(&ql); q_[qw++ % 64] = (struct job){ c, (struct fence *)f }; pthread_cond_signal(&qc); pthread_mutex_unlock(&ql);
    return VK_SUCCESS;
}
void start_gpu(void) { pthread_t t; pthread_create(&t, NULL, gpu, NULL); pthread_detach(t); }

/* ---- the driver's two exports */
extern int kernel_call(uint32_t sel, const uint64_t *in, uint32_t nin, const void *reg, uint64_t *out, uint32_t nout, struct nvmtl_scan_status *st);
static int n48n_call(VkDevice d, uint32_t sel, const uint64_t *in, uint32_t nin, const void *sti, size_t stin, uint64_t *out, uint32_t *nout, void *sto, size_t *ston)
{
    (void)d;
    if ((sel == 23) != (stin == 32) || (sel == 25) != (ston && *ston == 256)) return -22;
    return kernel_call(sel, in, nin, sti, out, *nout, sto);
}
static int n48n_handle(VkDevice d, VkDeviceMemory m, uint32_t *h) { (void)d; *h = ((struct mem *)m)->handle; return 0; }
int fake_no_exports;
static void *fake_dlsym(void *l, const char *n) { (void)l; return fake_no_exports ? NULL : !strcmp(n, "radv_darwin_n48n_call") ? (void *)n48n_call : !strcmp(n, "radv_darwin_n48n_bo_handle") ? (void *)n48n_handle : NULL; }
#define dlsym fake_dlsym
extern int map_head_of(uint32_t sid); extern unsigned map_table(void);
#define nvmtl_hm_head_of map_head_of
#define nvmtl_hm_table map_table
#include "nvmtl_scanout_heads.c"
int plugin_state(unsigned h) { return __atomic_load_n(&g_hs[h].state, __ATOMIC_RELAXED); }
uint64_t plugin_presents(unsigned h) { pthread_mutex_lock(&g_hs[h].lock); const uint64_t n = g_hs[h].presents; pthread_mutex_unlock(&g_hs[h].lock); return n; }
