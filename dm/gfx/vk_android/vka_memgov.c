// The memory governor (vka_memgov.h has the policy and why): a thread samples the kernel's memory figures every DM_VK_MEMGOV_MS (250) and publishes one pressure level
// that the texture cache (vka_tex.c img_limit_update) and the pipeline compile gate (vka_pso.c gate_enter) act on at once, instead of each waiting for a 10-second
// average of its own. DM_VK_MEMGOV=0 turns it off (the level stays 0, and both behave as before). The log gets a line at each change of level (the first 64) and the
// time spent at each level once a minute and in the `ctl stats` texture cache line
#if defined(__ANDROID__)
#include "vka.h"
#include "vka_memgov.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static _Atomic int g_level, g_started;
static _Atomic uint64_t g_in_level_ns[4], g_changes;
static uint64_t mg_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static ssize_t mg_slurp(const char *p, char *b, size_t n) { int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return -1; ssize_t r = read(fd, b, n - 1); close(fd); if (r >= 0) b[r] = 0; return r; }
static uint64_t mg_field(const char *b, const char *key) {   // the number after key (meminfo "MemAvailable:", vmstat "workingset_refault_file ", PSI "total="), or VKMG_UNKNOWN
    const char *p = b ? strstr(b, key) : NULL;
    return p ? strtoull(p + strlen(key), NULL, 10) : VKMG_UNKNOWN;
}
static void mg_sample(vkmg_sample *s) {
    static char mi[4096], vm[16384], ps[512];
    s->t_ns = mg_now();
    s->avail_mb = s->total_mb = 0;
    if (mg_slurp("/proc/meminfo", mi, sizeof mi) > 0) { uint64_t a = mg_field(mi, "MemAvailable:"), t = mg_field(mi, "MemTotal:");
        if (a != VKMG_UNKNOWN && t != VKMG_UNKNOWN) { s->avail_mb = a >> 10; s->total_mb = t >> 10; } }
    s->some_us = s->full_us = VKMG_UNKNOWN;
    if (mg_slurp("/proc/pressure/memory", ps, sizeof ps) > 0) { char *f = strstr(ps, "full"); s->some_us = mg_field(ps, "total="); if (f) s->full_us = mg_field(f, "total="); }
    s->refault = VKMG_UNKNOWN;
    if (mg_slurp("/proc/vmstat", vm, sizeof vm) > 0) { s->refault = mg_field(vm, "workingset_refault_file "); if (s->refault == VKMG_UNKNOWN) s->refault = mg_field(vm, "workingset_refault "); }
    if (!s->total_mb) s->avail_mb = s->total_mb = 1;   // (no meminfo: the backstop reads as calm)
}
static const char *mg_name(int l) { static const char *n[] = {"calm", "watch", "high", "critical"}; return l >= 0 && l < 4 ? n[l] : "?"; }
void vka_memgov_stats(char *o, size_t n);
static void *mg_main(void *arg) {
    (void)arg; pthread_setname_np(pthread_self(), "vk-memgov");
    vkmg_cfg c = vkmg_cfg_default();
    c.cool_ms = VKA_ENV("DM_VK_MEMGOV_COOL_MS", c.cool_ms);
    c.some_watch = VKA_ENV("DM_VK_MEMGOV_SOME_MS", c.some_watch); c.some_high = c.some_watch * 3;
    c.refault_watch = VKA_ENV("DM_VK_MEMGOV_REFAULTS", c.refault_watch); c.refault_high = c.refault_watch * 10 / 3;
    int every = VKA_ENV("DM_VK_MEMGOV_MS", 250); if (every < 50) every = 50;
    vkmg_state st = {0}; vkmg_sample s;
    uint64_t t_last = mg_now(), t_report = t_last; int was = 0;
    for (;;) {
        mg_sample(&s);
        int l = vkmg_update(&st, &c, &s);
        uint64_t t = s.t_ns; atomic_fetch_add(&g_in_level_ns[was], t - t_last); t_last = t;
        if (l != was) {
            atomic_store(&g_level, l); uint64_t k = atomic_fetch_add(&g_changes, 1);
            if (k < 64) VLOG("memory governor: %s (was %s): partial stall %.0f ms/s, full %.0f ms/s, file refaults %.0f/s, MemAvailable %llu of %llu MiB",
                             mg_name(l), mg_name(was), st.some_ms, st.full_ms, st.refault_s, (unsigned long long)s.avail_mb, (unsigned long long)s.total_mb);
            was = l;
        }
        if (t - t_report >= 60000000000ull) { t_report = t; char line[256]; vka_memgov_stats(line, sizeof line); VLOG("%s", line); }   // (once a minute)
        usleep((useconds_t)every * 1000u);
    }
    return NULL;
}
int vka_memgov_level(void) { return atomic_load_explicit(&g_level, memory_order_relaxed); }
void vka_memgov_start(void) {
    if (!VKA_ENV("DM_VK_MEMGOV", 1) || atomic_exchange(&g_started, 1)) return;
    pthread_t th;
    if (pthread_create(&th, NULL, mg_main, NULL)) { VRED("memory governor: its thread did not start (the level stays calm)"); return; }
    pthread_detach(th);
}
void vka_memgov_stats(char *o, size_t n) {
    snprintf(o, n, "memory governor: %s now; calm %.0f s, watch %.0f s, high %.0f s, critical %.0f s; %llu changes", mg_name(vka_memgov_level()),
             atomic_load(&g_in_level_ns[0]) / 1e9, atomic_load(&g_in_level_ns[1]) / 1e9, atomic_load(&g_in_level_ns[2]) / 1e9, atomic_load(&g_in_level_ns[3]) / 1e9,
             (unsigned long long)atomic_load(&g_changes));
}
#endif
