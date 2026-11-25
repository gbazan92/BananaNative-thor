// The memory pressure line (`[mem] psi:`, vka_mem.c psi_tick; DM_MEM_PSILOG): every n seconds, what the kernel did about memory since the last line. Why: lmkd kills
// on PSI "critical pressure", that is on the time tasks spent stalled waiting for memory, not on MemAvailable. On an AYN Thor (11 GiB) Ocarina of Time ran on Turnip
// with 2.3 GB available and was killed on Qualcomm's driver with 3.8 GB available, both at an area load, so the per-minute `[mem] rss:` line cannot say why. This line
// gives, per interval: the PSI stall time (some / full, /proc/pressure/memory), MemAvailable and MemFree, the working-set refaults (file pages the kernel dropped and
// had to read again), major faults (system and this process), direct reclaim, zram swap traffic, this process's reads from storage and the kgsl page pool.
// Free of Vulkan and of file access so the host's unit test (dm/host/tests/t_android_psilog.c) can check the parser: the caller reads the files and passes their text.
#ifndef VKA_PSILOG_H
#define VKA_PSILOG_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VKPSI_UNKNOWN UINT64_MAX

typedef struct {
    uint64_t some_us, full_us;                 // PSI totals, microseconds stalled
    double some10, full10;                     // PSI avg10, percent
    uint64_t refault_file, refault_anon;       // pages
    uint64_t majflt, scan_direct, steal_direct, swpin, swpout, allocstall;
    uint64_t avail_kb, free_kb;
    uint64_t self_majflt, self_read;           // this process: major faults, bytes read from storage
    uint64_t kgsl;                             // bytes in kgsl's page pool, VKPSI_UNKNOWN when not readable
} vkpsi_t;

static inline void vkpsi_init(vkpsi_t *s) { memset(s, 0, sizeof *s); s->kgsl = VKPSI_UNKNOWN; }

// The number after `key` at the start of a line of `t` (key then a space or ':'); 0 when absent
static inline uint64_t vkpsi_key(const char *t, const char *key) {
    size_t k = strlen(key);
    for (const char *p = t; p && *p; ) {
        if (!strncmp(p, key, k) && (p[k] == ' ' || p[k] == ':')) return strtoull(p + k + 1, NULL, 10);
        p = strchr(p, '\n'); if (p) p++;
    }
    return 0;
}
// The sum of the numbers of every line whose name starts with `prefix` (allocstall_normal, allocstall_movable, ...)
static inline uint64_t vkpsi_sum(const char *t, const char *prefix) {
    size_t k = strlen(prefix); uint64_t s = 0;
    for (const char *p = t; p && *p; ) {
        if (!strncmp(p, prefix, k)) { const char *sp = strchr(p, ' '); const char *nl = strchr(p, '\n'); if (sp && (!nl || sp < nl)) s += strtoull(sp + 1, NULL, 10); }
        p = strchr(p, '\n'); if (p) p++;
    }
    return s;
}
// One line of /proc/pressure/memory ("some ..." or "full ..."): its avg10 and total
static inline void vkpsi_psi_line(const char *t, const char *kind, double *avg10, uint64_t *total) {
    size_t k = strlen(kind);
    for (const char *p = t; p && *p; ) {
        if (!strncmp(p, kind, k) && p[k] == ' ') {
            const char *nl = strchr(p, '\n'), *a = strstr(p, "avg10="), *tt = strstr(p, "total=");
            if (a && (!nl || a < nl)) *avg10 = strtod(a + 6, NULL);
            if (tt && (!nl || tt < nl)) *total = strtoull(tt + 6, NULL, 10);
            return;
        }
        p = strchr(p, '\n'); if (p) p++;
    }
}
// The texts of /proc/pressure/memory, /proc/vmstat, /proc/meminfo, /proc/self/stat, /proc/self/io and kgsl's page_alloc (NULL: not readable)
static inline void vkpsi_parse(vkpsi_t *s, const char *psi, const char *vm, const char *mi, const char *st, const char *io, const char *kgsl) {
    vkpsi_psi_line(psi, "some", &s->some10, &s->some_us);
    vkpsi_psi_line(psi, "full", &s->full10, &s->full_us);
    s->refault_file = vkpsi_key(vm, "workingset_refault_file");
    s->refault_anon = vkpsi_key(vm, "workingset_refault_anon");
    s->majflt = vkpsi_key(vm, "pgmajfault");
    s->scan_direct = vkpsi_key(vm, "pgscan_direct");
    s->steal_direct = vkpsi_key(vm, "pgsteal_direct");
    s->swpin = vkpsi_key(vm, "pswpin");
    s->swpout = vkpsi_key(vm, "pswpout");
    s->allocstall = vkpsi_sum(vm, "allocstall_");
    s->avail_kb = vkpsi_key(mi, "MemAvailable");
    s->free_kb = vkpsi_key(mi, "MemFree");
    // /proc/self/stat: the name is in parentheses and may hold spaces or parentheses, so the fields count from the last ')': state is the 1st, majflt the 10th
    const char *r = strrchr(st, ')'); s->self_majflt = 0;
    if (r) {
        const char *p = r + 1; int f = 0;
        while (*p && f < 10) { while (*p == ' ') p++; if (!*p) break; if (++f == 10) { s->self_majflt = strtoull(p, NULL, 10); break; } while (*p && *p != ' ') p++; }
    }
    s->self_read = vkpsi_key(io, "read_bytes");
    s->kgsl = kgsl && *kgsl >= '0' && *kgsl <= '9' ? strtoull(kgsl, NULL, 10) : VKPSI_UNKNOWN;
}

static inline uint64_t vkpsi_d(uint64_t a, uint64_t b) { return b >= a ? b - a : 0; }

// The line's text for the interval from `a` to `b`
static inline void vkpsi_format(char *out, size_t n, const vkpsi_t *a, const vkpsi_t *b) {
    char kg[32];
    if (b->kgsl == VKPSI_UNKNOWN) snprintf(kg, sizeof kg, "n/a"); else snprintf(kg, sizeof kg, "%llu MiB", (unsigned long long)(b->kgsl >> 20));
    snprintf(out, n,
             "stall some +%llu ms full +%llu ms (avg10 some %.1f full %.1f); MemAvailable %llu MiB, free %llu; refaults file +%llu anon +%llu; "
             "major faults +%llu (this process +%llu); direct reclaim scanned +%llu, stalls +%llu; swap in +%llu out +%llu; this process read +%.1f MiB; kgsl pages %s",
             (unsigned long long)(vkpsi_d(a->some_us, b->some_us) / 1000), (unsigned long long)(vkpsi_d(a->full_us, b->full_us) / 1000), b->some10, b->full10,
             (unsigned long long)(b->avail_kb >> 10), (unsigned long long)(b->free_kb >> 10),
             (unsigned long long)vkpsi_d(a->refault_file, b->refault_file), (unsigned long long)vkpsi_d(a->refault_anon, b->refault_anon),
             (unsigned long long)vkpsi_d(a->majflt, b->majflt), (unsigned long long)vkpsi_d(a->self_majflt, b->self_majflt),
             (unsigned long long)vkpsi_d(a->scan_direct, b->scan_direct), (unsigned long long)vkpsi_d(a->allocstall, b->allocstall),
             (unsigned long long)vkpsi_d(a->swpin, b->swpin), (unsigned long long)vkpsi_d(a->swpout, b->swpout),
             vkpsi_d(a->self_read, b->self_read) / 1048576.0, kg);
}
#endif
