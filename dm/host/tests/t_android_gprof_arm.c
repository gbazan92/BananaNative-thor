// When the GPU profile arms its next frame (dm/gfx/vk_android/vka_gprof_arm.h): only at a frame's first submission, so a profiled frame holds all of its work
#include <stdio.h>
#include "../../gfx/vk_android/vka_gprof_arm.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    // off
    CHECK(!vkgp_arm(0, 100, 0, 99, 1) && !vkgp_arm(-1, 100, 0, 99, 1), "DM_VK_GPUPROF 0 or less never arms");
    // the first frame of a session, at its first submission
    CHECK(vkgp_arm(1, 5, 0, 4, 1), "a frame's first submission arms");
    CHECK(vkgp_arm(1, 5, 0, 0, 0), "the process's first submission arms");
    // DM_VK_GPUPROF=1: frame 10 was profiled; its report comes while frame 12 is being recorded (two frames in flight).
    // Arming at frame 12's later submissions profiled the frame without its first parts (Ocarina of Time, Kokiri Forest: 189 of 292 timestamps, 42 of 52.6 ms)
    CHECK(!vkgp_arm(1, 12, 10, 12, 1), "a submission in the middle of a frame does not arm");
    CHECK(vkgp_arm(1, 13, 10, 12, 1), "the next frame's first submission arms");
    CHECK(!vkgp_arm(1, 10, 10, 9, 1), "the frame profiled last is not profiled again");
    // DM_VK_GPUPROF=120: one frame in 120, at its first submission
    CHECK(!vkgp_arm(120, 129, 10, 128, 1), "before the spacing");
    CHECK(vkgp_arm(120, 130, 10, 129, 1), "at the spacing, first submission");
    CHECK(!vkgp_arm(120, 131, 10, 131, 1), "after the spacing, a later submission of the frame");
    CHECK(vkgp_arm(120, 131, 10, 130, 1), "after the spacing, the next frame's first submission");
    if (fails) { printf("t_android_gprof_arm: %d failed\n", fails); return 1; }
    printf("t_android_gprof_arm: ok\n");
    return 0;
}
