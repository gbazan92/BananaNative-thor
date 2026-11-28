// The pipeline store (dm/gfx/vk_android/vka_pstore.h): one driver blob per pipeline key, read on demand, kept within a disk budget
#include "../../gfx/vk_android/vka_pstore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static const uint8_t UUID_A[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t UUID_B[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};

static void blob(uint8_t *b, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(seed * 31u + i * 7u); }
static int has(vkps *s, uint64_t key, unsigned seed, size_t n) {   // 1: the store answers key with the blob of that seed and size
    void *d = NULL; size_t m = 0; uint8_t want[4096];
    if (!vkps_get(s, key, &d, &m)) return 0;
    blob(want, n, seed); int ok = m == n && !memcmp(d, want, n); free(d); return ok;
}
static long fsize(const char *p) { struct stat st; return stat(p, &st) ? -1 : (long)st.st_size; }

int main(void) {
    char dir[] = "/tmp/t_pstore_XXXXXX"; if (!mkdtemp(dir)) { printf("mkdtemp\n"); return 1; }
    char dat[600]; snprintf(dat, sizeof dat, "%s/" VKPS_DATA, dir);
    uint8_t b[4096]; vkps s;

    // a pipeline's blob comes back as it was put; a key never put is a miss
    CHECK(vkps_open(&s, dir, UUID_A, 1 << 20), "open a new store");
    blob(b, 1000, 1); CHECK(vkps_put(&s, 0x1111, b, 1000), "put");
    blob(b, 3000, 2); CHECK(vkps_put(&s, 0x2222, b, 3000), "put");
    CHECK(has(&s, 0x1111, 1, 1000) && has(&s, 0x2222, 2, 3000), "each blob comes back as it was put");
    { void *d = (void *)1; size_t m = 7; CHECK(!vkps_get(&s, 0x3333, &d, &m) && d == NULL && m == 0, "a key never put is a miss"); }
    CHECK(vkps_count(&s) == 2, "two entries");
    vkps_close(&s);

    // entries persist across runs, and a key put again answers its newest blob, then and after reopening
    CHECK(vkps_open(&s, dir, UUID_A, 1 << 20), "reopen");
    CHECK(has(&s, 0x1111, 1, 1000) && has(&s, 0x2222, 2, 3000), "the entries persist across runs");
    blob(b, 500, 3); CHECK(vkps_put(&s, 0x1111, b, 500), "put a key again");
    CHECK(has(&s, 0x1111, 3, 500), "a key put again answers its newest blob");
    vkps_close(&s);
    CHECK(vkps_open(&s, dir, UUID_A, 1 << 20), "reopen");
    CHECK(has(&s, 0x1111, 3, 500) && vkps_count(&s) == 2, "the newest blob after reopening, still two entries");
    vkps_close(&s);

    // a run killed in the middle of a write leaves a torn last record: the entries before it stay, the torn one is dropped and the file ends where they end
    long good = fsize(dat);
    { FILE *f = fopen(dat, "ab"); uint8_t junk[40]; blob(junk, sizeof junk, 9); memcpy(junk, "PSE1", 4); fwrite(junk, 1, sizeof junk, f); fclose(f); }
    CHECK(vkps_open(&s, dir, UUID_A, 1 << 20), "open with a torn tail");
    CHECK(has(&s, 0x1111, 3, 500) && has(&s, 0x2222, 2, 3000) && vkps_count(&s) == 2, "the entries before a torn record stay");
    CHECK(fsize(dat) == good, "the torn record is cut off the file (%ld, want %ld)", fsize(dat), good);
    blob(b, 200, 4); CHECK(vkps_put(&s, 0x4444, b, 200) && has(&s, 0x4444, 4, 200), "the store takes new entries after a torn tail");
    vkps_close(&s);

    // a record whose bytes changed on disk is a miss, not a wrong blob (the driver would get garbage), and the others still answer
    {
        FILE *f = fopen(dat, "r+b"); fseek(f, (long)VKPS_REC_HDR + 10, SEEK_SET); uint8_t x = 0x5a; fwrite(&x, 1, 1, f); fclose(f);   // a byte of the first record's blob
        CHECK(vkps_open(&s, dir, UUID_A, 1 << 20), "open with a damaged record");
        CHECK(!has(&s, 0x1111, 1, 1000) && has(&s, 0x2222, 2, 3000), "a damaged record is a miss; the others answer");
        vkps_close(&s);
    }

    // another driver build (pipelineCacheUUID) starts the store empty: its blobs would be ignored by this driver anyway
    CHECK(vkps_open(&s, dir, UUID_B, 1 << 20), "open as another driver");
    CHECK(vkps_count(&s) == 0 && !has(&s, 0x2222, 2, 3000), "another driver's store starts empty");
    vkps_close(&s);

    // over the disk budget, the entries used longest ago go first and the store ends within the budget; the ones used in this run stay
    {
        char d2[] = "/tmp/t_pstore2_XXXXXX"; if (!mkdtemp(d2)) return 1;
        char dat2[600]; snprintf(dat2, sizeof dat2, "%s/" VKPS_DATA, d2);
        CHECK(vkps_open(&s, d2, UUID_A, 1 << 20), "open");
        for (unsigned i = 0; i < 8; i++) { blob(b, 1000, 10 + i); vkps_put(&s, 0x100 + i, b, 1000); }   // run 1 makes 8 pipelines
        vkps_close(&s);
        CHECK(vkps_open(&s, d2, UUID_A, 1 << 20), "open");   // run 2 uses only 0x105..0x107
        for (unsigned i = 5; i < 8; i++) CHECK(has(&s, 0x100 + i, 10 + i, 1000), "run 2 reads its pipelines");
        vkps_close(&s);
        uint64_t budget = 4 * (1000 + VKPS_REC_HDR);
        CHECK(vkps_open(&s, d2, UUID_A, budget), "open with a budget of four entries");
        CHECK(vkps_flush(&s), "flush");
        CHECK(fsize(dat2) >= 0 && (uint64_t)fsize(dat2) <= budget, "the file ends within the budget (%ld, budget %llu)", fsize(dat2), (unsigned long long)budget);
        int kept = 0; for (unsigned i = 5; i < 8; i++) kept += has(&s, 0x100 + i, 10 + i, 1000);
        int old = 0; for (unsigned i = 0; i < 5; i++) old += has(&s, 0x100 + i, 10 + i, 1000);
        CHECK(kept == 3, "the pipelines used last stay (%d of 3)", kept);
        CHECK(old <= 1, "the ones used longest ago go first (%d of 5 left)", old);
        vkps_close(&s);
        CHECK(vkps_open(&s, d2, UUID_A, budget), "reopen after the eviction");
        kept = 0; for (unsigned i = 5; i < 8; i++) kept += has(&s, 0x100 + i, 10 + i, 1000);
        CHECK(kept == 3, "the kept entries survive the rewrite");
        vkps_close(&s);
        char cmd[700]; snprintf(cmd, sizeof cmd, "rm -rf %s", d2); if (system(cmd)) {}
    }

    // Whether a stored blob was taken (vkps_probe_first, vkps_taken). Turnip sets the whole pipeline's APPLICATION_PIPELINE_CACHE_HIT when any stage was found in a
    // cache, so a pipeline whose fragment shader was compiled (Ocarina of Time after an ir3 option change, 2026-11-28: "hit for some stages; vertex 8 ms, fragment
    // 42 ms", 200 a start) counted as taken and was never put: every start compiled it again
    CHECK(vkps_probe_first(1, 1, 0) && !vkps_probe_first(0, 1, 0) && !vkps_probe_first(1, 0, 0) && !vkps_probe_first(1, 1, 1),
          "a cache-only try first: a stored blob, cache control, the caller not asking for it itself");
    CHECK(!vkps_taken(1, 0, 1, 1, 120000000ull, 20), "tried cache-only and a compile was required: not taken, though the hit bit is set (put)");
    CHECK(vkps_taken(1, 1, 1, 0, 300000ull, 20), "made cache-only: taken");
    CHECK(!vkps_taken(0, 0, 1, 1, 120000000ull, 20), "no cache control: the hit bit with a 120 ms make is a stage compiled, not taken");
    CHECK(vkps_taken(0, 0, 1, 0, 300000ull, 20), "no cache control: made in 0.3 ms with no hit bit (Turnip from the blob) is taken");
    CHECK(!vkps_taken(0, 0, 0, 1, 300000ull, 20), "no stored blob: never taken");
    char cmd[700]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir); if (system(cmd)) {}
    printf("t_android_pstore: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
