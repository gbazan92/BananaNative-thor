// Turnip's ir3 compiler options the host sets before the process's first Vulkan device (dm/gfx/vk_android/vka_ir3opt.h): nopreamble on Turnip only with
// DM_VK_IR3_NOPREAMBLE=1 (off by default), unless already there, the player's own IR3_SHADER_DEBUG flags kept, nothing on other drivers
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_ir3opt.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    char b[128];
    CHECK(vkir3_debug(18, NULL, NULL, b, sizeof b) == 0, "Turnip, nothing set: the driver's preambles (off by default: every start recompiled, docs/reference/rendering.md)");
    CHECK(vkir3_debug(18, "", "1", b, sizeof b) == 1 && !strcmp(b, "nopreamble"), "Turnip, an empty value, switched on: nopreamble ('%s')", b);
    CHECK(vkir3_debug(18, "nouboopt", "1", b, sizeof b) == 1 && !strcmp(b, "nouboopt,nopreamble"), "the player's flags kept ('%s')", b);
    CHECK(vkir3_debug(18, "nouboopt", NULL, b, sizeof b) == 0, "the player's flags alone: left as they are");
    CHECK(vkir3_debug(18, "disasm,nopreamble", "1", b, sizeof b) == 0, "already there: left as it is");
    CHECK(vkir3_debug(18, "nopreamble2", "1", b, sizeof b) == 1 && !strcmp(b, "nopreamble2,nopreamble"), "a flag that only starts with the name is another flag ('%s')", b);
    CHECK(vkir3_debug(18, NULL, "0", b, sizeof b) == 0, "DM_VK_IR3_NOPREAMBLE=0: the driver's preamble");
    CHECK(vkir3_debug(18, NULL, "1", b, sizeof b) == 1 && !strcmp(b, "nopreamble"), "DM_VK_IR3_NOPREAMBLE=1 on Turnip");
    CHECK(vkir3_debug(8, NULL, NULL, b, sizeof b) == 0 && vkir3_debug(8, NULL, "1", b, sizeof b) == 0, "Qualcomm's driver: nothing (it has no ir3)");
    CHECK(vkir3_debug(0, NULL, NULL, b, sizeof b) == 0, "an unknown driver: nothing");
    char s[12];
    CHECK(vkir3_debug(18, "verylongflagname", "1", s, sizeof s) == 0, "no room: nothing set");
    if (fails) { printf("t_android_ir3opt: %d failed\n", fails); return 1; }
    printf("t_android_ir3opt: ok\n");
    return 0;
}
