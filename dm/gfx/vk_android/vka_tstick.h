// The length of a GPU timestamp tick, measured against the host clock (vka_exec.c tick_sample), free of Vulkan so the unit test (dm/host/tests/t_android_tstick.c)
// can check it. A driver reports the tick as VkPhysicalDeviceLimits::timestampPeriod, and every GPU time the host shows (the pace and [longframe] lines, the frame
// statistics, DM_VK_GPUPROF) and the segment timestamps a game reads are tick counts times that. A driver whose period does not match its counter makes all of them
// wrong by one factor: Turnip T30 on an Adreno 740 reports 33.11 ns for a counter that advances once in 52.08 ns (19.2 MHz), so its GPU times read 36 % low
// (docs/reference/frame-rate.md "GPU times off by one factor"). The host has two clocks for one stretch of time: a submission's last timestamp, in ticks, and the host
// time its completion was processed. Over a window of VKTK_WINDOW_NS the ratio of their differences is the tick's real length; how late a completion is processed
// (a fraction of a millisecond) is a few parts in ten thousand of the window. A window in which the counter stood still (the GPU powered down) reads long, and
// so does every window while the GPU is nearly idle: on an AYN Thor (Turnip Gen8 V39) the five windows of Ocarina of Time's title screen and file menu (the GPU busy
// 0.1-0.3 ms a frame) read 92.97 ns, and that measure, taken once and kept, made the session's GPU times 1.79x long (another session's menus: 56.32 ns, 8 %). Only a
// completion processed late at a window's start makes it read short, by that lateness over the window. So the measure goes on for the whole session and is the
// median of the VKTK_N shortest windows so far: the idle windows drop out once the game runs, and one late completion does not decide. The driver's period is kept
// while the measure is within VKTK_TOL of it
#ifndef VKA_TSTICK_H
#define VKA_TSTICK_H
#include <stdint.h>

#define VKTK_WINDOW_NS 2000000000ull
enum { VKTK_N = 5 };
#define VKTK_TOL 0.02

typedef struct { uint64_t t0, h0; double w[VKTK_N]; int n; } vktk;   // w: the VKTK_N shortest windows so far, shortest first (n of them)

static inline double vktk_median(const vktk *k) { return k->n ? k->w[(k->n < VKTK_N ? k->n : VKTK_N) / 2] : 0; }
static inline void vktk_keep(vktk *k, double r) {   // r among the shortest windows when it is one of them
    int n = k->n < VKTK_N ? k->n : VKTK_N;
    if (n == VKTK_N && !(r < k->w[VKTK_N - 1])) return;
    int j = n == VKTK_N ? VKTK_N - 1 : n;
    while (j > 0 && k->w[j - 1] > r) { k->w[j] = k->w[j - 1]; j--; }
    k->w[j] = r; if (k->n < VKTK_N) k->n++;
}
// One sample: a submission's last timestamp (ticks) and the host time (ns) its completion was processed. Samples may come out of order (several submissions seen
// done at once): one at or before the window's start is left out. A counter that went back long ago (wrapped, reset) or a pause of several windows starts a new
// window. Returns the measured tick in ns once VKTK_N windows are in (and from then on, the shortest VKTK_N so far), else 0
static inline double vktk_add(vktk *k, uint64_t ticks, uint64_t host_ns) {
    if (!k->h0) { k->t0 = ticks; k->h0 = host_ns; return 0; }
    double now = k->n >= VKTK_N ? vktk_median(k) : 0;
    if (host_ns > k->h0 && host_ns - k->h0 > 5 * VKTK_WINDOW_NS) { k->t0 = ticks; k->h0 = host_ns; return now; }
    if (ticks <= k->t0 || host_ns <= k->h0 || host_ns - k->h0 < VKTK_WINDOW_NS) return now;
    vktk_keep(k, (double)(host_ns - k->h0) / (double)(ticks - k->t0));
    k->t0 = ticks; k->h0 = host_ns;
    return k->n >= VKTK_N ? vktk_median(k) : 0;
}
// The tick to use: the driver's, unless the measure is off it by more than VKTK_TOL
static inline double vktk_pick(double driver_ns, double measured_ns) {
    if (!(measured_ns > 0) || !(driver_ns > 0)) return driver_ns;
    double r = measured_ns / driver_ns;
    return r > 1 + VKTK_TOL || r < 1 - VKTK_TOL ? measured_ns : driver_ns;
}
#endif
