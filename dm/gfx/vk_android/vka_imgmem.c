// Image memory: small images share 64 MiB blocks instead of a VkDeviceMemory each (android/PORTING.md, NVN → Vulkan replay, Textures).
// Every image had a dedicated allocation of its own. Beside the placed pool segments (vka_mem.c) that runs into the device's maxMemoryAllocationCount: Mario Kart World's
// image allocations all failed from about 2,300 images on (beside 1,732 segments, "-2; 262 MiB in images", small images too), and Donkey Kong Bananza keeps about 7,200.
// The count problem is thousands of small images, so only an image under VKIR_SMALL_MAX (4 MiB, vka_imres.h) whose memory requirements neither require nor prefer a dedicated allocation
// (VkMemoryDedicatedRequirements) takes space in a block of its memory type: exactly the 256-byte units its size needs, at its alignment, first fit (vka_extents.h). Larger
// images, the ones the driver wants dedicated, every image with DM_VK_IMGMEM=0, and an image whose block could not be allocated keep a dedicated allocation as before.
// Only optimal-tiling images live in the blocks, so bufferImageGranularity (which separates linear from optimal resources) does not apply between them.
// Memory overhead: block space no image uses is committed memory too (the "free in blocks" of the stats line), which matters to a game near the low-memory killer (Donkey Kong
// Bananza: 8.07 GB RSS, killed at about 9.2 GB); an earlier version rounded every image up to a power of two (a third more for mipped textures, up to half for 8-16 MiB ones).
// Lifetime: as before, an image's memory is given back in img_destroy, which runs once the GPU is done with the image (vka_after), after vkDestroyImage. A block with no image
// left is freed, except one empty block a memory type keeps for the next images. The 64 MiB vkAllocateMemory runs outside the lock (other threads' allocations and frees go on).
// Large never-written GPU-content images instead alias one zeroed allocation per create info (vka_imem_bind_zero; vka_tex.c "Zero-shared images")
// The reserve (DM_VK_IMGMEM_RESERVE_MB, 0 off by default; vka_imres.h has the rules and why): at the first image, a thread commits that much image memory as kept blocks,
// one every DM_VK_IMGMEM_RESERVE_PACE_MS (200), the big block (DM_VK_IMGMEM_RESERVE_BIG_MB, 0 none) first; with it on, images of up to 32 MiB share blocks and larger ones
// that fit take the big block, and the driver's prefersDedicatedAllocation (a hint) no longer sends an image to its own allocation (requiresDedicatedAllocation still does).
// Kept blocks are never freed, so an area load reuses memory the process already holds instead of asking kgsl for it within a few frames
#if defined(__ANDROID__)
#include "vka.h"
#include "vka_extents.h"
#include "vka_imres.h"
#include "vka_lowram.h"
#include "game_profile.h"
#include "vka_zshare.h"
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define UNIT 256ull
#define BLOCK (64ull << 20)
typedef struct iblock { struct iblock *next; VkDeviceMemory dm; uint32_t type; uint64_t size; int keep; vke_list free; } iblock;   // keep: a reserve block, never freed
static iblock *g_blocks[VK_MAX_MEMORY_TYPES];
static pthread_mutex_t g_imu = PTHREAD_MUTEX_INITIALIZER;
// Stats (under g_imu): blocks, images in blocks (count, units' bytes, the images' own sizes), dedicated allocations (count, bytes), blocks freed, block allocations that failed
static struct { uint64_t blocks, block_bytes, runs, run_bytes, req_bytes, ded, ded_bytes, freed, fail; } S;
// The reserve (under g_imu but g_big, read without it): its blocks, bytes, failed allocations, the seconds it took, its memory type; the big block's size by memory type
static struct { uint64_t blocks, bytes, fail; double secs; int done; uint32_t type; } R;
static _Atomic uint64_t g_big[VK_MAX_MEMORY_TYPES];
static _Atomic int g_res_started;
// The profile's low_ram_img_reserve_mb / low_ram_img_reserve_big_mb on a device of 12 GB or less (vka_lowram.h); the switches override them on any device
static int res_prof(int mb) { static int low = -1; if (low < 0) low = DM_GAME_LOW_RAM_IMG_RESERVE_MB ? vka_low_ram() : 0; return mb && low ? mb : 0; }
static uint64_t res_total(void) { int mb = VKA_ENV("DM_VK_IMGMEM_RESERVE_MB", res_prof(DM_GAME_LOW_RAM_IMG_RESERVE_MB)); return mb > 0 ? (uint64_t)mb << 20 : 0; }
static uint64_t res_big(void) { int mb = VKA_ENV("DM_VK_IMGMEM_RESERVE_BIG_MB", res_prof(DM_GAME_LOW_RAM_IMG_RESERVE_BIG_MB)); return mb > 0 ? (uint64_t)mb << 20 : 0; }
static double res_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void *res_main(void *arg) {
    pthread_setname_np(pthread_self(), "vk-imres");
    uint32_t type = (uint32_t)(uintptr_t)arg;
    uint64_t sz[VKIR_MAX_BLOCKS]; int n = vkir_plan(res_total(), res_big(), V.max_alloc, sz, VKIR_MAX_BLOCKS);
    int pace = VKA_ENV("DM_VK_IMGMEM_RESERVE_PACE_MS", 200); if (pace < 0) pace = 0;
    double t0 = res_now(); uint64_t made = 0, nb_ok = 0, nfail = 0;
    for (int i = 0; i < n; i++) {
        if (i && pace) usleep((useconds_t)pace * 1000u);
        iblock *nb = calloc(1, sizeof *nb);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = sz[i], .memoryTypeIndex = type};
        int init = nb && vke_init(&nb->free, (uint32_t)(sz[i] / UNIT));
        if (!init || vk.vkAllocateMemory(V.dev, &ai, NULL, &nb->dm)) {
            nfail++; if (init) vke_fini(&nb->free); free(nb);
            VRED("image memory reserve: a block of %llu MiB could not be allocated (%llu MiB made so far)", (unsigned long long)(sz[i] >> 20), (unsigned long long)(made >> 20));
            if (sz[i] > VKIR_BLOCK_BYTES) continue;   // (the big block: the small ones may still fit)
            break;
        }
        pthread_mutex_lock(&g_imu);
        nb->type = type; nb->size = sz[i]; nb->keep = 1; nb->next = g_blocks[type]; g_blocks[type] = nb; S.blocks++; S.block_bytes += sz[i];
        if (sz[i] > VKIR_BLOCK_BYTES) atomic_store(&g_big[type], sz[i]);
        pthread_mutex_unlock(&g_imu);
        made += sz[i]; nb_ok++;
    }
    double secs = res_now() - t0;
    pthread_mutex_lock(&g_imu); R.blocks = nb_ok; R.bytes = made; R.fail = nfail; R.secs = secs; R.type = type; R.done = 1; pthread_mutex_unlock(&g_imu);
    VLOG("image memory reserve: %llu blocks, %llu MiB committed for memory type %u in %.1f s (big block %llu MiB; %llu failed; a block every %d ms; DM_VK_IMGMEM_RESERVE_MB)",
         (unsigned long long)nb_ok, (unsigned long long)(made >> 20), type, secs, (unsigned long long)(atomic_load(&g_big[type]) >> 20), (unsigned long long)nfail, pace);
    return NULL;
}
static void res_start(uint32_t type) {   // once, at the first image that may share a block: the reserve is for that memory type
    if (!res_total() || !VKA_ENV("DM_VK_IMGMEM", 1) || type >= VK_MAX_MEMORY_TYPES || atomic_exchange(&g_res_started, 1)) return;
    pthread_t th;
    if (pthread_create(&th, NULL, res_main, (void *)(uintptr_t)type)) { VRED("image memory reserve: its thread did not start"); return; }
    pthread_detach(th);
}

