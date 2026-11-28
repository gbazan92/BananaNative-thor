// NVN2 task and mesh draws through compute (dm/gfx/vk_android/vka_memu_spv.c), on the Mac: the hand-written fixtures in memu/ (the translator's task and mesh forms:
// triangles with a payload and the workgroup ID, points with a point size, a per-primitive location and the cull array, a task module, a pixel shader of a
// per-primitive input) converted (the task / mesh module to GLCompute, the vertex shader of each mesh layout, the pixel shader made flat), checked by structure and,
// when spirv-val is on the PATH, by validation (--target-env vulkan1.3). DM_VK_MEMU_LIB=<dmsh_vk.lib> converts and validates every task and mesh module of a real
// library and every pixel shader of per-primitive inputs, as the replay makes them (the specialization constants folded first, GL depth 0 and 1); with DM_VK_MEMU_OUT=<folder>
// each module (GL depth 0) is written there as <key>.in.spv (folded) and <key>.cs.spv / .vs.spv / .flat.spv, for a look with spirv-dis or an interpreter
#include "../../gfx/vk_android/vka_memu_spv.h"
#include "../../gfx/vk_android/vka_memu_abi.h"
#include "../../gfx/vk_android/vka_memu_order.h"
#include "../../gfx/vk_android/vka_spvpatch.h"
#include "../../gfx/vk_android/vka_shlib.h"
#include "memu/memu_fixtures.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static int g_val;
static int validate(const uint32_t *w, size_t n, const char *tag) {
    if (!g_val) return 1;
    char path[256]; snprintf(path, sizeof path, "/tmp/t_memu_%d.spv", (int)getpid());
    FILE *f = fopen(path, "wb"); if (!f) return 0; fwrite(w, 4, n, f); fclose(f);
    char cmd[400]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s", path);
    int r = system(cmd);
    if (r) { char keep[300]; snprintf(keep, sizeof keep, "/tmp/t_memu_fail_%s.spv", tag); rename(path, keep); printf("  spirv-val failed on %s (kept as %s)\n", tag, keep); }
    else remove(path);
    return r == 0;
}
static int count_op_in_fn(const uint32_t *w, size_t n, uint32_t fid, uint32_t op) {
    int k = 0, in = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        if (!(w[i] >> 16)) break;
        uint32_t c = w[i] & 0xffff;
        if (c == 54 && (w[i] >> 16) >= 3) in = (w[i + 2] == fid);
        else if (c == 56) in = 0;
        else if (in && c == op) k++;
    }
    return k;
}
static int count_op(const uint32_t *w, size_t n, uint32_t op) { int k = 0; for (size_t i = 5; i < n; i += w[i] >> 16) { if (!(w[i] >> 16)) break; k += (w[i] & 0xffff) == op; } return k; }
static int count_dec(const uint32_t *w, size_t n, uint32_t dec) { int k = 0; for (size_t i = 5; i < n; i += w[i] >> 16) { if (!(w[i] >> 16)) break; k += (w[i] & 0xffff) == 71 && (w[i] >> 16) >= 3 && w[i + 2] == dec; } return k; }
static int count_var(const uint32_t *w, size_t n, uint32_t sc) { int k = 0; for (size_t i = 5; i < n; i += w[i] >> 16) { if (!(w[i] >> 16)) break; k += (w[i] & 0xffff) == 59 && (w[i] >> 16) >= 4 && w[i + 3] == sc; } return k; }
static uint32_t model_of(const uint32_t *w, size_t n) { for (size_t i = 5; i < n; i += w[i] >> 16) { if (!(w[i] >> 16)) break; if ((w[i] & 0xffff) == 15) return w[i + 1]; } return ~0u; }

