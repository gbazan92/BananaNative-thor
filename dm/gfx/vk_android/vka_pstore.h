// The pipeline store (vka_pso.c): one driver blob per pipeline key, kept in files of the driver's own folder and read on demand, so a run loads only the pipelines it
// makes. Why: a VkPipelineCache's data is opaque, so the whole-cache file (vk_pipelines-<driver>-fp0.bin) could only be loaded whole or thrown away, and a driver
// that deserializes every object of a cache when it is created (Mesa's vk_pipeline_cache_load: Turnip uploads each shader at once) paid for all of them. On an AYN Thor
// (11 GiB, Turnip) Ocarina of Time's file grew 66 -> 83 -> 114 -> 153 MB over four sessions; over the size cap (vka_pccap.h) it was dropped and the session stuttered on
// every pipeline, under it lmkd killed the game (5.2 GB, 2026-11-25). Here each pipeline is made with a small cache of its own: created from its blob when the store
// has one, empty when not (the blob the driver then writes into it is put here). Nothing else is loaded, and the files stay within a disk budget, the pipelines used
// longest ago going first.
//   <dir>/pstore.hdr   magic, version, the driver's pipelineCacheUUID, the run counter: another driver build starts the store empty
//   <dir>/pstore.dat   records appended as pipelines are made: a header (magic, length, key, CRC-32 of the blob) and the blob. A record cut by a killed run is
//                      dropped at the next open; one whose bytes changed on disk is a miss, never a wrong blob for the driver
//   <dir>/pstore.use   the run in which each key was last read or put (written by vkps_flush): what the budget evicts by
// Free of Vulkan so the host's unit test (dm/host/tests/t_android_pstore.c) checks it. Thread-safe: one mutex per store, file reads with pread outside no lock state.
#pragma once
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define VKPS_HDR "pstore.hdr"
#define VKPS_DATA "pstore.dat"
#define VKPS_USE "pstore.use"
#define VKPS_VERSION 1u
#define VKPS_REC_HDR 24u   // record header: magic "PSE1", blob length (u32), key (u64), CRC-32 of the blob (u32), zero (u32)
#define VKPS_MAX_BLOB (64u << 20)

typedef struct { uint64_t key, off, last; uint32_t len, used; } vkps_ent;
typedef struct {
    pthread_mutex_t mu;
    char dir[512];
    int fd;                 // pstore.dat, read and appended
    uint64_t end;           // where the next record goes
    uint64_t live;          // bytes of the records the index points at (headers included)
    uint64_t budget;        // disk budget in bytes (0: none)
    uint64_t run;           // this run's number (pstore.hdr's counter, one more than the last run's)
    uint8_t uuid[16];
    vkps_ent *t; uint32_t cap, n;   // open-addressing index by key
} vkps;

static uint32_t vkps_crc(const void *p, size_t n) {
    static uint32_t tab[256]; static int init;
    if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; tab[i] = c; } init = 1; }
    uint32_t c = 0xffffffffu; const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ b[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}