// Where the image's memory comes from (vka_imres.h vkir_class): VKIR_BLOCK (any block), VKIR_BIG (the reserve's big block only) or VKIR_DEDICATED (an allocation of its own)
static int img_class(VkImage img, uint32_t type, const VkMemoryRequirements *mr) {
    if (!VKA_ENV("DM_VK_IMGMEM", 1) || type >= VK_MAX_MEMORY_TYPES || BLOCK > V.max_alloc || !vk.vkGetImageMemoryRequirements2) return VKIR_DEDICATED;
    int res = res_total() != 0;
    int c = vkir_class(mr->size, mr->alignment, res, atomic_load(&g_big[type]));
    if (c == VKIR_DEDICATED) return c;
    VkMemoryDedicatedRequirements dr = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 r2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &dr};
    VkImageMemoryRequirementsInfo2 ri = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, NULL, img};
    vk.vkGetImageMemoryRequirements2(V.dev, &ri, &r2);
    if (dr.requiresDedicatedAllocation || (!res && dr.prefersDedicatedAllocation)) return VKIR_DEDICATED;
    return c;
}
static VkResult dedicated(VkImage img, uint32_t type, const VkMemoryRequirements *mr, vka_imem *m) {   // as before: one allocation for the image
    VkMemoryDedicatedAllocateInfo dai = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = img};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &dai, .allocationSize = mr->size, .memoryTypeIndex = type};
    VkResult r;
    if ((r = vk.vkAllocateMemory(V.dev, &ai, NULL, &m->dm))) { m->dm = VK_NULL_HANDLE; return r; }
    if ((r = vk.vkBindImageMemory(V.dev, img, m->dm, 0))) { vk.vkFreeMemory(V.dev, m->dm, NULL); m->dm = VK_NULL_HANDLE; return r; }
    m->size = mr->size;
    pthread_mutex_lock(&g_imu); S.ded++; S.ded_bytes += mr->size; pthread_mutex_unlock(&g_imu);
    return VK_SUCCESS;
}
static int take(iblock *b, uint32_t n, uint32_t al, const VkMemoryRequirements *mr, vka_imem *m) {   // n units of b (caller holds g_imu): 1, or 0 when they do not fit
    int64_t u = vke_alloc(&b->free, n, al);
    if (u < 0) return 0;
    S.runs++; S.run_bytes += n * UNIT; S.req_bytes += mr->size;
    m->dm = b->dm; m->off = (uint64_t)u * UNIT; m->blk = b; m->units = n; m->size = mr->size;
    return 1;
}