// A task or mesh module as the replay makes it (vka_shader.c memu_cs_words): its specialization constants folded (GL depth gl), then converted
static const char *g_out;
static void dump(const char *tag, const char *kind, const uint32_t *w, size_t n) {
    if (!g_out) return;
    char p[1024]; snprintf(p, sizeof p, "%s/%s.%s.spv", g_out, tag, kind);
    FILE *f = fopen(p, "wb"); if (f) { fwrite(w, 4, n, f); fclose(f); }
}
static int g_slds_mods, g_slds_shufs;
static int convert(const uint32_t *w, size_t nw, int gl, const char *tag, vka_memu_layout *L) {
    char err[256]; size_t fn = 0; uint32_t *fz = vka_spv_spec_freeze(w, nw, 0, (uint32_t)gl, &fn);
    const uint32_t *src = fz ? fz : w; size_t sn = fz ? fn : nw;
    if (!vka_memu_layout_of(src, sn, L, err, sizeof err)) { printf("  %s: layout refused: %s\n", tag, err); free(fz); return 0; }
    size_t on = 0; uint32_t *o = vka_memu_cs(src, sn, VKA_MEMU_KEEP_ALL, &on, err, sizeof err);
    int ok = o != NULL, out = g_out && !gl;
    if (out) dump(tag, "in", src, sn);
    if (o && out) dump(tag, "cs", o, on);
    CHECK(o, "%s: converted (%s)", tag, err);
    if (o) {
        CHECK(model_of(o, on) == 5, "%s: GLCompute", tag);
        CHECK(count_var(o, on, 3) == 0, "%s: no Output variable", tag);
        CHECK(count_var(o, on, 5402) == 0, "%s: no task payload variable", tag);
        CHECK(count_op(o, on, 5294) == 0 && count_op(o, on, 5295) == 0, "%s: no OpEmitMeshTasksEXT / OpSetMeshOutputsEXT", tag);
        CHECK(count_dec(o, on, 5271) == 0, "%s: no PerPrimitiveEXT", tag);
        ok = validate(o, on, tag); CHECK(ok, "%s: converted module valid", tag);
        int nsh = count_op(o, on, 345);
        size_t sln = 0; uint32_t add_b = 0; char serr[256] = "";
        uint32_t *sl = vka_memu_shuffle_lds(o, on, 32768, 64, &sln, &add_b, serr, sizeof serr);
        CHECK(!serr[0], "%s: shuffle_lds no error (%s)", tag, serr);
        if (sl) {
            if (!gl) { g_slds_mods++; g_slds_shufs += nsh; }
            CHECK(add_b >= 512, "%s: shuffle_lds added_bytes (%u)", tag, add_b);
            CHECK(count_op(sl, sln, 345) == 0, "%s: all shuffles rewritten (%d left)", tag, count_op(sl, sln, 345));
            char ts[200]; snprintf(ts, sizeof ts, "%s_slds", tag);
            int vok = validate(sl, sln, ts); CHECK(vok, "%s: shuffle_lds module valid", tag);
            if (!vok) ok = 0;
            if (out) dump(tag, "slds", sl, sln);
            free(sl);
        } else {
            CHECK(nsh == 0, "%s: had %d shuffles but shuffle_lds returned NULL", tag, nsh);
        }
        free(o);
    }
    if (ok && !L->task) {
        uint32_t *v = vka_memu_vs(L, &on, err, sizeof err);
        CHECK(v, "%s: vertex shader made (%s)", tag, err);
        if (v) { char t2[200]; snprintf(t2, sizeof t2, "%s_vs", tag); ok = validate(v, on, t2); CHECK(ok, "%s: vertex shader valid", tag); if (out) dump(tag, "vs", v, on); free(v); }
    }
    free(fz);
    return ok;
}

// A batch's entries matched to the draws replayed (vka_memu_order.h): a record met twice in one look-ahead (one command list called for the depth prepass, then for
// the colour pass, another program bound between) has an entry per meeting, taken in order; the old lookup (the record's first entry) gave the second meeting the first's
static void t_order(void) {
    static const char rec[4] = {0};   // three draw records: a, b, c
    const void *a = &rec[0], *b = &rec[1], *c = &rec[2];
    vka_memu_order o; vka_memu_order_reset(&o);
    // the look-ahead met a, b (the prepass), then a, b again (the colour pass), then c
    CHECK(vka_memu_order_add(&o, a) == 0 && vka_memu_order_add(&o, b) == 1 && vka_memu_order_add(&o, a) == 2 && vka_memu_order_add(&o, b) == 3 && vka_memu_order_add(&o, c) == 4, "entries in walk order");
    CHECK(vka_memu_order_find(&o, a) == 0 && vka_memu_order_find(&o, a) == 0, "find does not take");
    CHECK(vka_memu_order_take(&o, a) == 0 && vka_memu_order_take(&o, b) == 1, "prepass meetings: entries 0, 1");
    CHECK(vka_memu_order_find(&o, a) == 2, "after the prepass, record a still has an entry (the colour pass's)");
    CHECK(vka_memu_order_take(&o, a) == 2 && vka_memu_order_take(&o, b) == 3, "colour pass meetings: entries 2, 3, not the prepass's 0, 1");
    CHECK(vka_memu_order_take(&o, a) == -1 && o.next == 4 && vka_memu_order_find(&o, b) == -1, "a third meeting of a has no entry (the replay looks ahead again), the cursor unchanged");
    CHECK(vka_memu_order_take(&o, c) == 4 && o.next == 5, "c");
    // a draw the replay does not meet (a render condition skipped it) is passed over
    vka_memu_order_reset(&o); vka_memu_order_add(&o, a); vka_memu_order_add(&o, b); vka_memu_order_add(&o, c);
    CHECK(vka_memu_order_take(&o, b) == 1 && vka_memu_order_find(&o, a) == -1 && vka_memu_order_take(&o, c) == 2, "an entry not met is passed over");
    // past game barriers: entries 0, 1 before any, 2 after one, 3 and 4 after two. The replay took entry 0 and the first barrier inside the pass, then met the second
    // one and did not take it (it ended the pass): entries 3 and 4 go, 1 and 2 stay; a cut at no barrier taken leaves only those before the first
    {
        uint16_t bar[5] = {0, 0, 1, 2, 2};
        vka_memu_order_reset(&o); for (int i = 0; i < 5; i++) vka_memu_order_add(&o, i == 4 ? c : i & 1 ? b : a);
        CHECK(vka_memu_order_take(&o, a) == 0, "entry 0 taken");
        CHECK(vka_memu_order_cut(&o, bar, 1) == 2 && o.n == 3 && o.next == 1, "a barrier not taken after one taken: 2 entries dropped (n %d next %d)", o.n, o.next);
        CHECK(vka_memu_order_find(&o, c) == -1 && vka_memu_order_take(&o, b) == 1 && vka_memu_order_take(&o, a) == 2, "c's entry is gone, b and a's later meeting stay");
        CHECK(vka_memu_order_cut(&o, bar, 1) == 0 && o.n == 3, "nothing past it: no entry dropped");
        vka_memu_order_reset(&o); for (int i = 0; i < 5; i++) vka_memu_order_add(&o, a);
        CHECK(vka_memu_order_take(&o, a) == 0 && vka_memu_order_take(&o, a) == 1 && vka_memu_order_cut(&o, bar, 0) == 3 && o.n == 2 && o.next == 2, "the first barrier not taken: the entries before it stay");
    }
    // full
    vka_memu_order_reset(&o); for (int i = 0; i < VKA_MEMU_ORDER_MAX; i++) vka_memu_order_add(&o, a);
    CHECK(vka_memu_order_add(&o, b) == -1 && o.n == VKA_MEMU_ORDER_MAX, "a full batch takes no more");
}

