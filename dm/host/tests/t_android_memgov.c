// The memory governor's policy (dm/gfx/vk_android/vka_memgov.h): a pressure level from MemAvailable, the memory stall of the last interval and the refault rate
#include "../../gfx/vk_android/vka_memgov.h"
#include <stdio.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
#define MS 1000000ull
static const uint64_t TOTAL = 11265;   // MiB: an AYN Thor's MemTotal

// One sample every 250 ms: stall and refault totals grow by the given per-second rates
typedef struct { vkmg_state st; vkmg_sample s; } run;
static int step(run *r, const vkmg_cfg *c, uint64_t avail_mb, double some_ms_s, double full_ms_s, double refault_s) {
    r->s.t_ns += 250 * MS; r->s.avail_mb = avail_mb; r->s.total_mb = TOTAL;
    r->s.some_us += (uint64_t)(some_ms_s * 250); r->s.full_us += (uint64_t)(full_ms_s * 250); r->s.refault += (uint64_t)(refault_s / 4);
    return vkmg_update(&r->st, c, &r->s);
}
static int hold(run *r, const vkmg_cfg *c, int n, uint64_t avail_mb, double some, double full, double ref) { int l = 0; for (int i = 0; i < n; i++) l = step(r, c, avail_mb, some, full, ref); return l; }

int main(void) {
    vkmg_cfg c = vkmg_cfg_default();
    run r = {0};
    r.s.some_us = r.s.full_us = 4000000000ull; r.s.refault = 90000000ull;   // totals since boot: never small on a running phone
    CHECK(step(&r, &c, 6000, 0, 0, 0) == 0, "the first sample has no rates yet: calm");
    CHECK(hold(&r, &c, 8, 6000, 0, 0, 0) == 0, "plenty of memory and no stall: calm");

    // each signal alone raises the level at once
    { run a = r; CHECK(step(&a, &c, TOTAL * 11 / 100, 0, 0, 0) == 1, "MemAvailable under 12 %% of RAM: watch"); }
    { run a = r; CHECK(step(&a, &c, TOTAL * 15 / 100, 0, 0, 0) == 0, "15 %% available with no stall is calm: Android keeps MemAvailable low by design (the Thor's calm session sat at 1,700 MiB)"); }
    { run a = r; CHECK(step(&a, &c, 6000, 60, 0, 0) == 1, "60 ms a second of partial stall: watch"); }
    { run a = r; CHECK(step(&a, &c, 6000, 0, 0, 4000) == 1, "4,000 refaulted pages a second: watch"); }
    { run a = r; CHECK(step(&a, &c, TOTAL * 8 / 100, 0, 0, 0) == 2, "MemAvailable under 9 %%: high"); }
    { run a = r; CHECK(step(&a, &c, 6000, 150, 0, 0) == 2, "150 ms a second of partial stall: high"); }
    { run a = r; CHECK(step(&a, &c, 6000, 0, 50, 0) == 2, "50 ms a second of full stall: high"); }
    { run a = r; CHECK(step(&a, &c, 6000, 0, 0, 12000) == 2, "12,000 refaulted pages a second: high"); }
    { run a = r; CHECK(step(&a, &c, TOTAL * 5 / 100, 0, 0, 0) == 3, "MemAvailable under 6 %%: critical"); }
    { run a = r; CHECK(step(&a, &c, 6000, 0, 200, 0) == 3, "200 ms a second of full stall: critical"); }

    // the stall before an lmkd kill seen on the Thor (some +236 ms, full +196 ms in a second, 2.6 GB available) is critical
    { run a = r; CHECK(step(&a, &c, 2592, 236, 196, 80000) == 3, "the Thor's pre-kill second is critical"); }
    // a calm session's area load (MemAvailable 1,680 MiB, light stall, 15,888 refaults in a second) is high, not critical: the governor acts without over-reacting
    { run a = r; CHECK(step(&a, &c, 1680, 20, 10, 15888) == 2, "a calm session's area load is high"); }
    { run a = r; CHECK(step(&a, &c, 1680, 20, 10, 500) == 0, "and the same session between loads is calm"); }

    // down only one level at a time, after cool_ms below that level's marks
    run d = r;
    CHECK(step(&d, &c, 6000, 0, 200, 0) == 3, "critical");
    CHECK(hold(&d, &c, 4, 6000, 0, 0, 0) == 3, "one second calm: still critical (cool_ms %d)", c.cool_ms);
    CHECK(hold(&d, &c, 9, 6000, 0, 0, 0) == 2, "past cool_ms: one level down, to high");
    CHECK(hold(&d, &c, 13, 6000, 0, 0, 0) == 1, "then watch");
    CHECK(hold(&d, &c, 13, 6000, 0, 0, 0) == 0, "then calm");
    // a new spike while cooling resets the wait
    run e = r;
    step(&e, &c, 6000, 0, 200, 0); hold(&e, &c, 8, 6000, 0, 0, 0);
    CHECK(step(&e, &c, 6000, 150, 0, 0) == 3, "a high reading while cooling from critical keeps it critical");
    CHECK(hold(&e, &c, 8, 6000, 0, 0, 0) == 3, "and the wait starts again");

    // unknown figures (no PSI file, no vmstat) count as calm for that signal, never as pressure
    { run a = r; a.s.some_us = a.s.full_us = VKMG_UNKNOWN; a.s.refault = VKMG_UNKNOWN;
      a.s.t_ns += 250 * MS; a.s.avail_mb = 6000; a.s.total_mb = TOTAL; CHECK(vkmg_update(&a.st, &c, &a.s) == 0, "unknown stall and refaults: calm on those"); }
    // a counter that went backwards (not possible from the kernel, but never a huge rate) reads as no stall
    { run a = r; a.s.t_ns += 250 * MS; a.s.some_us -= 1000; a.s.avail_mb = 6000; CHECK(vkmg_update(&a.st, &c, &a.s) == 0, "a counter going back is no stall"); }

    // the switches: DM_VK_MEMGOV_* marks; a mark of 0 turns that signal off
    { vkmg_cfg off = c; off.refault_watch = off.refault_high = 0; run a = r; CHECK(step(&a, &off, 6000, 0, 0, 50000) == 0, "the refault signal off"); }
    // file reads paced at high and critical: the game's own reads stretched over more time, so the area load's refaults come at a rate the kernel reclaims for
    { vkmg_pace p = vkmg_pace_default();
      CHECK(vkmg_read_delay_ns(&p, 0, 8 << 20) == 0 && vkmg_read_delay_ns(&p, 1, 8 << 20) == 0, "calm and watch: reads are not paced");
      CHECK(vkmg_read_delay_ns(&p, 2, 32ull << 20) == 1000000000ull && vkmg_read_delay_ns(&p, 2, 4ull << 20) == 125000000ull, "high: 32 MiB a second (4 MiB wait 125 ms), under the refault mark the paced reads alone would reach (8,192 pages a second against 10,000)");
      CHECK(vkmg_read_delay_ns(&p, 3, 12ull << 20) == 1000000000ull && vkmg_read_delay_ns(&p, 3, 3ull << 20) == 250000000ull, "critical: 12 MiB a second");
      CHECK(vkmg_read_delay_ns(&p, 2, 512ull << 20) == (uint64_t)p.max_ms * 1000000ull, "one read waits at most max_ms (%d)", p.max_ms);
      vkmg_pace off = p; off.high_mbs = off.crit_mbs = 0; CHECK(vkmg_read_delay_ns(&off, 3, 8 << 20) == 0, "a rate of 0 turns the pacing off"); }
    printf("t_android_memgov: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