// The image's memory (type: the memory type the caller picked from mr's memoryTypeBits): space in a block, or a dedicated allocation as before; bound to the image.
// VK_SUCCESS, or the Vulkan error with nothing allocated
VkResult vka_imem_bind(VkImage img, uint32_t type, const VkMemoryRequirements *mr, vka_imem *m) {
    memset(m, 0, sizeof *m);
    res_start(type);
    int c = img_class(img, type, mr);
    if (c == VKIR_DEDICATED) return dedicated(img, type, mr, m);
    uint32_t n = (uint32_t)((mr->size + UNIT - 1) / UNIT), al = mr->alignment > UNIT ? (uint32_t)(mr->alignment / UNIT) : 1;
    if (al & (al - 1)) return dedicated(img, type, mr, m);   // (Vulkan alignments are powers of two)
    pthread_mutex_lock(&g_imu);
    int got = 0;
    for (iblock *b = g_blocks[type]; b && !got; b = b->next) if (vkir_block_ok(c, b->size, mr->size)) got = take(b, n, al, mr, m);
    pthread_mutex_unlock(&g_imu);
    if (!got && c == VKIR_BIG) return dedicated(img, type, mr, m);   // the big block is full: no ordinary block holds it
    if (!got) {   // a new block, allocated without the lock; another thread may have added one meanwhile, which is tried first
        iblock *nb = calloc(1, sizeof *nb);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = BLOCK, .memoryTypeIndex = type};
        int ok = nb && vke_init(&nb->free, (uint32_t)(BLOCK / UNIT)) && !vk.vkAllocateMemory(V.dev, &ai, NULL, &nb->dm);
        if (nb && !ok) nb->dm = VK_NULL_HANDLE;
        pthread_mutex_lock(&g_imu);
        for (iblock *b = g_blocks[type]; b && !got; b = b->next) if (vkir_block_ok(c, b->size, mr->size)) got = take(b, n, al, mr, m);
        if (!got && ok) { nb->type = type; nb->size = BLOCK; nb->next = g_blocks[type]; g_blocks[type] = nb; S.blocks++; S.block_bytes += BLOCK; got = take(nb, n, al, mr, m); nb = NULL; }
        if (!ok) S.fail++;
        pthread_mutex_unlock(&g_imu);
        if (nb) { if (nb->dm) vk.vkFreeMemory(V.dev, nb->dm, NULL); vke_fini(&nb->free); free(nb); }   // not needed (another thread's block had room) or not allocated
        if (!got) return dedicated(img, type, mr, m);   // the block could not be allocated: this image as before
    }
    VkResult r;
    if ((r = vk.vkBindImageMemory(V.dev, img, m->dm, m->off))) { vka_imem_free(m); return r; }
    return VK_SUCCESS;
}