// A generated vertex shader against a pixel shader (vka_memu_vs_feeds' parts): the locations each writes and reads. Every pixel shader input must be a vertex output
// (Vulkan; Qualcomm refuses the pipeline with -13), so the prewarm list drops a record of a pair that leaves one unwritten
static void t_feeds(void) {
    char err[256]; vka_memu_layout L; uint64_t in = 1;
    CHECK(vka_memu_fs_input_locs(MEMU_FS_PRIM, sizeof MEMU_FS_PRIM / 4, &in) && in == 0x3, "pixel shader inputs at locations 0 and 1 (%#llx)", (unsigned long long)in);
    CHECK(vka_memu_layout_of(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, &L, err, sizeof err) && vka_memu_vs_locs(&L) == 0x5, "triangle mesh writes 0 and 2");
    CHECK(in & ~vka_memu_vs_locs(&L), "triangle mesh leaves location 1 unwritten");
    CHECK(vka_memu_layout_of(MEMU_MESH_PTS, sizeof MEMU_MESH_PTS / 4, &L, err, sizeof err) && vka_memu_vs_locs(&L) == 0x2, "points mesh writes location 1 (per primitive)");
    CHECK(!vka_memu_fs_input_locs(MEMU_MESH_TRI, 3, &in), "not SPIR-V: cannot tell");
    CHECK(vka_memu_fs_input_locs(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, &in) && in == 0, "a mesh module has no user inputs");
}

