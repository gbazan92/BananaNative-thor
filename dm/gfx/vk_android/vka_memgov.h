// The memory governor's policy (vka_memgov.c samples, the texture cache and the pipeline compile gate act on it): one pressure level for the process, from what Android's
// lmkd itself kills by. Why: lmkd (ro.lmk.use_psi) kills on memory stall over windows of about a second, and on an AYN Thor (11 GiB) it killed Ocarina of Time with
// 2.6-4.1 GB still "available" after seconds of file refaults (the stall line before one kill: some +236 ms, full +196 ms in a second). The pieces that already
// followed pressure (the texture cache, vka_texlimit.h; the compile gate, vka_psogate.h) read the 10-second average or MemAvailable at their own pace, and an area load
// killed the game before the average moved. The signals, per second of the last sample interval:
//   partial stall (some) and full stall from /proc/pressure/memory's totals, file refaults (/proc/vmstat workingset_refault_file), and MemAvailable as a share of RAM.
// MemAvailable is only the backstop: Android keeps it low by design (cached apps, zram), and the Thor's calm sessions sat at 15 % of RAM with no stall at all.
// Levels: 0 calm, 1 watch, 2 high, 3 critical. A reading raises the level at once; the level falls one step at a time, after cool_ms of readings that are calm or at
// least two levels under it (a reading one level under keeps the wait from starting, so a load that eases from critical to high stays critical until it is over).
// Free of the platform so the host's unit test (dm/host/tests/t_android_memgov.c) checks it.
#pragma once
#include <stdint.h>

#define VKMG_UNKNOWN UINT64_MAX   // a total the kernel does not give (no PSI file, no vmstat line)

typedef struct {
    int avail_watch, avail_high, avail_crit;   // MemAvailable under this many permille of MemTotal (0: off)
    int some_watch, some_high;                 // partial stall, ms per second (0: off)
    int full_high, full_crit;                  // full stall, ms per second (0: off)
    int refault_watch, refault_high;           // file refaults, pages per second (0: off)
    int cool_ms;                               // how long readings stay under a level before it falls one step
} vkmg_cfg;
static inline vkmg_cfg vkmg_cfg_default(void) { vkmg_cfg c = {120, 90, 60, 40, 120, 40, 150, 3000, 10000, 3000}; return c; }

typedef struct { uint64_t t_ns, avail_mb, total_mb, some_us, full_us, refault; } vkmg_sample;   // totals since boot, except MemAvailable / MemTotal
typedef struct { vkmg_sample last; int have, level, reading; uint64_t cool_from_ns; double some_ms, full_ms, refault_s; } vkmg_state;   // the rates of the last interval

static inline double vkmg_rate(uint64_t now, uint64_t was, double per_s_scale, uint64_t dt_ns) {   // a total's growth per second, scaled; 0 when unknown or going back
    if (now == VKMG_UNKNOWN || was == VKMG_UNKNOWN || now < was || !dt_ns) return 0;
    return (double)(now - was) * per_s_scale * 1e9 / (double)dt_ns;
}
// The level one reading says, from the rates and MemAvailable
static inline int vkmg_level_of(const vkmg_cfg *c, uint64_t avail_mb, uint64_t total_mb, double some_ms, double full_ms, double refault_s) {
    uint64_t pm = total_mb ? avail_mb * 1000 / total_mb : 1000;
    if ((c->full_crit && full_ms >= c->full_crit) || (c->avail_crit && pm < (uint64_t)c->avail_crit)) return 3;
    if ((c->some_high && some_ms >= c->some_high) || (c->full_high && full_ms >= c->full_high) || (c->refault_high && refault_s >= c->refault_high) || (c->avail_high && pm < (uint64_t)c->avail_high)) return 2;
    if ((c->some_watch && some_ms >= c->some_watch) || (c->refault_watch && refault_s >= c->refault_watch) || (c->avail_watch && pm < (uint64_t)c->avail_watch)) return 1;
    return 0;
}
// One sample: the level after it
static inline int vkmg_update(vkmg_state *st, const vkmg_cfg *c, const vkmg_sample *s) {
    if (!st->have) { st->last = *s; st->have = 1; st->reading = 0; return st->level; }
    uint64_t dt = s->t_ns > st->last.t_ns ? s->t_ns - st->last.t_ns : 0;
    st->some_ms = vkmg_rate(s->some_us, st->last.some_us, 1e-3, dt);   // (µs of stall in the interval → ms per second)
    st->full_ms = vkmg_rate(s->full_us, st->last.full_us, 1e-3, dt);
    st->refault_s = vkmg_rate(s->refault, st->last.refault, 1.0, dt);
    st->last = *s;
    int r = vkmg_level_of(c, s->avail_mb, s->total_mb, st->some_ms, st->full_ms, st->refault_s);
    st->reading = r;
    if (r >= st->level) { st->level = r; st->cool_from_ns = 0; return st->level; }
    if (r > 0 && r >= st->level - 1) { st->cool_from_ns = 0; return st->level; }   // one level under: the wait does not start
    if (!st->cool_from_ns) st->cool_from_ns = s->t_ns;
    if (s->t_ns - st->cool_from_ns >= (uint64_t)c->cool_ms * 1000000ull) { st->level--; st->cool_from_ns = st->level ? s->t_ns : 0; }
    return st->level;
}

// File reads paced at high and critical (dm/host/hle_fs.c h_fs_ReadFile): the game's own reads stretched over more time. Why: before each lmkd kill on the Thor the game
// read 100-145 MB/s from storage, nearly all of it refaults (27,000-33,000 pages a second: the area load's working set did not fit, so the kernel dropped pages and the
// game read them again), and lmkd kills on the stall per second, not on what is left. At a capped rate the same load takes longer, but the kernel reclaims for it at
// its own pace instead of in direct reclaim. high_mbs / crit_mbs: MiB a second (0: not paced); max_ms: the longest one read waits
typedef struct { int high_mbs, crit_mbs, max_ms; } vkmg_pace;
static inline vkmg_pace vkmg_pace_default(void) { vkmg_pace p = {32, 12, 1000}; return p; }   // (32: paced reads alone stay under refault_high, 8,192 pages a second; at 40 the governor held itself at high for a minute of loading, 2026-11-26)
static inline uint64_t vkmg_read_delay_ns(const vkmg_pace *p, int level, uint64_t bytes) {
    int mbs = level >= 3 ? p->crit_mbs : level >= 2 ? p->high_mbs : 0;
    if (mbs <= 0 || !bytes) return 0;
    uint64_t ns = bytes * 1000000000ull / ((uint64_t)mbs << 20), cap = (uint64_t)p->max_ms * 1000000ull;
    return ns < cap ? ns : cap;
}