// Zero-shared memory (vka_zshare.h; vka_tex.c "Zero-shared images"): the image is bound at offset 0 of the allocation its key names, made (size mr->size, type) at the key's
// first image. *fresh: 1 when this call made it (the caller counts its bytes once). VK_SUCCESS, or the Vulkan error with nothing bound (the caller binds the image as before).
// An image the driver requires a dedicated allocation for is refused (VK_ERROR_FEATURE_NOT_PRESENT): a dedicated allocation names one image
static vkz_tab Z;
VkResult vka_imem_bind_zero(VkImage img, uint32_t type, const VkMemoryRequirements *mr, const void *key, uint32_t klen, vka_imem *m, int *fresh) {
    memset(m, 0, sizeof *m); *fresh = 0;
    if (klen > VKZ_KEY) return VK_ERROR_FEATURE_NOT_PRESENT;
    if (vk.vkGetImageMemoryRequirements2) {
        VkMemoryDedicatedRequirements dr = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 r2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &dr};
        VkImageMemoryRequirementsInfo2 ri = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, NULL, img};
        vk.vkGetImageMemoryRequirements2(V.dev, &ri, &r2);
        if (dr.requiresDedicatedAllocation) return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    pthread_mutex_lock(&g_imu);
    int i = vkz_ref(&Z, key, klen);
    VkDeviceMemory dm = i >= 0 ? (VkDeviceMemory)(uintptr_t)Z.e[i].h : VK_NULL_HANDLE;
    pthread_mutex_unlock(&g_imu);
    VkResult r;
    if (i < 0) {   // the key's first image: its allocation (callers hold vka_tex.c's table lock, so no other image of the key comes meanwhile)
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr->size, .memoryTypeIndex = type};
        if ((r = vk.vkAllocateMemory(V.dev, &ai, NULL, &dm))) return r;
        if ((r = vk.vkBindImageMemory(V.dev, img, dm, 0))) { vk.vkFreeMemory(V.dev, dm, NULL); return r; }
        pthread_mutex_lock(&g_imu); int k = vkz_add(&Z, key, klen, (uint64_t)(uintptr_t)dm, mr->size); pthread_mutex_unlock(&g_imu);
        if (k < 0) { m->dm = dm; return VK_SUCCESS; }   // no room in the table: the allocation is this image's own (size 0: freed outside the stats)
        *fresh = 1;
    } else if ((r = vk.vkBindImageMemory(V.dev, img, dm, 0))) {
        pthread_mutex_lock(&g_imu); vkz_unref(&Z, (uint64_t)(uintptr_t)dm); pthread_mutex_unlock(&g_imu);   // (not the last: the entry's other images hold it)
        return r;
    }
    m->dm = dm; m->size = mr->size; m->z = 1;
    return VK_SUCCESS;
}
uint64_t vka_imem_zbytes(void) { uint64_t b; pthread_mutex_lock(&g_imu); vkz_stats(&Z, NULL, NULL, &b, NULL); pthread_mutex_unlock(&g_imu); return b; }
uint64_t vka_imem_zbytes_nolock(void) { uint64_t b = 0; for (int i = 0; i < Z.n; i++) b += Z.e[i].size; return b; }   // (a log line's value, read without the lock)
void vka_imem_zowned(void) { pthread_mutex_lock(&g_imu); vkz_note_own(&Z); pthread_mutex_unlock(&g_imu); }