// Unit test for vka_memu_shuffle_lds: a minimal GLCompute SPIR-V 1.4 module with 4 shuffles in one block (same canonical value pre-barrier + post-barrier,
// plus one of a second uint value) -> 2 stores/barriers + 1 trailing barrier = 3 barriers total (not 4 or 5), 0 shuffles left, valid under spirv-val --target-env vulkan1.3
static void t_shuffle_lds(void) {
    static const uint32_t spv[] = {
        // Header: SPIR-V 1.4, bound 24
        0x07230203, 0x00010400, 0, 24, 0,
        // OpCapability Shader, GroupNonUniform, GroupNonUniformShuffle
        2u << 16 | 17, 1,
        2u << 16 | 17, 61,
        2u << 16 | 17, 65,
        // OpMemoryModel Logical GLSL450
        3u << 16 | 14, 0, 1,
        // OpEntryPoint GLCompute %1 "main" %2
        6u << 16 | 15, 5, 1, 0x6e69616du, 0, 2,
        // OpExecutionMode %1 LocalSize 32 1 1
        6u << 16 | 16, 1, 17, 32, 1, 1,
        // OpDecorate %2 BuiltIn SubgroupLocalInvocationId (41)
        4u << 16 | 71, 2, 11, 41,
        // Types & constants
        2u << 16 | 19, 3,             // %3 = void
        3u << 16 | 33, 4, 3,          // %4 = fn () -> void
        4u << 16 | 21, 5, 32, 0,      // %5 = u32
        3u << 16 | 22, 6, 32,         // %6 = f32
        4u << 16 | 32, 7, 1, 5,       // %7 = ptr Input u32
        4u << 16 | 43, 5, 8, 3,       // %8 = u32(3) ScopeSubgroup
        4u << 16 | 43, 5, 9, 0,       // %9 = u32(0)
        4u << 16 | 43, 5, 10, 1,      // %10 = u32(1)
        4u << 16 | 43, 5, 11, 7,      // %11 = u32(7)
        // Global variable: %2 = SubgroupLocalInvocationId
        4u << 16 | 59, 7, 2, 1,
        // Function %1
        5u << 16 | 54, 3, 1, 0, 4,
        2u << 16 | 248, 12,
        4u << 16 | 61, 5, 13, 2,          // %13 = Load u32 %2 (lane)
        5u << 16 | 128, 5, 14, 13, 11,    // %14 = IAdd %13 + 7 (val A)
        6u << 16 | 345, 5, 15, 8, 14, 9,  // %15 = Shuffle %14, lane 0 (stores row 0 + barrier)
        4u << 16 | 124, 6, 16, 14,        // %16 = Bitcast f32 %14 (same canonical value A!)
        6u << 16 | 345, 6, 17, 8, 16, 10, // %17 = Shuffle %16, lane 1 (reuses row 0! no store/barrier)
        4u << 16 | 124, 5, 18, 17,        // %18 = Bitcast u32 %17
        5u << 16 | 128, 5, 19, 15, 18,    // %19 = IAdd %15 + %18 (val B, barriers row 0)
        6u << 16 | 345, 6, 20, 8, 16, 9,  // %20 = Shuffle %16, lane 0 (post-barrier row 0 reuse! 0 barriers)
        4u << 16 | 124, 5, 21, 20,        // %21 = Bitcast u32 %20
        5u << 16 | 128, 5, 22, 19, 21,    // %22 = IAdd %19 + %21 (no pdep flush!)
        6u << 16 | 345, 5, 23, 8, 22, 9,  // %23 = Shuffle %22, lane 0 (stores row 1 + barrier)
        1u << 16 | 253,                   // OpReturn (emits trailing barrier)
        1u << 16 | 56,                    // OpFunctionEnd
    };
    char err[256] = ""; size_t on = 0; uint32_t add_b = 0;
    CHECK(validate(spv, sizeof spv / 4, "shuf_in"), "synthetic shuffle fixture valid");
    uint32_t *o = vka_memu_shuffle_lds(spv, sizeof spv / 4, 32768, 0, &on, &add_b, err, sizeof err);
    CHECK(o && !err[0], "shuffle_lds rewrote synthetic module (%s)", err);
    if (o) {
        CHECK(add_b == 2048, "32 threads, sg_min=0 -> 4 rows x 512 B = 2048 B workgroup scratch (got %u)", add_b);
        CHECK(count_op(o, on, 345) == 0, "0 OpGroupNonUniformShuffle remaining (got %d)", count_op(o, on, 345));
        CHECK(count_op(o, on, 224) == 3, "3 barriers (row0 store + row1 store + trailing; pre/post-barrier reuses row0), got %d", count_op(o, on, 224));
        CHECK(validate(o, on, "shuf_out"), "rewritten synthetic shuffle module valid");
        free(o);
    }
    // Single-subgroup path (sg_min=64 on 32x1x1): 4 rows x 128 B = 512 B, no BISubgroupId(40)/BISubgroupSize(36) added
    uint32_t *osg = vka_memu_shuffle_lds(spv, sizeof spv / 4, 32768, 64, &on, &add_b, err, sizeof err);
    CHECK(osg && !err[0], "shuffle_lds sg_min=64 rewrote synthetic module (%s)", err);
    if (osg) {
        CHECK(add_b == 512, "32 threads, sg_min=64 -> 4 rows x 128 B = 512 B (got %u)", add_b);
        int has_sgid = 0, has_sgsz = 0;
        for (size_t i = 5; i < on; i += osg[i] >> 16) {
            if (!(osg[i] >> 16)) break;
            if ((osg[i] & 0xffff) == 71 && (osg[i] >> 16) >= 4 && osg[i + 2] == 11) {
                has_sgid |= osg[i + 3] == 40; has_sgsz |= osg[i + 3] == 36;
            }
        }
        CHECK(!has_sgid && !has_sgsz, "single-subgroup omits SubgroupId/SubgroupSize");
        CHECK(validate(osg, on, "shuf_sg64"), "single-subgroup shuffle_lds valid");
        free(osg);
    }
    // Budget too small: returns NULL with empty err
    uint32_t *ob = vka_memu_shuffle_lds(spv, sizeof spv / 4, 200, 0, &on, &add_b, err, sizeof err);
    CHECK(!ob && !err[0] && add_b == 0, "over shared_max budget returns NULL cleanly");

    // Leaf shuffle helper inlining + multi-row batching: 2 calls to a helper doing OpBitcast + Shuffle + OpSelect(%25 ? shuf : val) + OpBitcast -> 1 batched barrier + 1 trailing = 2 barriers (not 4)
    static const uint32_t hspv[] = {
        0x07230203, 0x00010400, 0, 32, 0,
        2u << 16 | 17, 1, 2u << 16 | 17, 61, 2u << 16 | 17, 65,
        3u << 16 | 14, 0, 1,
        6u << 16 | 15, 5, 1, 0x6e69616du, 0, 2,
        6u << 16 | 16, 1, 17, 32, 1, 1,
        4u << 16 | 71, 2, 11, 41,
        2u << 16 | 19, 3,                         // %3 = void
        3u << 16 | 33, 4, 3,                      // %4 = fn()->void
        4u << 16 | 21, 5, 32, 0,                  // %5 = u32
        3u << 16 | 22, 6, 32,                     // %6 = f32
        2u << 16 | 20, 7,                         // %7 = bool
        5u << 16 | 33, 8, 5, 5, 5,                // %8 = fn(u32, u32)->u32
        4u << 16 | 32, 9, 1, 5,                   // %9 = ptr Input u32
        4u << 16 | 43, 5, 10, 3,                  // %10 = u32(3)
        4u << 16 | 43, 5, 11, 1,                  // %11 = u32(1)
        4u << 16 | 43, 5, 12, 7,                  // %12 = u32(7)
        3u << 16 | 41, 7, 13,                     // %13 = true
        4u << 16 | 59, 9, 2, 1,                   // %2 = SubgroupLocalInvocationId
        // Helper %14(u32 %15, u32 %16) -> u32
        5u << 16 | 54, 5, 14, 0, 8,
        3u << 16 | 55, 5, 15,
        3u << 16 | 55, 5, 16,
        2u << 16 | 248, 17,
        4u << 16 | 124, 6, 18, 15,                // Bitcast f32 %15
        6u << 16 | 345, 6, 19, 10, 18, 16,        // Shuffle -> %19
        4u << 16 | 124, 5, 20, 19,                // Bitcast u32 -> %20
        6u << 16 | 169, 5, 21, 13, 20, 15,        // Select(true, %20, %15) -> %21
        4u << 16 | 83, 5, 22, 21,                 // CopyObject -> %22
        2u << 16 | 254, 22,
        1u << 16 | 56,
        // main %1
        5u << 16 | 54, 3, 1, 0, 4,
        2u << 16 | 248, 23,
        4u << 16 | 61, 5, 24, 2,                  // Load lane -> %24
        5u << 16 | 128, 5, 25, 24, 11,            // IAdd %24+1 -> %25 (val A)
        5u << 16 | 128, 5, 26, 24, 12,            // IAdd %24+7 -> %26 (val B)
        6u << 16 | 57, 5, 27, 14, 25, 11,         // Call %14(A, 1) -> %27
        6u << 16 | 57, 5, 28, 14, 26, 11,         // Call %14(B, 1) -> %28 (independent!)
        5u << 16 | 128, 5, 29, 27, 28,            // IAdd %27 + %28 (uses both!)
        1u << 16 | 253,
        1u << 16 | 56,
    };
    CHECK(validate(hspv, sizeof hspv / 4, "hshuf_in"), "helper shuffle fixture valid");
    uint32_t *oh = vka_memu_shuffle_lds(hspv, sizeof hspv / 4, 32768, 64, &on, &add_b, err, sizeof err);
    CHECK(oh && !err[0], "shuffle_lds inlined & batched helper fixture (%s)", err);
    if (oh) {
        CHECK(count_op(oh, on, 57) == 0, "both calls to leaf helper inlined (0 calls left, got %d)", count_op(oh, on, 57));
        CHECK(count_op(oh, on, 345) == 0, "0 shuffles left in inlined module (%d)", count_op(oh, on, 345));
        CHECK(count_op_in_fn(oh, on, 1, 224) == 2, "2 batched independent calls -> 1 shared barrier + 1 trailing = 2 barriers in main (got %d)", count_op_in_fn(oh, on, 1, 224));
        CHECK(validate(oh, on, "hshuf_out"), "inlined batched shuffle module valid");
        free(oh);
    }

    // Selective DecNoContraction: mesh shader with one OpFMul feeding BIPosition and one OpFAdd feeding Location 0 -> only BIPosition OpFMul gets DecNoContraction
    static const uint32_t mspv[] = {
        0x07230203, 0x00010400, 0, 38, 0,
        2u << 16 | 17, 1, 2u << 16 | 17, 5283,
        6u << 16 | 10, 0x5f565053u, 0x5f545845u, 0x6873656du, 0x6168735fu, 0x00726564u,
        3u << 16 | 14, 0, 1,
        8u << 16 | 15, 5365, 1, 0x6e69616du, 0, 2, 3, 4,
        6u << 16 | 16, 1, 17, 32, 1, 1,
        4u << 16 | 16, 1, 26, 3,
        4u << 16 | 16, 1, 5270, 1,
        3u << 16 | 16, 1, 5298,
        3u << 16 | 71, 6, 2,                          // DecBlock %6 (struct { vec4 pos })
        5u << 16 | 72, 6, 0, 11, 0,                   // MemberDecorate %6.0 BuiltIn Position
        4u << 16 | 71, 3, 30, 0,                      // Location 0 %3
        4u << 16 | 71, 4, 11, 5296,                   // BuiltIn PrimitiveTriangleIndices %4
        2u << 16 | 19, 5,                             // %5 = void
        3u << 16 | 33, 7, 5,                          // %7 = fn()->void
        4u << 16 | 21, 8, 32, 0,                      // %8 = u32
        3u << 16 | 22, 9, 32,                         // %9 = f32
        4u << 16 | 23, 10, 9, 4,                      // %10 = vec4 f32
        4u << 16 | 23, 11, 8, 3,                      // %11 = uvec3
        4u << 16 | 43, 8, 12, 0,                      // %12 = u32(0)
        4u << 16 | 43, 8, 13, 1,                      // %13 = u32(1)
        4u << 16 | 43, 8, 14, 2,                      // %14 = u32(2)
        4u << 16 | 43, 8, 15, 3,                      // %15 = u32(3)
        4u << 16 | 43, 9, 16, 0x40000000u,            // %16 = f32(2.0)
        4u << 16 | 43, 9, 17, 0x40400000u,            // %17 = f32(3.0)
        3u << 16 | 30, 6, 10,                         // %6 = struct { vec4 }
        4u << 16 | 28, 18, 6, 15,                     // %18 = struct[3]
        4u << 16 | 28, 19, 10, 15,                    // %19 = vec4[3]
        4u << 16 | 28, 20, 11, 13,                    // %20 = uvec3[1]
        4u << 16 | 32, 21, 3, 18,                     // ptr Output struct[3]
        4u << 16 | 32, 22, 3, 19,                     // ptr Output vec4[3]
        4u << 16 | 32, 23, 3, 20,                     // ptr Output uvec3[1]
        4u << 16 | 32, 24, 3, 10,                     // ptr Output vec4
        4u << 16 | 32, 25, 3, 11,                     // ptr Output uvec3
        4u << 16 | 59, 21, 2, 3,                      // %2 = pos blocks
        4u << 16 | 59, 22, 3, 3,                      // %3 = loc 0 colors
        4u << 16 | 59, 23, 4, 3,                      // %4 = indices
        5u << 16 | 54, 5, 1, 0, 7,
        2u << 16 | 248, 26,
        3u << 16 | 5295, 15, 13,                      // SetMeshOutputsEXT(3, 1)
        5u << 16 | 133, 9, 27, 16, 17,                // %27 = FMul (pos path!)
        7u << 16 | 80, 10, 28, 27, 16, 16, 16,        // %28 = vec4(%27, ...)
        5u << 16 | 129, 9, 29, 16, 17,                // %29 = FAdd (color-only path!)
        7u << 16 | 80, 10, 30, 29, 17, 17, 17,        // %30 = vec4(%29, ...)
        6u << 16 | 65, 24, 31, 2, 12, 12,             // pos[0].pos ptr
        3u << 16 | 62, 31, 28,
        5u << 16 | 65, 24, 32, 3, 12,                 // loc0[0] ptr
        3u << 16 | 62, 32, 30,
        6u << 16 | 80, 11, 33, 12, 13, 14,            // uvec3(0,1,2)
        5u << 16 | 65, 25, 34, 4, 12,
        3u << 16 | 62, 34, 33,
        1u << 16 | 253,
        1u << 16 | 56,
    };
    CHECK(validate(mspv, sizeof mspv / 4, "sel_nocontr_in"), "selective NoContraction mesh input valid");
    uint32_t *mc = vka_memu_cs(mspv, sizeof mspv / 4, VKA_MEMU_KEEP_ALL, &on, err, sizeof err);
    CHECK(mc && !err[0], "selective NoContraction mesh converts (%s)", err);
    if (mc) {
        int ndec = count_dec(mc, on, 42);
        CHECK(ndec == 1, "only the BIPosition FMul gets DecNoContraction (got %d, color FAdd excluded)", ndec);
        CHECK(validate(mc, on, "sel_nocontr"), "selective NoContraction mesh valid");
        free(mc);
    }
}

