// The image memory reserve's rules (dm/gfx/vk_android/vka_imres.h; vka_imgmem.c): which images go in blocks, and the blocks a reserve is made of
#include "../../gfx/vk_android/vka_imres.h"
#include <stdio.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
#define MIB (1ull << 20)

int main(void) {
    // No reserve: the rule as before (images under 4 MiB share blocks, the rest are dedicated)
    CHECK(vkir_class(4 * MIB - 256, 256, 0, 0) == VKIR_BLOCK, "under 4 MiB: a block");
    CHECK(vkir_class(4 * MIB, 256, 0, 0) == VKIR_DEDICATED, "4 MiB: dedicated");
    CHECK(vkir_class(MIB, 8 * MIB, 0, 0) == VKIR_DEDICATED, "an alignment over 4 MiB: dedicated");
    CHECK(vkir_class(64 * MIB, 4096, 0, 320 * MIB) == VKIR_DEDICATED, "a big block without a reserve changes nothing");

    // With a reserve: up to half a block shares blocks, larger images take the big block when they fit it
    CHECK(vkir_class(4 * MIB, 4096, 1, 0) == VKIR_BLOCK, "4 MiB: a block");
    CHECK(vkir_class(32 * MIB, 4096, 1, 0) == VKIR_BLOCK, "32 MiB: a block");
    CHECK(vkir_class(32 * MIB + 256, 4096, 1, 0) == VKIR_DEDICATED, "over 32 MiB, no big block: dedicated");
    CHECK(vkir_class(64 * MIB, 4096, 1, 320 * MIB) == VKIR_BIG, "64 MiB with a 320 MiB big block: the big block");
    CHECK(vkir_class(299 * MIB, 4096, 1, 320 * MIB) == VKIR_BIG, "the 12288x12288 D16 map (299 MiB) fits a 320 MiB big block");
    CHECK(vkir_class(321 * MIB, 4096, 1, 320 * MIB) == VKIR_DEDICATED, "larger than the big block: dedicated");
    CHECK(vkir_class(MIB, 64 * MIB, 1, 320 * MIB) == VKIR_DEDICATED, "an alignment over half a block: dedicated");

    // Which blocks an image may use: the big block only for big images
    CHECK(!vkir_block_ok(VKIR_BLOCK, 320 * MIB, MIB), "a small image stays out of the big block");
    CHECK(vkir_block_ok(VKIR_BIG, 320 * MIB, 299 * MIB), "a big image takes the big block");
    CHECK(!vkir_block_ok(VKIR_BIG, 320 * MIB, 321 * MIB), "a big image larger than the big block does not");
    CHECK(vkir_block_ok(VKIR_BLOCK, 64 * MIB, MIB), "a small image takes an ordinary block");
    CHECK(vkir_block_ok(VKIR_BIG, 64 * MIB, 40 * MIB) && !vkir_block_ok(VKIR_BIG, 64 * MIB, 65 * MIB), "a big image that fits an ordinary block may take it");
    CHECK(!vkir_block_ok(VKIR_DEDICATED, 64 * MIB, MIB), "a dedicated image takes no block");

    // The reserve's blocks: the big block first, then 64 MiB blocks for the rest, rounded up
    uint64_t b[VKIR_MAX_BLOCKS]; int n;
    n = vkir_plan(1024 * MIB, 320 * MIB, 1024 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 12 && b[0] == 320 * MIB && b[1] == 64 * MIB && b[11] == 64 * MIB, "1024 MiB with a 320 MiB big block: 320 + 11 x 64 (%d)", n);
    n = vkir_plan(1024 * MIB, 0, 1024 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 16 && b[0] == 64 * MIB, "1024 MiB, no big block: 16 x 64 (%d)", n);
    n = vkir_plan(100 * MIB, 0, 1024 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 2, "100 MiB rounds up to two blocks (%d)", n);
    n = vkir_plan(200 * MIB, 320 * MIB, 1024 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 1 && b[0] == 320 * MIB, "a big block larger than the total is the whole reserve (%d)", n);
    n = vkir_plan(1024 * MIB, 320 * MIB, 256 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 16 && b[0] == 64 * MIB, "a big block over maxMemoryAllocationSize is dropped (%d)", n);
    n = vkir_plan(0, 320 * MIB, 1024 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 0, "no reserve: no blocks");
    n = vkir_plan(100000 * MIB, 0, 1024 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == VKIR_MAX_BLOCKS, "at most VKIR_MAX_BLOCKS blocks (%d)", n);
    n = vkir_plan(1024 * MIB, 0, 32 * MIB, b, VKIR_MAX_BLOCKS);
    CHECK(n == 0, "a device whose allocations cannot hold a 64 MiB block: no reserve (%d)", n);
    printf("t_android_imres: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