// The memory back (after vkDestroyImage of the image bound to it, once the GPU is done with it)
void vka_imem_free(vka_imem *m) {
    if (!m->dm) return;
    if (m->z) {   // a zero-shared allocation: freed with its last image
        pthread_mutex_lock(&g_imu); int last = vkz_unref(&Z, (uint64_t)(uintptr_t)m->dm); pthread_mutex_unlock(&g_imu);
        if (last < 0) VRED_ONCE("zero-shared image memory given back twice or never taken (left as it is)");
        if (last == 1) vk.vkFreeMemory(V.dev, m->dm, NULL);
        memset(m, 0, sizeof *m); return;
    }
    if (!m->blk) {
        vk.vkFreeMemory(V.dev, m->dm, NULL);
        if (m->size) { pthread_mutex_lock(&g_imu); S.ded--; S.ded_bytes -= m->size; pthread_mutex_unlock(&g_imu); }   // (size 0: an allocation made elsewhere, vka_framegen.c)
        memset(m, 0, sizeof *m); return;
    }
    iblock *b = m->blk, *gone = NULL;
    pthread_mutex_lock(&g_imu);
    int fr = vke_free(&b->free, (uint32_t)(m->off / UNIT), m->units);
    if (fr == -2) VRED_ONCE("image memory block: units %llu+%u given back twice or never given (left as they are)", (unsigned long long)(m->off / UNIT), m->units);
    else if (fr) { VRED_ONCE("image memory block: free extent list not grown, %u units lost to reuse until the block empties", m->units); b->free.used -= m->units; }   // still counted free: the block can be released
    if (fr != -2) { S.runs--; S.run_bytes -= m->units * UNIT; S.req_bytes -= m->size; }   // a bad free was never a run
    if (!b->keep && vke_empty(&b->free)) {   // freed unless it is the memory type's only empty block (a reserve block is never freed and not counted)
        int empties = 0; for (iblock *x = g_blocks[b->type]; x; x = x->next) empties += !x->keep && vke_empty(&x->free);
        if (empties > 1) {
            for (iblock **p = &g_blocks[b->type]; *p; p = &(*p)->next) if (*p == b) { *p = b->next; break; }
            gone = b; S.blocks--; S.block_bytes -= b->size; S.freed++;
        }
    }
    pthread_mutex_unlock(&g_imu);
    if (gone) { vk.vkFreeMemory(V.dev, gone->dm, NULL); vke_fini(&gone->free); free(gone); }
    memset(m, 0, sizeof *m);
}

// For the stats line: the blocks, the bytes the images in them take, what rounding to units and the blocks' free space leave unused, the dedicated allocations
void vka_imem_stats(char *o, size_t n) {
    pthread_mutex_lock(&g_imu);
    snprintf(o, n, "image memory: %llu blocks (%.0f MiB, %llu freed), used %.1f MiB by %llu images (wasted %.2f MiB rounding to units, %.1f MiB free in blocks), %llu dedicated (%.0f MiB)",
             (unsigned long long)S.blocks, S.block_bytes / 1048576.0, (unsigned long long)S.freed, S.req_bytes / 1048576.0, (unsigned long long)S.runs,
             (S.run_bytes - S.req_bytes) / 1048576.0, ((double)S.block_bytes - S.run_bytes) / 1048576.0, (unsigned long long)S.ded, S.ded_bytes / 1048576.0);
    if (R.done) { size_t l = strlen(o); snprintf(o + l, n - l, "; reserve %llu MiB in %llu blocks (%llu failed, made in %.1f s)", (unsigned long long)(R.bytes >> 20), (unsigned long long)R.blocks, (unsigned long long)R.fail, R.secs); }
    if (S.fail) { size_t l = strlen(o); snprintf(o + l, n - l, "; %llu block allocations failed (those images dedicated)", (unsigned long long)S.fail); }
    if (Z.made) { uint64_t zi, za, zb, zs; vkz_stats(&Z, &zi, &za, &zb, &zs); size_t l = strlen(o);
        snprintf(o + l, n - l, "; zero-shared: %llu images in %llu allocations (%.0f MiB, %.0f MiB saved), %llu made their own", (unsigned long long)zi, (unsigned long long)za, zb / 1048576.0, zs / 1048576.0, (unsigned long long)Z.owned); }
    pthread_mutex_unlock(&g_imu);
}
uint64_t vka_imem_allocations(void) { pthread_mutex_lock(&g_imu); uint64_t c = S.blocks + S.ded + (uint64_t)Z.n; pthread_mutex_unlock(&g_imu); return c; }
#endif
