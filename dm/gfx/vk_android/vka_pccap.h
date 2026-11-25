// The pipeline cache file's size cap (vka_pso.c pc_open_once): on a device of 12 GB or less a cache file over the cap is not read, and the prewarm list of earlier runs
// is not taken either, so the run starts with this run's pipelines only and its first save replaces both files with them. Why: the driver loads every object of the
// cache data at vkCreatePipelineCache (Turnip uploads each shader at once), and the file only grows within one shader library (each save writes back everything it was
// opened with plus the run's new pipelines). Ocarina of Time on Snapdragon 8 Gen 2 phones with 11 GiB (#443): a 75-88 MB file got through Kokiri Forest's farewell
// cutscene, a 183-254 MB one cost ~400 MiB more (driver and other anonymous memory) and lmkd killed the game at the same line. The cost of the cap is one colder run.
// 128 MiB was too loose: on an AYN Thor (11 GiB, Turnip T30) a 114-125 MB file and its 3,531-key prewarm list were read under it, and lmkd killed the game at the
// first area load three starts in a row (2026-11-20). 80 MiB sits at the size players measured getting through.
//   DM_VK_PCACHE_MAX_MB = <MiB>  the cap on any device; 0 = no cap
//   unset                        VKA_PCCAP_DEFAULT_MB on a device of 12 GB or less (MemTotal up to 12 GiB, the class of vka_texlimit.h), else no cap
// Free of Vulkan: dm/host/tests/t_android_pccap.c tests it
#ifndef VKA_PCCAP_H
#define VKA_PCCAP_H
#include <stdint.h>
#include <stddef.h>

#define VKA_PCCAP_DEFAULT_MB 80
#define VKA_PCCAP_CLASS (12ull * 1024 * 1024 * 1024)

// The cap in bytes (0 = none). mem_total: MemTotal in bytes (0 = not known: no default cap); env_mb: DM_VK_PCACHE_MAX_MB (< 0 = unset)
static inline uint64_t vka_pccap_bytes(uint64_t mem_total, int env_mb) {
    if (env_mb >= 0) return (uint64_t)env_mb << 20;
    return mem_total && mem_total <= VKA_PCCAP_CLASS ? (uint64_t)VKA_PCCAP_DEFAULT_MB << 20 : 0;
}
// Whether a cache file of n bytes is over the cap
static inline int vka_pccap_over(size_t n, uint64_t cap) { return cap && (uint64_t)n > cap; }
#endif
