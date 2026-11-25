// The image memory reserve (DM_VK_IMGMEM_RESERVE_MB; vka_imgmem.c): image memory committed early, while memory is calm, and kept, so an area load takes memory that is
// already the process's instead of asking the GPU driver for it all at once. Why: on an AYN Thor (11 GiB) Ocarina of Time's first area load makes about 1,350 images
// (161 → 1,250 MiB, among them a 12288x12288 D16 map of 299 MiB) within about 3 s; kgsl's page pool rose by 1.5 GB in that time on Turnip and on Qualcomm's driver, and lmkd
// killed the game on PSI critical pressure with 3.5-3.8 GB still "available". The same images in memory taken earlier leave the total the same and the burst gone.
// Free of Vulkan so the host's unit test (dm/host/tests/t_android_imres.c) can check the rules.
//
// Which images go in blocks (vkir_class): without a reserve, the rule as before: images under 4 MiB share 64 MiB blocks, the rest get a dedicated allocation. With a
// reserve, an image of up to half a block (32 MiB) shares blocks, and a larger one takes the reserve's big block (DM_VK_IMGMEM_RESERVE_BIG_MB) when it fits there.
// The reserve's blocks (vkir_plan): the big block first (the largest images need it whole), then 64 MiB blocks up to the total, at most VKIR_MAX_BLOCKS.
#ifndef VKA_IMRES_H
#define VKA_IMRES_H
#include <stdint.h>

#define VKIR_BLOCK_BYTES (64ull << 20)     // vka_imgmem.c's block
#define VKIR_SMALL_MAX (4ull << 20)        // without a reserve: images of at least this keep their own allocation
#define VKIR_MAX_BLOCKS 64

enum { VKIR_DEDICATED, VKIR_BLOCK, VKIR_BIG };

// Where an image of `size` bytes and `align` alignment goes. reserve: a reserve is on; big: its big block's size (0: none)
static inline int vkir_class(uint64_t size, uint64_t align, int reserve, uint64_t big) {
    if (!reserve) return size < VKIR_SMALL_MAX && align <= VKIR_SMALL_MAX ? VKIR_BLOCK : VKIR_DEDICATED;
    if (align > VKIR_BLOCK_BYTES / 2) return VKIR_DEDICATED;
    if (size <= VKIR_BLOCK_BYTES / 2) return VKIR_BLOCK;
    return big && size <= big ? VKIR_BIG : VKIR_DEDICATED;
}
// Whether an image of class cls and `size` bytes may take space in a block of blk bytes: the big block (larger than an ordinary block) is kept for the images that need
// it, since smaller ones scattered in it leave no run long enough for them (one run: the 299 MiB map went to an allocation of its own beside a big block of small images)
static inline int vkir_block_ok(int cls, uint64_t blk, uint64_t size) {
    if (cls == VKIR_DEDICATED) return 0;
    if (blk > VKIR_BLOCK_BYTES) return cls == VKIR_BIG && size <= blk;
    return size <= blk;
}
// The reserve's block sizes for `total` bytes with a big block of `big` bytes (0: none), on a device whose allocations hold at most max_alloc bytes: their count
static inline int vkir_plan(uint64_t total, uint64_t big, uint64_t max_alloc, uint64_t *out, int max) {
    int n = 0;
    if (!total || (max_alloc && max_alloc < VKIR_BLOCK_BYTES)) return 0;
    if (big && max_alloc && big > max_alloc) big = 0;
    if (big && n < max) { out[n++] = big; total = total > big ? total - big : 0; }
    while (total && n < max) { out[n++] = VKIR_BLOCK_BYTES; total = total > VKIR_BLOCK_BYTES ? total - VKIR_BLOCK_BYTES : 0; }
    return n;
}
#endif