int main(void) {
    g_val = system("spirv-val --version >/dev/null 2>&1") == 0;
    t_order();
    t_feeds();
    t_shuffle_lds();
    char err[256]; vka_memu_layout L; size_t on;
    // The layouts
    CHECK(vka_memu_layout_of(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, &L, err, sizeof err), "triangle mesh layout (%s)", err);
    CHECK(!L.task && L.max_v == 64 && L.max_p == 126 && !L.points && L.nvloc == 2 && L.vloc[0] == 0 && L.vloc[1] == 2 && !L.nploc && L.vw == 12 && L.indexed && L.payload_words == 8 && L.threads == 32,
          "triangle mesh: 64 / 126, locations 0 and 2, 12 words a vertex, indexed, 8 payload words (v %u p %u n %d vw %u idx %d pl %u)", L.max_v, L.max_p, L.nvloc, L.vw, L.indexed, L.payload_words);
    uint32_t rec[32] = {0}; vka_memu_rec_mesh(&L, rec);
    CHECK(rec[VKA_MEMU_R_VSTRIDE] == 64 * 12 && rec[VKA_MEMU_R_PSTRIDE] == 126 * 3 && rec[VKA_MEMU_R_DRAWV] == 378 && (rec[VKA_MEMU_R_FLAGS] & VKA_MEMU_F_INDEXED), "indexed record words");
    CHECK(vka_memu_layout_of(MEMU_MESH_PTS, sizeof MEMU_MESH_PTS / 4, &L, err, sizeof err), "points mesh layout (%s)", err);
    CHECK(L.points && L.point_size && L.cull && L.nploc == 1 && L.ploc[0] == 1 && !L.nvloc && L.vw == 5 && L.pw == 6 && !L.indexed && !L.payload_words,
          "points mesh: point size, cull, per-primitive location 1, 5 words a vertex, 6 a point, expanded (vw %u pw %u)", L.vw, L.pw);
    memset(rec, 0, sizeof rec); vka_memu_rec_mesh(&L, rec);
    CHECK(rec[VKA_MEMU_R_VSTRIDE] == 32 * 5 + 32 * 6 && rec[VKA_MEMU_R_VSTRIDE] == rec[VKA_MEMU_R_PSTRIDE] && rec[VKA_MEMU_R_DRAWV] == 32 && (rec[VKA_MEMU_R_FLAGS] & VKA_MEMU_F_INTERLEAVED), "interleaved record words");
    CHECK(vka_memu_layout_of(MEMU_TASK, sizeof MEMU_TASK / 4, &L, err, sizeof err) && L.task && L.payload_words == 8, "task layout (%s)", err);
    CHECK(!vka_memu_layout_of(MEMU_FS_PRIM, sizeof MEMU_FS_PRIM / 4, &L, err, sizeof err), "a pixel shader is no task or mesh module");
    // The conversions
    convert(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, 0, "mesh_tri", &L);
    convert(MEMU_MESH_PTS, sizeof MEMU_MESH_PTS / 4, 0, "mesh_pts", &L);
    convert(MEMU_TASK, sizeof MEMU_TASK / 4, 0, "task", &L);
    {   // the converted triangle mesh stores every word of its outputs into the arena: 4 (position) + 1 (z again) + 4 (location 0) + 1 (location 2's component) + 3 (indices)
        size_t n; uint32_t *o = vka_memu_cs(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, VKA_MEMU_KEEP_ALL, &n, err, sizeof err);
        CHECK(o && count_op(o, n, 62) >= 13, "13 word stores into the arena at least (%d stores)", o ? count_op(o, n, 62) : -1);
        int bind = 0; for (size_t i = 5; o && i < n; i += o[i] >> 16) if ((o[i] & 0xffff) == 71 && o[i + 2] == 33 && (o[i + 3] == VKA_MEMU_ARENA_BINDING || o[i + 3] == VKA_MEMU_REC_BINDING)) bind++;
        CHECK(bind == 2, "the arena and the records bound at VKA_MEMU_ARENA_BINDING / _REC_BINDING");
        // position invariance: each floating-point result NoContraction, once (the fixture's OpFMul, and its OpFAdd that already was)
        CHECK(o && count_dec(o, n, 42) == 2, "the OpFMul and the OpFAdd NoContraction, each once (%d)", o ? count_dec(o, n, 42) : -1);
        free(o);
    }
    {   // trimmed to the locations the paired pixel shader reads: location 0 kept, location 2 (one component) left out; none kept: both left out, position and indices stay
        size_t na = 0, n0 = 0, nn = 0;
        uint32_t *all = vka_memu_cs(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, VKA_MEMU_KEEP_ALL, &na, err, sizeof err);
        uint32_t *k0 = vka_memu_cs(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, 1ull << 0, &n0, err, sizeof err);
        uint32_t *kn = vka_memu_cs(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, 0, &nn, err, sizeof err);
        int sa = all ? count_op(all, na, 62) : -1, s0 = k0 ? count_op(k0, n0, 62) : -1, sn = kn ? count_op(kn, nn, 62) : -1;
        CHECK(all && k0 && kn && s0 == sa - 1 && sn == sa - 5, "keep {0}: one store fewer (location 2's component); keep {}: five fewer (%d, %d, %d)", sa, s0, sn);
        CHECK(k0 && validate(k0, n0, "mesh_tri_keep0"), "the trimmed module (keep {0}) is valid");
        CHECK(kn && validate(kn, nn, "mesh_tri_keepnone"), "the trimmed module (keep {}) is valid");
        uint32_t *same = vka_memu_cs(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, 0x5, &n0, err, sizeof err);
        CHECK(same && count_op(same, n0, 62) == sa, "keep {0, 2}: every store stays (%d)", same ? count_op(same, n0, 62) : -1);
        free(all); free(k0); free(kn); free(same);
    }
    {   // the pixel shader made flat
        uint32_t *o = vka_memu_fs_flat(MEMU_FS_PRIM, sizeof MEMU_FS_PRIM / 4, &on, err, sizeof err);
        CHECK(o && count_dec(o, on, 5271) == 0 && count_dec(o, on, 14) == 1 && count_op(o, on, 10) == 0, "per-primitive input made flat, the extension dropped (%s)", err);
        if (o) CHECK(validate(o, on, "fs_flat"), "flat pixel shader valid");
        free(o);
        o = vka_memu_fs_flat(MEMU_MESH_TRI, sizeof MEMU_MESH_TRI / 4, &on, err, sizeof err);
        CHECK(!o && !err[0], "a module without per-primitive inputs: nothing to do");
    }
    // A real library (DM_VK_MEMU_LIB)
    const char *lp = getenv("DM_VK_MEMU_LIB"); g_out = getenv("DM_VK_MEMU_OUT");
    if (lp) {
        vka_shlib S; CHECK(vka_shlib_open(&S, lp, NULL, NULL, NULL, NULL, err, sizeof err), "%s: %s", lp, err);
        int nt = 0, nm = 0, nf = 0, bad = 0, refused = 0, nidx = 0, npts = 0, nprim = 0;
        for (uint32_t i = 0; S.h && i < S.h->entry_count; i++) {
            const dmsh_vk_entry *e = &S.ent[i];
            int ts = e->stage == DMSH_VK_STAGE_TS, ms = e->stage == DMSH_VK_STAGE_MS, fs = e->stage == DMSH_VK_STAGE_FS && (e->flags & DMSH_VK_F_MESH_PRIM);
            if (!ts && !ms && !fs) continue;
            const dmsh_vk_module *m = vka_shlib_module(&S, e, DMSH_VK_MOD_BASE); if (!m) continue;
            size_t nb; uint32_t *w = vka_shlib_spirv(&S, m, &nb, err, sizeof err); if (!w) { bad++; continue; }
            char tag[64]; snprintf(tag, sizeof tag, "%s_%016llx", ts ? "ts" : ms ? "ms" : "fs", (unsigned long long)e->key);
            if (fs) { nf++; uint32_t *o = vka_memu_fs_flat(w, nb / 4, &on, err, sizeof err); if (!o || !validate(o, on, tag)) { bad++; if (!o) printf("  %s: %s\n", tag, err); } if (o) { dump(tag, "in", w, nb / 4); dump(tag, "flat", o, on); } free(o); }
            else {
                for (int gl = 0; gl < 2; gl++) {
                    if (gl && !(e->flags & DMSH_VK_F_GL_DEPTH)) break;
                    char t2[80]; snprintf(t2, sizeof t2, "%s_gl%d", tag, gl);
                    vka_memu_layout L2; char e2[256];
                    if (!vka_memu_layout_of(w, nb / 4, &L2, e2, sizeof e2)) { refused++; if (refused <= 8) printf("  %s refused: %s\n", tag, e2); break; }
                    if (!gl) { if (ts) nt++; else { nm++; nidx += L2.indexed; npts += L2.points; nprim += L2.nploc > 0; } }
                    if (!convert(w, nb / 4, gl, gl ? t2 : tag, &L2)) bad++;
                }
            }
            free(w);
        }
        printf("t_android_memu: %s: %d task and %d mesh modules converted (%d indexed, %d points, %d with per-primitive values), %d pixel shaders made flat; %d shuffle_lds (%d shuffles); %d refused, %d failed\n",
               lp, nt, nm, nidx, npts, nprim, nf, g_slds_mods, g_slds_shufs, refused, bad);
        CHECK(!bad, "every module of the library converts and validates");
        vka_shlib_close(&S);
    }
    printf("t_android_memu: %s%s\n", g_fail ? "FAILED" : "ok", g_val ? "" : " (no spirv-val: structure only)");
    return g_fail ? 1 : 0;
}
