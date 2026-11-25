// The pipeline cache file's size cap (dm/gfx/vk_android/vka_pccap.h)
#include "../../gfx/vk_android/vka_pccap.h"
#include <stdio.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
#define MIB (1ull << 20)
#define GIB (1ull << 30)
int main(void) {
    CHECK(vka_pccap_bytes(11 * GIB, -1) == 80 * MIB, "an 11 GiB phone gets the default cap");
    CHECK(vka_pccap_bytes(12 * GIB, -1) == 80 * MIB && vka_pccap_bytes(12 * GIB + MIB, -1) == 0, "12 GiB is the class's edge");
    CHECK(vka_pccap_bytes(0, -1) == 0, "MemTotal not known: no cap");
    CHECK(vka_pccap_bytes(16 * GIB, 64) == 64 * MIB && vka_pccap_bytes(11 * GIB, 300) == 300 * MIB, "DM_VK_PCACHE_MAX_MB sets it on any device");
    CHECK(vka_pccap_bytes(11 * GIB, 0) == 0, "DM_VK_PCACHE_MAX_MB=0: no cap");
    CHECK(!vka_pccap_over(183 * 1000 * 1000, 0), "no cap: any file is read");
    CHECK(vka_pccap_over(120 * 1000 * 1000, 80 * MIB) && !vka_pccap_over(75 * 1000 * 1000, 80 * MIB), "a 120 MB file is over 80 MiB, a 75 MB one is not");
    CHECK(!vka_pccap_over(80 * MIB, 80 * MIB), "a file of exactly the cap is read");
    printf("t_android_pccap: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
