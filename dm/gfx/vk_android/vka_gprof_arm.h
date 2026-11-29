// When DM_VK_GPUPROF arms the next profiled frame (vka_gprof.c vka_gp_sub_begin; t_android_gprof_arm), the part that needs no device.
// every: the DM_VK_GPUPROF value (one frame in every n; 0 or less = off); frame: the game frame of the submission being begun; profiled: the frame profiled last
// (0 = none yet); prev: the game frame of the submission begun before this one (have_prev 0 = none yet).
// Only a frame's first submission arms. A profiled frame's report waits for its last fence, which comes while a later frame is being recorded (two frames in flight), so
// with DM_VK_GPUPROF=1 the next profile used to start at whatever submission came next: in the middle of a frame, without that frame's first parts (Ocarina of Time in
// Kokiri Forest: 189 of 292 timestamps, 42 of 52.6 ms of GPU time, the pace line's GPU busy 54 ms either way)
#ifndef VKA_GPROF_ARM_H
#define VKA_GPROF_ARM_H
#include <stdint.h>

static inline int vkgp_arm(int every, uint64_t frame, uint64_t profiled, uint64_t prev, int have_prev) {
    if (every <= 0 || frame == profiled) return 0;
    if (have_prev && frame == prev) return 0;   // a later submission of the frame: its first parts are past
    if (profiled && frame < profiled + (uint64_t)every) return 0;
    return 1;
}
#endif
