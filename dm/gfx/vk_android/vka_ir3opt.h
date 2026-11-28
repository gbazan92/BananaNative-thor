// Turnip's ir3 compiler options, set by the host in the environment before the process's first Vulkan device (vka_dev.c, vka_readiness.c; t_android_ir3opt).
// nopreamble: ir3 hoists a shader's uniform work (its uniform buffer loads, the texture handles' unpacking, descriptor prefetches) into a preamble that one wave runs
// once a draw before the others. The translated shaders' preambles are long (Ocarina of Time's pixel shaders: 250-680 instructions; 1e4d2630d24846d0: 422, with 42
// uniform loads and 29 texture prefetches) and its draws small (Kokiri Forest: about 4,600 a frame, 1e4d2630's of about 300 pixels), so the preamble's latency is
// paid once a draw where a large draw would spread it over thousands of invocations. Without it, on an Adreno 740 with Turnip Gen8 V39 in the same view (4,630
// draws): GPU 55.0 -> 51.9 ms a frame, passes 36.2 -> 32.8, 17.5 -> 18.5 fps (docs/reference/rendering.md "A shader preamble paid once a draw on Turnip").
// Mesa reads IR3_SHADER_DEBUG when a device's compiler is made (the logical device), once a process, and adds it to every shader's hash, so a pipeline cache or the
// pipeline store compiled with the preamble is not taken for one without it. Keyed on the driver ID Turnip reports (MESA_TURNIP, 18), never on its name.
// Off by default (DM_VK_IR3_NOPREAMBLE=1 turns it on): with the pipeline store warm from a session with preambles, every start compiled the frame's pipelines
// again and the player saw objects come in with stalls, the second start too: the store counted Turnip's partial cache hits as taken and never put them
// (docs/reference/shaders.md "Pipelines compiled again at every start while the store counted them as read", fixed since; the switch not measured on again)
#ifndef VKA_IR3OPT_H
#define VKA_IR3OPT_H
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VKIR3_TURNIP 18   // VK_DRIVER_ID_MESA_TURNIP

static inline int vkir3_has_flag(const char *v, const char *flag) {   // flag among v's comma- or space-separated flags, whole
    size_t fl = strlen(flag);
    for (const char *p = v; p && *p;) {
        while (*p == ',' || *p == ' ') p++;
        size_t l = strcspn(p, ", ");
        if (l == fl && !strncmp(p, flag, fl)) return 1;
        p += l;
    }
    return 0;
}
// The IR3_SHADER_DEBUG value to set into out (1), or 0 to leave the environment as it is. driver_id: VkPhysicalDeviceDriverProperties.driverID; cur: IR3_SHADER_DEBUG
// now (NULL: unset; the player's flags are kept); sw: DM_VK_IR3_NOPREAMBLE (NULL or 0: the driver's preambles, the default; 1: nopreamble)
static inline int vkir3_debug(int driver_id, const char *cur, const char *sw, char *out, size_t n) {
    if (driver_id != VKIR3_TURNIP || !sw || !atoi(sw) || !out || !n) return 0;
    if (cur && vkir3_has_flag(cur, "nopreamble")) return 0;
    int w = cur && *cur ? snprintf(out, n, "%s,nopreamble", cur) : snprintf(out, n, "nopreamble");
    if (w < 0 || (size_t)w >= n) { out[0] = 0; return 0; }
    return 1;
}
#endif