static uint64_t vkps_mix(uint64_t k) { k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; return k; }
static vkps_ent *vkps_slot(vkps *s, uint64_t key) {   // the entry of key, or the empty slot it would take
    uint32_t m = s->cap - 1, i = (uint32_t)vkps_mix(key) & m;
    while (s->t[i].used && s->t[i].key != key) i = (i + 1) & m;
    return &s->t[i];
}
static int vkps_grow(vkps *s) {
    if ((s->n + 1) * 2 <= s->cap) return 1;
    uint32_t oc = s->cap; vkps_ent *ot = s->t;
    s->cap = oc ? oc * 2 : 1024; s->t = calloc(s->cap, sizeof *s->t);
    if (!s->t) { s->t = ot; s->cap = oc; return 0; }
    for (uint32_t i = 0; i < oc; i++) if (ot[i].used) *vkps_slot(s, ot[i].key) = ot[i];
    free(ot); return 1;
}
static void vkps_index(vkps *s, uint64_t key, uint64_t off, uint32_t len, uint64_t last) {
    if (!vkps_grow(s)) return;
    vkps_ent *e = vkps_slot(s, key);
    if (e->used) s->live -= VKPS_REC_HDR + e->len; else s->n++;
    *e = (vkps_ent){key, off, last, len, 1};
    s->live += VKPS_REC_HDR + len;
}
static void vkps_drop(vkps *s, vkps_ent *e) {   // remove e, moving the entries after it in its cluster back (no tombstones)
    uint32_t m = s->cap - 1, i = (uint32_t)(e - s->t);
    s->live -= VKPS_REC_HDR + e->len; s->n--; s->t[i].used = 0;
    for (uint32_t j = (i + 1) & m; s->t[j].used; j = (j + 1) & m) { vkps_ent x = s->t[j]; s->t[j].used = 0; *vkps_slot(s, x.key) = x; }
}
// The pages a read or write of the store brought into the page cache, given back at once: a warm store hands out its pipelines in a burst (the boot hold made
// 3,245 in 1.6 s, reading ~250 MB, on an AYN Thor, 2026-11-25), and those pages pushed the game's file-backed memory pools out of the page cache; the game then
// refaulted them (12,000-21,000 major faults a second) and lmkd killed it on PSI pressure with 4 GB still available. The store's bytes are read once a run each
static void vkps_drop_pages(int fd, uint64_t off, uint64_t len) {
#if defined(__linux__)
    posix_fadvise(fd, (off_t)off, (off_t)len, POSIX_FADV_DONTNEED);
#else
    (void)fd; (void)off; (void)len;
#endif
}
static void vkps_path(const vkps *s, char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", s->dir, name); }
static int vkps_write_file(const char *path, const void *d, size_t n) {   // whole or not at all, through <path>.tmp
    char tmp[600]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660); if (fd < 0) return 0;
    int ok = write(fd, d, n) == (ssize_t)n && !fsync(fd); close(fd);
    if (ok && !rename(tmp, path)) return 1;
    unlink(tmp); return 0;
}
static void vkps_put_u32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void vkps_put_u64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint32_t vkps_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t vkps_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

