// The memory pressure line (dm/gfx/vk_android/vka_psilog.h; vka_mem.c psi_tick)
#include "../../gfx/vk_android/vka_psilog.h"
#include <stdio.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static const char *PSI0 = "some avg10=0.00 avg60=0.41 avg300=0.29 total=1874944\nfull avg10=0.00 avg60=0.12 avg300=0.08 total=1094549\n";
static const char *PSI1 = "some avg10=42.50 avg60=9.10 avg300=2.00 total=2574944\nfull avg10=30.25 avg60=5.00 avg300=1.00 total=1594549\n";
static const char *VM0 = "nr_free_pages 1000\nworkingset_refault_anon 200\nworkingset_refault_file 870319\npgmajfault 216172\n"
                         "pgscan_direct 276956\npgsteal_direct 9654\npswpin 200\npswpout 466901\nallocstall_normal 128\nallocstall_movable 0\n";
static const char *VM1 = "nr_free_pages 900\nworkingset_refault_anon 260\nworkingset_refault_file 880319\npgmajfault 218172\n"
                         "pgscan_direct 286956\npgsteal_direct 9954\npswpin 260\npswpout 467901\nallocstall_normal 131\nallocstall_movable 2\n";
static const char *MI = "MemTotal:       11535400 kB\nMemFree:         1742792 kB\nMemAvailable:    3948544 kB\nCached:          2244716 kB\n";
static const char *ST0 = "9878 (ve.android:game) S 1825 1825 0 0 -1 4194624 165508 0 4959 0 120 30\n";
static const char *ST1 = "9878 (a (b) c) R 1825 1825 0 0 -1 4194624 175508 0 6959 0 130 40\n";
static const char *IO0 = "rchar: 100\nwchar: 50\nsyscr: 1\nsyscw: 1\nread_bytes: 1048576\nwrite_bytes: 0\n";
static const char *IO1 = "rchar: 100\nwchar: 50\nsyscr: 1\nsyscw: 1\nread_bytes: 53477376\nwrite_bytes: 0\n";

int main(void) {
    vkpsi_t a, b; char line[1024];
    vkpsi_init(&a); vkpsi_init(&b);
    vkpsi_parse(&a, PSI0, VM0, MI, ST0, IO0, "76234752\n");
    CHECK(a.some_us == 1874944 && a.full_us == 1094549, "PSI totals: %llu %llu", (unsigned long long)a.some_us, (unsigned long long)a.full_us);
    CHECK(a.refault_file == 870319 && a.refault_anon == 200 && a.majflt == 216172, "vmstat counters");
    CHECK(a.scan_direct == 276956 && a.swpin == 200 && a.swpout == 466901 && a.allocstall == 128, "reclaim and swap counters");
    CHECK(a.avail_kb == 3948544 && a.free_kb == 1742792, "meminfo");
    CHECK(a.self_majflt == 4959, "this process's major faults: %llu", (unsigned long long)a.self_majflt);
    CHECK(a.self_read == 1048576, "this process's storage reads");
    CHECK(a.kgsl == 76234752, "kgsl pages");

    vkpsi_parse(&b, PSI1, VM1, MI, ST1, IO1, NULL);
    CHECK(b.self_majflt == 6959, "a name with spaces and parentheses: %llu", (unsigned long long)b.self_majflt);
    CHECK(b.allocstall == 133, "allocstall sums the zones: %llu", (unsigned long long)b.allocstall);
    CHECK(b.kgsl == VKPSI_UNKNOWN, "kgsl not readable: unknown");
    CHECK(b.some10 > 42.4 && b.some10 < 42.6 && b.full10 > 30.2 && b.full10 < 30.3, "avg10");

    vkpsi_format(line, sizeof line, &a, &b);
    CHECK(strstr(line, "stall some +700 ms full +500 ms") != NULL, "stall deltas: %s", line);
    CHECK(strstr(line, "avg10 some 42.5 full 30.2") != NULL, "avg10 text: %s", line);
    CHECK(strstr(line, "MemAvailable 3856 MiB, free 1701") != NULL, "meminfo text: %s", line);
    CHECK(strstr(line, "refaults file +10000 anon +60") != NULL, "refaults: %s", line);
    CHECK(strstr(line, "major faults +2000 (this process +2000)") != NULL, "major faults: %s", line);
    CHECK(strstr(line, "direct reclaim scanned +10000, stalls +5") != NULL, "direct reclaim: %s", line);
    CHECK(strstr(line, "swap in +60 out +1000") != NULL, "swap: %s", line);
    CHECK(strstr(line, "this process read +50.0 MiB") != NULL, "reads: %s", line);
    CHECK(strstr(line, "kgsl pages n/a") != NULL, "kgsl unknown: %s", line);

    vkpsi_format(line, sizeof line, &b, &a);
    CHECK(strstr(line, "stall some +0 ms") != NULL, "a counter going backwards counts as 0: %s", line);
    CHECK(strstr(line, "kgsl pages 72 MiB") != NULL, "kgsl known: %s", line);

    vkpsi_t c; vkpsi_init(&c); vkpsi_parse(&c, "", "", "", "", "", "");
    CHECK(c.some_us == 0 && c.avail_kb == 0 && c.self_majflt == 0 && c.kgsl == VKPSI_UNKNOWN, "empty files leave zeros");
    printf("t_android_psilog: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