// Opens (making the folder and files as needed) the store of the driver whose pipelineCacheUUID is uuid. budget: disk bytes vkps_flush keeps it within (0 = none).
// 1 = open (an empty store too); 0 = no store (the folder cannot be made or written): the caller makes its pipelines without one
static int vkps_open(vkps *s, const char *dir, const uint8_t uuid[16], uint64_t budget) {
    memset(s, 0, sizeof *s); pthread_mutex_init(&s->mu, NULL); s->fd = -1;
    snprintf(s->dir, sizeof s->dir, "%s", dir); memcpy(s->uuid, uuid, 16); s->budget = budget;
    mkdir(dir, 0770);
    char hp[600], dp[600], up[600]; vkps_path(s, hp, sizeof hp, VKPS_HDR); vkps_path(s, dp, sizeof dp, VKPS_DATA); vkps_path(s, up, sizeof up, VKPS_USE);
    uint8_t h[32] = {0}; int same = 0; uint64_t last_run = 0;
    { int fd = open(hp, O_RDONLY | O_CLOEXEC); if (fd >= 0) { same = read(fd, h, sizeof h) == (ssize_t)sizeof h && !memcmp(h, "VKPS", 4) && vkps_u32(h + 4) == VKPS_VERSION && !memcmp(h + 8, uuid, 16); close(fd); } }
    if (same) last_run = vkps_u64(h + 24);
    else { unlink(dp); unlink(up); }   // another driver build or no store yet: start empty
    s->run = last_run + 1;
    memcpy(h, "VKPS", 4); vkps_put_u32(h + 4, VKPS_VERSION); memcpy(h + 8, uuid, 16); vkps_put_u64(h + 24, s->run);
    if (!vkps_write_file(hp, h, sizeof h)) return 0;
    if ((s->fd = open(dp, O_RDWR | O_CREAT | O_CLOEXEC, 0660)) < 0) return 0;
    // the index: every record's header, in order (a later record of a key replaces the earlier); stops at the first record that is cut or not one
    struct stat st; uint64_t size = fstat(s->fd, &st) ? 0 : (uint64_t)st.st_size, off = 0;
    while (off + VKPS_REC_HDR <= size) {
        uint8_t r[VKPS_REC_HDR];
        if (pread(s->fd, r, sizeof r, (off_t)off) != (ssize_t)sizeof r || memcmp(r, "PSE1", 4)) break;
        uint32_t len = vkps_u32(r + 4);
        if (!len || len > VKPS_MAX_BLOB || off + VKPS_REC_HDR + len > size) break;
        vkps_index(s, vkps_u64(r + 8), off, len, 0);
        off += VKPS_REC_HDR + len;
    }
    if (off < size && ftruncate(s->fd, (off_t)off)) {}   // (a torn record from a killed run)
    s->end = off;
    // the runs each key was last used in
    FILE *u = fopen(up, "rb");
    if (u) { uint8_t r[16]; while (fread(r, 1, 16, u) == 16) { vkps_ent *e = s->cap ? vkps_slot(s, vkps_u64(r)) : NULL; if (e && e->used) e->last = vkps_u64(r + 8); } fclose(u); }
    return 1;
}
// The blob of key into *out (malloc'd; the caller frees it) and its size: 1; 0 = a miss (*out NULL), also for a record whose bytes no longer match their CRC (dropped)
static int vkps_get(vkps *s, uint64_t key, void **out, size_t *n) {
    *out = NULL; *n = 0;
    if (s->fd < 0) return 0;
    pthread_mutex_lock(&s->mu);
    vkps_ent *e = s->cap ? vkps_slot(s, key) : NULL;
    if (!e || !e->used) { pthread_mutex_unlock(&s->mu); return 0; }
    uint64_t off = e->off; uint32_t len = e->len;
    pthread_mutex_unlock(&s->mu);
    uint8_t r[VKPS_REC_HDR]; uint8_t *d = malloc(len);
    int ok = d && pread(s->fd, r, sizeof r, (off_t)off) == (ssize_t)sizeof r && !memcmp(r, "PSE1", 4) && vkps_u64(r + 8) == key && vkps_u32(r + 4) == len &&
             pread(s->fd, d, len, (off_t)(off + VKPS_REC_HDR)) == (ssize_t)len && vkps_crc(d, len) == vkps_u32(r + 16);
    vkps_drop_pages(s->fd, off, VKPS_REC_HDR + len);
    pthread_mutex_lock(&s->mu);
    e = vkps_slot(s, key);
    if (e->used && e->off == off) { if (ok) e->last = s->run; else vkps_drop(s, e); }
    pthread_mutex_unlock(&s->mu);
    if (!ok) { free(d); return 0; }
    *out = d; *n = len; return 1;
}
// Appends key's blob (replacing an earlier one): 1 = written
static int vkps_put(vkps *s, uint64_t key, const void *d, size_t n) {
    if (s->fd < 0 || !n || n > VKPS_MAX_BLOB) return 0;
    uint8_t r[VKPS_REC_HDR] = {0}; memcpy(r, "PSE1", 4); vkps_put_u32(r + 4, (uint32_t)n); vkps_put_u64(r + 8, key); vkps_put_u32(r + 16, vkps_crc(d, n));
    pthread_mutex_lock(&s->mu);
    uint64_t off = s->end;
    int ok = pwrite(s->fd, r, sizeof r, (off_t)off) == (ssize_t)sizeof r && pwrite(s->fd, d, n, (off_t)(off + VKPS_REC_HDR)) == (ssize_t)n;
    if (ok) { s->end = off + VKPS_REC_HDR + n; vkps_index(s, key, off, (uint32_t)n, s->run); vkps_drop_pages(s->fd, off, VKPS_REC_HDR + n); }   // (dirty pages: written back first, then dropped)
    else if (ftruncate(s->fd, (off_t)off)) {}   // (a partial record would cut the store at the next open)
    pthread_mutex_unlock(&s->mu);
    return ok;
}
static int vkps_by_last(const void *a, const void *b) { const vkps_ent *x = a, *y = b; return x->last < y->last ? 1 : x->last > y->last ? -1 : 0; }
// Writes the runs each key was last used in, and rewrites the records when the file holds more than the budget (keeping the most recently used up to three quarters of
// it) or mostly records replaced since: 1 = done
static int vkps_flush(vkps *s) {
    if (s->fd < 0) return 0;
    pthread_mutex_lock(&s->mu);
    int ok = 1;
    int over = s->budget && s->end > s->budget, stale = s->end > 4096 && s->live * 2 < s->end;
    if (over || stale) {
        vkps_ent *all = malloc(sizeof *all * (s->n ? s->n : 1)); uint32_t m = 0;
        for (uint32_t i = 0; i < s->cap; i++) if (s->t[i].used) all[m++] = s->t[i];
        qsort(all, m, sizeof *all, vkps_by_last);
        uint64_t keep = over ? s->budget / 4 * 3 : UINT64_MAX, sum = 0;
        char dp[600], tp[620]; vkps_path(s, dp, sizeof dp, VKPS_DATA); snprintf(tp, sizeof tp, "%s.tmp", dp);
        int fd = open(tp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0660);
        ok = fd >= 0;
        uint32_t k = 0; uint8_t *buf = NULL;
        for (; ok && k < m && sum + VKPS_REC_HDR + all[k].len <= keep; k++) {   // most recently used first, until the budget's three quarters
            uint32_t len = VKPS_REC_HDR + all[k].len;
            uint8_t *nb = realloc(buf, len); if (!nb) { ok = 0; break; } buf = nb;
            if (pread(s->fd, buf, len, (off_t)all[k].off) != (ssize_t)len || pwrite(fd, buf, len, (off_t)sum) != (ssize_t)len) { ok = 0; break; }
            all[k].off = sum; sum += len;
        }
        free(buf);
        if (ok && !fsync(fd) && !rename(tp, dp)) {
            close(s->fd); s->fd = fd;
            memset(s->t, 0, sizeof *s->t * s->cap); s->n = 0; s->live = 0;
            for (uint32_t i = 0; i < k; i++) vkps_index(s, all[i].key, all[i].off, all[i].len, all[i].last);
            s->end = sum;
        } else { if (fd >= 0) close(fd); unlink(tp); ok = 0; }
        free(all);
    }
    // the use file: key and the run it was last used in, for every entry
    uint8_t *u = malloc((size_t)s->n * 16 + 1); size_t un = 0;
    if (u) { for (uint32_t i = 0; i < s->cap; i++) if (s->t[i].used) { vkps_put_u64(u + un, s->t[i].key); vkps_put_u64(u + un + 8, s->t[i].last); un += 16; } }
    char up[600]; vkps_path(s, up, sizeof up, VKPS_USE);
    if (!u || !vkps_write_file(up, u, un)) ok = 0;
    free(u);
    pthread_mutex_unlock(&s->mu);
    return ok;
}
static void vkps_close(vkps *s) {
    if (s->fd >= 0) { vkps_flush(s); close(s->fd); }
    free(s->t); s->t = NULL; s->cap = s->n = 0; s->fd = -1;
    pthread_mutex_destroy(&s->mu);
}
static inline uint32_t vkps_count(vkps *s) { pthread_mutex_lock(&s->mu); uint32_t n = s->n; pthread_mutex_unlock(&s->mu); return n; }
static inline uint64_t vkps_bytes(vkps *s) { pthread_mutex_lock(&s->mu); uint64_t n = s->end; pthread_mutex_unlock(&s->mu); return n; }

// Whether a stored blob was taken by the driver (vka_pso.c ps_make), the part that needs no device. With pipelineCreationCacheControl the pipeline is first made
// from the blob cache-only (FAIL_ON_PIPELINE_COMPILE_REQUIRED) unless the caller asked for that itself: probe_first
static inline int vkps_probe_first(int had, int cache_ctl, int caller_fail) { return had && cache_ctl && !caller_fail; }
// taken: probed, its result (probe_ok: made without a compile); otherwise the make's time against hit_ms alone. The driver's whole-pipeline hit bit does not say
// the blob was taken: Turnip sets it when any stage was found in a cache (a stage compiled beside it, tens to hundreds of ms), and never for a pipeline it made
// from the blob in well under a millisecond (only VALID)
static inline int vkps_taken(int probed, int probe_ok, int had, int hit_bit, uint64_t ns, int hit_ms) {
    (void)hit_bit;
    if (!had) return 0;
    if (probed) return probe_ok;
    return ns < (uint64_t)hit_ms * 1000000ull;
}
