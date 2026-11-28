// SPDX-FileCopyrightText: Copyright 2026 Hokkaido contributors (the compute mesh emulation: pavelgajdo/Hokkaido #569, emit_spirv_mesh.cpp EmitMeshEmulationVertex)
// SPDX-FileCopyrightText: Copyright 2026 Banana Native (this port)
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NVN2 task and mesh programs drawn through compute (docs/reference/rendering.md "Mesh draws through compute"). Hokkaido (a yuzu / Eden derived Switch 2 emulator,
// GPL-3.0-or-later) emits a mesh program as a compute shader from its IR when the device has no VK_EXT_mesh_shader: the program's output goes to a storage buffer, one
// block per workgroup, and a generated vertex shader pulls it as a triangle list; a task program runs as compute and writes its payload, and each mesh workgroup finds its
// task by a binary search of the tasks' first workgroups. This file ports that idea to this host, which has no IR at run time: it rewrites the library's own TaskEXT /
// MeshEXT modules (the translator's SpirvMeshEntry.cs form) into GLCompute modules at pipeline time, so every existing library plays as it is. The differences:
//   - the outputs are not copied from a stage buffer at the end: every store into an output (the translator's copy-out, or its direct plane stores) becomes stores of
//     its words into the arena at the vertex's or primitive's place, so the converted module uses no more workgroup memory than the mesh module did (Ocarina of Time's
//     mesh programs output up to 160 vertices of 15 vec4s, 38 KB: more than a compute workgroup has);
//   - triangles without per-primitive values are drawn indexed (the indices the arena's vertex numbers), so a vertex is shaded once rather than once per corner;
//     per-primitive values (flat inputs of the pixel shader) and points are drawn expanded, each corner its own vertex with its primitive's values;
//   - points (OutputPoints, CullPrimitiveEXT) and per-primitive outputs are taken; unwritten primitives are the translator's degenerate (0, 0, 0) triangles or culled points;
//   - a mesh workgroup's own index is its index among its task's (WorkgroupId), and without a task the draw's first workgroup is applied (it was not with VK_EXT_mesh_shader).
// GPL-3.0-or-later: see vka_memu_abi.h.
#include "vka_memu_spv.h"
#include "vka_memu_abi.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    OpNop = 0, OpUndef = 1, OpSource = 3, OpName = 5, OpMemberName = 6, OpString = 7, OpLine = 8, OpExtension = 10, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14,
    OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24,
    OpTypeArray = 28, OpTypeRuntimeArray = 29, OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33, OpConstantTrue = 41, OpConstantFalse = 42, OpConstant = 43,
    OpFunction = 54, OpFunctionParameter = 55, OpFunctionEnd = 56, OpFunctionCall = 57, OpVariable = 59, OpLoad = 61, OpStore = 62, OpCopyMemory = 63, OpCopyMemorySized = 64,
    OpAccessChain = 65, OpInBoundsAccessChain = 66, OpPtrAccessChain = 67, OpInBoundsPtrAccessChain = 68, OpDecorate = 71, OpMemberDecorate = 72,
    OpVectorExtractDynamic = 77, OpVectorInsertDynamic = 78, OpVectorShuffle = 79, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpCompositeInsert = 82,
    OpCopyObject = 83, OpTranspose = 84, OpSampledImage = 86, OpImageWrite = 99, OpImage = 100, OpBitcast = 124, OpIAdd = 128, OpISub = 130, OpIMul = 132, OpUDiv = 134,
    OpUMod = 137, OpLogicalAnd = 167, OpSelect = 169, OpIEqual = 170, OpINotEqual = 171, OpULessThan = 176, OpULessThanEqual = 178, OpShiftRightLogical = 194,
    OpBitwiseAnd = 199, OpControlBarrier = 224, OpMemoryBarrier = 225, OpAtomicLoad = 227, OpAtomicStore = 228, OpAtomicXor = 240, OpPhi = 245, OpLoopMerge = 246,
    OpSelectionMerge = 247, OpLabel = 248, OpBranch = 249, OpBranchConditional = 250, OpSwitch = 251, OpKill = 252, OpReturn = 253, OpReturnValue = 254, OpUnreachable = 255,
    OpNoLine = 317, OpModuleProcessed = 330, OpExecutionModeId = 331, OpDecorateId = 332, OpGroupNonUniformShuffle = 345,
    OpTerminateInvocation = 4416, OpEmitMeshTasksEXT = 5294, OpSetMeshOutputsEXT = 5295, OpDemoteToHelperInvocation = 5380, OpDecorateString = 5632, OpMemberDecorateString = 5633,
};
enum { SCUniformConstant = 0, SCInput = 1, SCOutput = 3, SCWorkgroup = 4, SCPrivate = 6, SCFunction = 7, SCPushConstant = 9, SCStorageBuffer = 12, SCTaskPayload = 5402 };
enum { DecBlock = 2, DecArrayStride = 6, DecBuiltIn = 11, DecFlat = 14, DecInvariant = 18, DecNonWritable = 24, DecLocation = 30, DecBinding = 33, DecDescriptorSet = 34,
       DecOffset = 35, DecNoContraction = 42, DecPerPrimitive = 5271 };
// Floating-point arithmetic whose result NoContraction may decorate: OpFNegate, OpFAdd, OpFSub, OpFMul, OpFDiv, OpFRem, OpFMod, the vector and matrix products, OpDot
static int fp_arith(uint32_t op) { return op == 127 || op == 129 || op == 131 || op == 133 || op == 136 || op == 140 || op == 141 || (op >= 142 && op <= 148); }
enum { BIPosition = 0, BIPointSize = 1, BIClipDistance = 3, BICullDistance = 4, BINumWorkgroups = 24, BIWorkgroupId = 26, BILocalInvocationIndex = 29,
       BISubgroupSize = 36, BISubgroupId = 40, BISubgroupLocalInvocationId = 41, BIVertexIndex = 42,
       BIPrimitivePointIndices = 5294, BIPrimitiveLineIndices = 5295, BIPrimitiveTriangleIndices = 5296, BICullPrimitive = 5299 };
enum { EMVertex = 0, EMFragment = 4, EMGLCompute = 5, EMTask = 5364, EMMesh = 5365 };
enum { XMOutputVertices = 26, XMOutputPoints = 27, XMLocalSize = 17, XMOutputLines = 5269, XMOutputPrimitives = 5270, XMOutputTriangles = 5298 };
enum { CapShader = 1, CapGroupNonUniform = 61, CapMeshShading = 5283 };

#define FAIL(...) do { snprintf(err, errn, __VA_ARGS__); goto fail; } while (0)

// ---------- Words out ----------
typedef struct { uint32_t *w; size_t n, cap; int oom; } sb_t;
static void sb_put(sb_t *b, uint32_t x) {
    if (b->oom) return;
    if (b->n == b->cap) { size_t c = b->cap ? 2 * b->cap : 1024; uint32_t *p = realloc(b->w, c * 4); if (!p) { b->oom = 1; return; } b->w = p; b->cap = c; }
    b->w[b->n++] = x;
}
static void sb_raw(sb_t *b, const uint32_t *x, size_t n) { for (size_t i = 0; i < n; i++) sb_put(b, x[i]); }
static void sb_ins(sb_t *b, uint32_t op, const uint32_t *a, uint32_t na) { sb_put(b, (na + 1) << 16 | op); sb_raw(b, a, na); }
#define INS(b, op, ...) do { const uint32_t a_[] = {__VA_ARGS__}; sb_ins((b), (op), a_, (uint32_t)(sizeof a_ / sizeof a_[0])); } while (0)
static void sb_str_ins(sb_t *b, uint32_t op, const uint32_t *pre, uint32_t npre, const char *s, const uint32_t *post, uint32_t npost) {   // an instruction with a string operand
    uint32_t sw = (uint32_t)(strlen(s) / 4 + 1);
    sb_put(b, (1 + npre + sw + npost) << 16 | op); sb_raw(b, pre, npre);
    uint32_t t[64] = {0}; memcpy(t, s, strlen(s) < 255 ? strlen(s) : 255); sb_raw(b, t, sw); sb_raw(b, post, npost);
}

// ---------- The module read ----------
typedef struct {
    const uint32_t *w; size_t n; uint32_t bound;
    size_t *def;              // per id: the word index of the instruction that declares it before the first function (0: none there)
    uint32_t *rtype;          // per id: its result type (every instruction with one, functions included)
    uint32_t *cval; uint8_t *isc;   // per id: an OpConstant's 32-bit value
    int32_t *bi, *loc; uint8_t *perprim, *block;   // per id: BuiltIn (-1 none), Location (-1 none), PerPrimitiveEXT, Block
    size_t first_fn;          // word index of the first OpFunction
    size_t ep;                // the OpEntryPoint
    uint32_t model, entry;
    uint32_t local[3];
} mod_t;
static int no_result(uint32_t op) {   // function-body instructions without [result type, result] in words 1-2
    return op == OpStore || op == OpBranch || op == OpBranchConditional || op == OpSwitch || op == OpReturn || op == OpReturnValue || op == OpKill || op == OpUnreachable
        || op == OpSelectionMerge || op == OpLoopMerge || op == OpLabel || op == OpCopyMemory || op == OpCopyMemorySized || op == OpImageWrite || op == OpAtomicStore
        || op == OpTerminateInvocation || op == OpFunctionEnd || op == OpControlBarrier || op == OpMemoryBarrier || op == OpLine || op == OpNoLine || op == OpNop
        || op == OpDemoteToHelperInvocation || op == 218 || op == 219 || op == OpEmitMeshTasksEXT || op == OpSetMeshOutputsEXT;
}
static int type_decl(uint32_t op) { return op >= OpTypeVoid && op <= 39; }   // OpType* (result in word 1)
static void mod_free(mod_t *m) { free(m->def); free(m->rtype); free(m->cval); free(m->isc); free(m->bi); free(m->loc); free(m->perprim); free(m->block); }
static int mod_read(mod_t *m, const uint32_t *w, size_t n, char *err, size_t errn) {
    memset(m, 0, sizeof *m); m->w = w; m->n = n;
    if (n < 5 || w[0] != 0x07230203) FAIL("not SPIR-V");
    uint32_t b = m->bound = w[3];
    m->def = calloc(b, sizeof *m->def); m->rtype = calloc(b, 4); m->cval = calloc(b, 4); m->isc = calloc(b, 1);
    m->bi = malloc(b * 4); m->loc = malloc(b * 4); m->perprim = calloc(b, 1); m->block = calloc(b, 1);
    if (!m->def || !m->rtype || !m->cval || !m->isc || !m->bi || !m->loc || !m->perprim || !m->block) FAIL("out of memory");
    for (uint32_t i = 0; i < b; i++) m->bi[i] = m->loc[i] = -1;
    m->first_fn = n;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) FAIL("bad instruction at word %zu", i);
        if (op == OpFunction && m->first_fn == n) m->first_fn = i;
        if (op == OpEntryPoint && !m->ep) { m->ep = i; m->model = w[i + 1]; m->entry = w[i + 2]; }
        else if (op == OpExecutionMode && len >= 6 && w[i + 2] == XMLocalSize) { m->local[0] = w[i + 3]; m->local[1] = w[i + 4]; m->local[2] = w[i + 5]; }
        else if (op == OpDecorate && len >= 3 && w[i + 1] < b) {
            uint32_t t = w[i + 1], d = w[i + 2];
            if (d == DecBuiltIn && len >= 4) m->bi[t] = (int32_t)w[i + 3];
            else if (d == DecLocation && len >= 4) m->loc[t] = (int32_t)w[i + 3];
            else if (d == DecPerPrimitive) m->perprim[t] = 1;
            else if (d == DecBlock) m->block[t] = 1;
        }
        if (i < m->first_fn) {
            if (type_decl(op) && len >= 2 && w[i + 1] < b) m->def[w[i + 1]] = i;
            else if ((op == OpConstant || op == OpConstantTrue || op == OpConstantFalse || op == OpVariable || op == OpUndef || (op >= 41 && op <= 52)) && len >= 3 && w[i + 2] < b) {
                m->def[w[i + 2]] = i; m->rtype[w[i + 2]] = w[i + 1];
                if (op == OpConstant && len >= 4) { m->cval[w[i + 2]] = w[i + 3]; m->isc[w[i + 2]] = 1; }
            }
        } else if (!no_result(op) && len >= 3 && w[i + 2] < b) m->rtype[w[i + 2]] = w[i + 1];
        i += len;
    }
    if (!m->ep) FAIL("no entry point");
    return 1;
fail:
    return 0;
}
static uint32_t T_op(const mod_t *m, uint32_t t) { return t < m->bound && m->def[t] ? m->w[m->def[t]] & 0xffff : 0; }
static const uint32_t *T_w(const mod_t *m, uint32_t t) { return m->w + m->def[t]; }   // (after T_op said it is declared)
static uint32_t ptr_pointee(const mod_t *m, uint32_t pt, uint32_t *sc) { if (T_op(m, pt) != OpTypePointer) return 0; if (sc) *sc = T_w(m, pt)[2]; return T_w(m, pt)[3]; }
// A scalar type: 'f' float 32, 'u' uint 32, 'i' int 32, 'b' bool, 0 other
static int scalar_kind(const mod_t *m, uint32_t t) {
    uint32_t op = T_op(m, t); const uint32_t *d = op ? T_w(m, t) : NULL;
    if (op == OpTypeFloat && d[2] == 32) return 'f';
    if (op == OpTypeInt && d[2] == 32) return d[3] ? 'i' : 'u';
    if (op == OpTypeBool) return 'b';
    return 0;
}
static uint32_t array_len(const mod_t *m, uint32_t t, uint32_t *elem) {   // an OpTypeArray's length (0: not one, or not a constant)
    if (T_op(m, t) != OpTypeArray) return 0;
    const uint32_t *d = T_w(m, t); uint32_t c = d[3];
    if (elem) *elem = d[2];
    return c < m->bound && m->isc[c] ? m->cval[c] : 0;
}
// The member decorations of a struct: BuiltIn per member (-1 none)
static void member_builtins(const mod_t *m, uint32_t st, int32_t out[8]) {
    for (int k = 0; k < 8; k++) out[k] = -1;
    for (size_t i = 5; i < m->first_fn;) {
        uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16;
        if (op == OpMemberDecorate && len >= 5 && m->w[i + 1] == st && m->w[i + 3] == DecBuiltIn && m->w[i + 2] < 8) out[m->w[i + 2]] = (int32_t)m->w[i + 4];
        i += len;
    }
}

// ---------- The layout ----------
// Each output variable of a mesh module: what it holds and where its words go
enum { K_POS = 1, K_VLOC, K_PLOC, K_IDX, K_CULL };
typedef struct { uint32_t id; int kind, k; uint32_t elem; int32_t mb[8]; } outvar;   // k: the location's arena order; mb: the block's member BuiltIns (K_POS)
static int cmp_u8(const void *a, const void *b) { return (int)*(const uint8_t *)a - (int)*(const uint8_t *)b; }
static int layout_read(const mod_t *m, vka_memu_layout *L, outvar *ov, int *nov, uint32_t *payload, uint32_t *lidvar, uint32_t *wgvar, char *err, size_t errn) {
    memset(L, 0, sizeof *L); *nov = 0; if (payload) *payload = 0; if (lidvar) *lidvar = 0; if (wgvar) *wgvar = 0;
    if (m->model != EMTask && m->model != EMMesh) FAIL("not a task or mesh module (execution model %u)", m->model);
    L->task = m->model == EMTask;
    for (int k = 0; k < 3; k++) L->local[k] = m->local[k] ? m->local[k] : 1;
    L->threads = L->local[0] * L->local[1] * L->local[2];
    for (size_t i = 5; i < m->first_fn;) {
        uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16;
        if (op == OpExecutionMode && len >= 3 && m->w[i + 1] == m->entry) {
            uint32_t x = m->w[i + 2];
            if (x == XMOutputVertices && len >= 4) L->max_v = m->w[i + 3];
            else if (x == XMOutputPrimitives && len >= 4) L->max_p = m->w[i + 3];
            else if (x == XMOutputPoints) L->points = 1;
            else if (x == XMOutputLines) FAIL("a mesh program that outputs lines");
        }
        if (op == OpVariable && len >= 4) {
            uint32_t id = m->w[i + 2], sc = m->w[i + 3], pt = m->w[i + 1], pe = ptr_pointee(m, pt, NULL);
            if (sc == SCInput && m->bi[id] == BILocalInvocationIndex && lidvar) *lidvar = id;
            else if (sc == SCInput && m->bi[id] == BIWorkgroupId && wgvar) *wgvar = id;
            else if (sc == SCTaskPayload) {
                uint32_t el = 0, n = array_len(m, pe, &el);
                if (!n || scalar_kind(m, el) != 'u') FAIL("a task payload that is not an array of uint");
                if (L->payload_words) FAIL("two task payloads");
                L->payload_words = n; if (payload) *payload = id;
            } else if (sc == SCOutput) {
                if (L->task) FAIL("a task module with an output");
                if (*nov == 64) FAIL("more than 64 outputs");
                outvar *o = &ov[(*nov)++]; memset(o, 0, sizeof *o); o->id = id;
                uint32_t el = 0, n = array_len(m, pe, &el); o->elem = el;
                if (!n) FAIL("output %u is not an array", id);
                int32_t b = m->bi[id];
                if (b == BIPrimitiveTriangleIndices || b == BIPrimitivePointIndices) o->kind = K_IDX;
                else if (b == BIPrimitiveLineIndices) FAIL("line indices");
                else if (b == BICullPrimitive) { o->kind = K_CULL; L->cull = 1; }
                else if (b >= 0) FAIL("output built-in %d", b);
                else if (m->loc[id] >= 0) {
                    if (m->loc[id] >= 32) FAIL("output location %d", m->loc[id]);
                    uint32_t ct = 0; if (T_op(m, el) != OpTypeVector || T_w(m, el)[3] != 4 || scalar_kind(m, (ct = T_w(m, el)[2])) != 'f') FAIL("output at location %d is not a vec4 array", m->loc[id]);
                    if (m->perprim[id]) { o->kind = K_PLOC; L->ploc[L->nploc++] = (uint8_t)m->loc[id]; } else { o->kind = K_VLOC; L->vloc[L->nvloc++] = (uint8_t)m->loc[id]; }
                } else if (T_op(m, el) == OpTypeStruct) {
                    member_builtins(m, el, o->mb);
                    int nm = (int)(m->w[m->def[el]] >> 16) - 2;
                    for (int k = 0; k < nm; k++) {
                        if (k >= 8 || o->mb[k] < 0) FAIL("a per-vertex block member that is not a built-in");
                        if (o->mb[k] == BIPointSize) L->point_size = 1;
                        else if (o->mb[k] != BIPosition) FAIL("per-vertex built-in %d", o->mb[k]);
                    }
                    o->kind = K_POS;
                } else FAIL("output %u of no known kind", id);
            }
        }
        i += len;
    }
    if (!L->task) {
        if (!L->max_v || !L->max_p) FAIL("a mesh module without OutputVertices / OutputPrimitivesEXT");
        int np = 0, ni = 0; for (int i = 0; i < *nov; i++) { np += ov[i].kind == K_POS; ni += ov[i].kind == K_IDX; }
        if (np != 1 || ni != 1) FAIL("a mesh module with %d position blocks and %d index arrays", np, ni);
        qsort(L->vloc, (size_t)L->nvloc, 1, cmp_u8); qsort(L->ploc, (size_t)L->nploc, 1, cmp_u8);
        for (int i = 0; i < *nov; i++) {
            uint8_t *a = ov[i].kind == K_VLOC ? L->vloc : ov[i].kind == K_PLOC ? L->ploc : NULL; int n = ov[i].kind == K_VLOC ? L->nvloc : L->nploc;
            if (a) for (int k = 0; k < n; k++) if (a[k] == (uint8_t)m->loc[ov[i].id]) ov[i].k = k;
        }
        L->vw = 4 + (uint32_t)L->point_size + 4 * (uint32_t)L->nvloc;
        L->pw = (L->points ? 1u : 3u) + (uint32_t)L->cull + 4 * (uint32_t)L->nploc;
        L->indexed = !L->points && !L->nploc && !L->cull;
    }
    return 1;
fail:
    return 0;
}
int vka_memu_layout_of(const uint32_t *w, size_t nw, vka_memu_layout *L, char *err, size_t errn) {
    mod_t m; outvar ov[64]; int nov; err[0] = 0;
    int ok = mod_read(&m, w, nw, err, errn) && layout_read(&m, L, ov, &nov, NULL, NULL, NULL, err, errn);
    mod_free(&m);
    return ok;
}
void vka_memu_rec_mesh(const vka_memu_layout *L, uint32_t rec[32]) {
    if (L->indexed) {
        rec[VKA_MEMU_R_VSTRIDE] = L->max_v * L->vw; rec[VKA_MEMU_R_PSTRIDE] = L->max_p * 3; rec[VKA_MEMU_R_DRAWV] = L->max_p * 3;
        rec[VKA_MEMU_R_FLAGS] |= VKA_MEMU_F_INDEXED;
    } else {
        rec[VKA_MEMU_R_VSTRIDE] = rec[VKA_MEMU_R_PSTRIDE] = L->max_v * L->vw + L->max_p * L->pw; rec[VKA_MEMU_R_DRAWV] = L->max_p * (L->points ? 1u : 3u);
        rec[VKA_MEMU_R_FLAGS] |= VKA_MEMU_F_INTERLEAVED;
    }
    rec[VKA_MEMU_R_VW] = L->vw; rec[VKA_MEMU_R_MAXV] = L->max_v;
}

// ---------- Building ----------
// New types, constants and variables (appended to the module's declarations), each made once
typedef struct {
    const mod_t *m; sb_t T; uint32_t next;
    struct { uint32_t op, a, b, c, id; } cache[96]; int nc;
    uint32_t t_void, t_bool, t_u32, t_f32, t_v3u, t_v4f;
} bld_t;
static uint32_t find_type(const mod_t *m, uint32_t op, uint32_t a, uint32_t b, uint32_t c, int na) {   // an existing type of this form (OpTypePointer: not a payload one, which is moved)
    if (!m) return 0;
    for (size_t i = 5; i < m->first_fn;) {
        uint32_t o = m->w[i] & 0xffff, len = m->w[i] >> 16;
        if (o == op && (int)len == na + 2 && (na < 1 || m->w[i + 2] == a) && (na < 2 || m->w[i + 3] == b) && (na < 3 || m->w[i + 4] == c)) return m->w[i + 1];
        i += len;
    }
    return 0;
}
static uint32_t ty(bld_t *B, uint32_t op, uint32_t a, uint32_t b, uint32_t c, int na) {
    if (op != OpTypePointer || a != SCTaskPayload) { uint32_t t = find_type(B->m, op, a, b, c, na); if (t) return t; }
    for (int i = 0; i < B->nc; i++) if (B->cache[i].op == op && B->cache[i].a == a && B->cache[i].b == b && B->cache[i].c == c) return B->cache[i].id;
    uint32_t id = B->next++;
    uint32_t v[3] = {a, b, c}; sb_put(&B->T, (uint32_t)(na + 2) << 16 | op); sb_put(&B->T, id); sb_raw(&B->T, v, (size_t)na);
    if (B->nc < 96) B->cache[B->nc++] = (typeof(B->cache[0])){op, a, b, c, id};
    return id;
}
static uint32_t ptr(bld_t *B, uint32_t sc, uint32_t t) { return ty(B, OpTypePointer, sc, t, 0, 2); }
static uint32_t cu(bld_t *B, uint32_t v) {   // a uint constant
    const mod_t *m = B->m;
    if (m) for (size_t i = 5; i < m->first_fn;) { uint32_t o = m->w[i] & 0xffff, len = m->w[i] >> 16; if (o == OpConstant && len == 4 && m->w[i + 1] == B->t_u32 && m->w[i + 3] == v) return m->w[i + 2]; i += len; }
    for (int i = 0; i < B->nc; i++) if (B->cache[i].op == OpConstant && B->cache[i].a == B->t_u32 && B->cache[i].b == v) return B->cache[i].id;
    uint32_t id = B->next++; INS(&B->T, OpConstant, B->t_u32, id, v);
    if (B->nc < 96) B->cache[B->nc++] = (typeof(B->cache[0])){OpConstant, B->t_u32, v, 0, id};
    return id;
}
static uint32_t cf(bld_t *B, float f) { uint32_t v; memcpy(&v, &f, 4); uint32_t id = B->next++; INS(&B->T, OpConstant, B->t_f32, id, v); return id; }
static uint32_t gvar(bld_t *B, uint32_t ptype, uint32_t sc) { uint32_t id = B->next++; INS(&B->T, OpVariable, ptype, id, sc); return id; }
static void bld_base_types(bld_t *B) {
    B->t_void = ty(B, OpTypeVoid, 0, 0, 0, 0); B->t_bool = ty(B, OpTypeBool, 0, 0, 0, 0);
    B->t_u32 = ty(B, OpTypeInt, 32, 0, 0, 2); B->t_f32 = ty(B, OpTypeFloat, 32, 0, 0, 1);
    B->t_v3u = ty(B, OpTypeVector, B->t_u32, 3, 0, 2); B->t_v4f = ty(B, OpTypeVector, B->t_f32, 4, 0, 2);
}
// A storage buffer of uint words: its block type (decorations into A)
static uint32_t words_block(bld_t *B, sb_t *A, int nonwritable) {
    uint32_t ra = B->next++; INS(&B->T, OpTypeRuntimeArray, ra, B->t_u32);
    uint32_t st = B->next++; INS(&B->T, OpTypeStruct, st, ra);
    INS(A, OpDecorate, ra, DecArrayStride, 4); INS(A, OpDecorate, st, DecBlock); INS(A, OpMemberDecorate, st, 0, DecOffset, 0);
    if (nonwritable) INS(A, OpMemberDecorate, st, 0, DecNonWritable);
    return st;
}

// Function code: ids from B->next; F the function's words
typedef struct { bld_t *B; sb_t *F; } fn_t;
static uint32_t op2(fn_t *f, uint32_t op, uint32_t t, uint32_t a, uint32_t b) { uint32_t id = f->B->next++; INS(f->F, op, t, id, a, b); return id; }
static uint32_t op1(fn_t *f, uint32_t op, uint32_t t, uint32_t a) { uint32_t id = f->B->next++; INS(f->F, op, t, id, a); return id; }
static uint32_t sel(fn_t *f, uint32_t t, uint32_t c, uint32_t a, uint32_t b) { uint32_t id = f->B->next++; INS(f->F, OpSelect, t, id, c, a, b); return id; }
static uint32_t ld(fn_t *f, uint32_t t, uint32_t p) { return op1(f, OpLoad, t, p); }
static uint32_t ext(fn_t *f, uint32_t t, uint32_t v, uint32_t k) { return op2(f, OpCompositeExtract, t, v, k); }
static uint32_t chain2(fn_t *f, uint32_t pt, uint32_t base, uint32_t i0, uint32_t i1) { uint32_t id = f->B->next++; INS(f->F, OpAccessChain, pt, id, base, i0, i1); return id; }
static uint32_t chain1(fn_t *f, uint32_t pt, uint32_t base, uint32_t i0) { uint32_t id = f->B->next++; INS(f->F, OpAccessChain, pt, id, base, i0); return id; }
static uint32_t label(fn_t *f) { uint32_t id = f->B->next++; INS(f->F, OpLabel, id); return id; }
// "if (c) {" ... "}": the then label made, the merge returned (fn_endif places it)
static uint32_t fn_if(fn_t *f, uint32_t c) { uint32_t t = f->B->next++, mg = f->B->next++; INS(f->F, OpSelectionMerge, mg, 0); INS(f->F, OpBranchConditional, c, t, mg); INS(f->F, OpLabel, t); return mg; }
static void fn_endif(fn_t *f, uint32_t mg) { INS(f->F, OpBranch, mg); INS(f->F, OpLabel, mg); }

// ---------- Selective NoContraction for mesh position invariance ----------
// Decorates only floating-point arithmetic ops feeding K_POS outputs (Position / PointSize), preserving bit-exact position invariance between depth prepass and
// color pass while letting Turnip fuse fmul+fadd into mad.f32 on normals, UVs, skinning, and culling. Falls back to all fp_arith if an untracked op or escaping pointer
// is reached along the K_POS backward slice.
static void mark_pos_nocontraction(const mod_t *m, const outvar *ov, int nov, uint8_t *had, sb_t *A) {
    uint32_t b = m->bound;
    uint8_t *pos_ptr = calloc(b, 1), *need = calloc(b, 1), *var_need = calloc(b, 1), *unsafe_root = calloc(b, 1);
    uint8_t *ret_need = calloc(b, 1), *param_need = calloc(b, 1), *is_ptr_phi = calloc(b, 1);
    uint32_t *var_root = calloc(b, 4), *param_fn = calloc(b, 4), *param_idx = calloc(b, 4), *queue = malloc((size_t)b * 4);
    size_t *def_off = calloc(b, sizeof *def_off);
    typedef struct { uint32_t key, val; } edge_t;
    edge_t *stores = NULL, *rets = NULL, *call_ptrs = NULL;
    size_t nstores = 0, cap_st = 0, nrets = 0, cap_rt = 0, ncp = 0, cap_cp = 0;
    struct { size_t off; uint32_t callee; } *calls = NULL;
    size_t ncalls = 0, cap_cl = 0;
    typedef struct { uint32_t fid, pstart, np; } fn_info;
    fn_info *fns = NULL; size_t nfns = 0, cap_fn = 0;
    uint32_t *fn_params = NULL; size_t nfp = 0, cap_fp = 0;
    int oom = !pos_ptr || !need || !var_need || !unsafe_root || !ret_need || !param_need || !is_ptr_phi || !var_root || !param_fn || !param_idx || !queue || !def_off;

    #define GROW(arr, cnt, cap) do { \
        if ((cnt) == (cap)) { \
            size_t nc_ = (cap) ? (cap) * 2 : 64; \
            void *p_ = realloc((arr), nc_ * sizeof *(arr)); \
            if (!p_) { oom = 1; goto out; } \
            (arr) = p_; (cap) = nc_; \
        } \
    } while (0)

    if (oom) goto out;
    for (int i = 0; i < nov; i++) if (ov[i].kind == K_POS && ov[i].id < b) pos_ptr[ov[i].id] = 1;
    for (size_t i = 5; i < m->first_fn;) {
        uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16; const uint32_t *x = m->w + i;
        if (op == OpVariable && len >= 4 && x[2] < b && (x[3] == SCPrivate || x[3] == SCWorkgroup)) var_root[x[2]] = x[2];
        i += len;
    }

    uint32_t cur_fn = 0; size_t cur_fn_idx = 0;
    for (size_t i = m->first_fn; i < m->n;) {
        uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16; const uint32_t *x = m->w + i;
        if (op == OpFunction && len >= 3 && x[2] < b) {
            cur_fn = x[2];
            GROW(fns, nfns, cap_fn);
            cur_fn_idx = nfns++;
            fns[cur_fn_idx] = (fn_info){cur_fn, (uint32_t)nfp, 0};
        } else if (op == OpFunctionEnd) {
            cur_fn = 0;
        } else if (cur_fn) {
            if (op == OpFunctionParameter && len >= 3 && x[2] < b) {
                GROW(fn_params, nfp, cap_fp);
                param_fn[x[2]] = cur_fn; param_idx[x[2]] = fns[cur_fn_idx].np++;
                fn_params[nfp++] = x[2];
                if (T_op(m, x[1]) == OpTypePointer) var_root[x[2]] = x[2];
            } else if (op == OpVariable && len >= 4 && x[2] < b && x[3] == SCFunction) {
                var_root[x[2]] = x[2];
            }
            if (!no_result(op) && len >= 3 && x[2] < b) { def_off[x[2]] = i; }
            if (op == OpPhi && len >= 3 && x[2] < b && T_op(m, x[1]) == OpTypePointer) is_ptr_phi[x[2]] = 1;
            if (op == OpReturnValue && len >= 2 && x[1] < b) {
                GROW(rets, nrets, cap_rt); rets[nrets++] = (edge_t){cur_fn, x[1]};
            } else if (op == OpFunctionCall && len >= 4 && x[3] < b) {
                GROW(calls, ncalls, cap_cl); calls[ncalls++] = (typeof(calls[0])){i, x[3]};
            }
        }
        i += len;
    }

    // Propagate pointer origins across access chains and OpCopyObject
    for (int chg = 1, pass = 0; chg && pass < 16; pass++) {
        chg = 0;
        for (size_t i = m->first_fn; i < m->n;) {
            uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16; const uint32_t *x = m->w + i;
            if ((op == OpAccessChain || op == OpInBoundsAccessChain || op == OpPtrAccessChain || op == OpInBoundsPtrAccessChain || op == OpCopyObject)
                && len >= 4 && x[2] < b && x[3] < b) {
                if (pos_ptr[x[3]] && !pos_ptr[x[2]]) { pos_ptr[x[2]] = 1; chg = 1; }
                if (var_root[x[3]] && var_root[x[2]] != var_root[x[3]]) { var_root[x[2]] = var_root[x[3]]; chg = 1; }
            }
            i += len;
        }
    }

    int fallback = 0;
    size_t qh = 0, qt = 0;
    #define PUSH(v) do { uint32_t vv_ = (v); if (vv_ < b && !need[vv_]) { need[vv_] = 1; queue[qt++] = vv_; } } while (0)

    for (size_t i = m->first_fn; i < m->n;) {
        uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16; const uint32_t *x = m->w + i;
        if (op == OpStore && len >= 3 && x[1] < b && x[2] < b) {
            if (pos_ptr[x[1]]) PUSH(x[2]);
            else if (var_root[x[1]]) { GROW(stores, nstores, cap_st); stores[nstores++] = (edge_t){var_root[x[1]], x[2]}; }
        } else if ((op == OpCopyMemory || op == OpCopyMemorySized) && len >= 3) {
            if ((x[1] < b && pos_ptr[x[1]]) || (x[2] < b && pos_ptr[x[2]])) fallback = 1;
            if (x[1] < b && var_root[x[1]]) unsafe_root[var_root[x[1]]] = 1;
            if (x[2] < b && var_root[x[2]]) unsafe_root[var_root[x[2]]] = 1;
        } else if (op == OpAtomicStore && len >= 2 && x[1] < b && var_root[x[1]]) {
            unsafe_root[var_root[x[1]]] = 1;
        } else if (op >= OpAtomicLoad && op <= OpAtomicXor && len >= 4 && x[3] < b && var_root[x[3]]) {
            unsafe_root[var_root[x[3]]] = 1;
        }
        i += len;
    }

    // Link call-site pointer arguments to callee formal pointer parameters
    for (size_t c = 0; c < ncalls && !fallback; c++) {
        const uint32_t *x = m->w + calls[c].off;
        uint32_t len = x[0] >> 16, callee = calls[c].callee;
        fn_info *fi = NULL;
        for (size_t k = 0; k < nfns; k++) if (fns[k].fid == callee) { fi = &fns[k]; break; }
        uint32_t narg = len >= 4 ? len - 4 : 0;
        for (uint32_t a = 0; a < narg; a++) {
            uint32_t arg = x[4 + a];
            if (arg < b && pos_ptr[arg]) { fallback = 1; break; }
            if (fi && a < fi->np) {
                uint32_t pid = fn_params[fi->pstart + a];
                if (var_root[pid]) {
                    if (arg < b && var_root[arg]) { GROW(call_ptrs, ncp, cap_cp); call_ptrs[ncp++] = (edge_t){pid, var_root[arg]}; }
                    else unsafe_root[pid] = 1;
                }
            }
        }
    }

    // Seed variable root closure helper (propagates across OpFunctionCall pointer aliases)
    uint32_t *vq = malloc((size_t)b * 4);
    if (!vq) { oom = 1; goto out; }
    while (qh < qt && !fallback) {
        uint32_t id = queue[qh++];
        size_t off = def_off[id];
        if (!off) continue;
        const uint32_t *x = m->w + off;
        uint32_t op = x[0] & 0xffff, len = x[0] >> 16;
        if (op == OpFunctionParameter) {
            uint32_t fid = param_fn[id], pidx = param_idx[id];
            if (!param_need[id]) {
                param_need[id] = 1;
                for (size_t c = 0; c < ncalls; c++) if (calls[c].callee == fid) {
                    const uint32_t *cx = m->w + calls[c].off;
                    if (4u + pidx < (cx[0] >> 16)) PUSH(cx[4u + pidx]);
                }
            }
            continue;
        }
        if (op == OpFunctionCall) {
            uint32_t callee = x[3];
            if (callee < b && !ret_need[callee]) {
                ret_need[callee] = 1;
                for (size_t r = 0; r < nrets; r++) if (rets[r].key == callee) PUSH(rets[r].val);
            }
            continue;
        }
        if (op == OpLoad) {
            if (len >= 4 && x[3] < b) {
                uint32_t ptr_id = x[3], r0 = var_root[ptr_id];
                if (is_ptr_phi[ptr_id]) { fallback = 1; break; }
                if (r0) {
                    if (!var_need[r0]) {
                        size_t vh = 0, vt = 0; var_need[r0] = 1; vq[vt++] = r0;
                        while (vh < vt) {
                            uint32_t vr = vq[vh++];
                            if (unsafe_root[vr]) { fallback = 1; break; }
                            for (size_t s = 0; s < nstores; s++) if (stores[s].key == vr) PUSH(stores[s].val);
                            for (size_t e = 0; e < ncp; e++) {
                                if (call_ptrs[e].val == vr && !var_need[call_ptrs[e].key]) { var_need[call_ptrs[e].key] = 1; vq[vt++] = call_ptrs[e].key; }
                                if (call_ptrs[e].key == vr && !var_need[call_ptrs[e].val]) { var_need[call_ptrs[e].val] = 1; vq[vt++] = call_ptrs[e].val; }
                            }
                        }
                        if (fallback) break;
                    }
                    if (def_off[ptr_id]) PUSH(ptr_id);   // also check dynamic array indices on this access chain
                } else {
                    PUSH(ptr_id);
                }
            }
            continue;
        }
        if (op == OpPhi) {
            for (uint32_t k = 3; k + 1 < len; k += 2) PUSH(x[k]);
            continue;
        }
        if (op == OpExtInst) {
            for (uint32_t k = 5; k < len; k++) PUSH(x[k]);
            continue;
        }
        if (op == OpCompositeExtract) { if (len >= 4) PUSH(x[3]); continue; }
        if (op == OpCompositeInsert || op == OpVectorShuffle) { if (len >= 5) { PUSH(x[3]); PUSH(x[4]); } continue; }
        if (op == OpAccessChain || op == OpInBoundsAccessChain || op == OpPtrAccessChain || op == OpInBoundsPtrAccessChain) {
            if (len >= 4 && x[3] < b && is_ptr_phi[x[3]]) { fallback = 1; break; }
            for (uint32_t k = 3; k < len; k++) PUSH(x[k]);
            continue;
        }
        if (op == OpCopyObject || op == OpBitcast || op == OpSelect || op == OpCompositeConstruct || op == OpVectorExtractDynamic || op == OpVectorInsertDynamic
            || op == OpTranspose || (op >= 109 && op <= 207) || fp_arith(op)) {
            for (uint32_t k = 3; k < len; k++) PUSH(x[k]);
            continue;
        }
        if (op >= 333 && op <= 360) {   // Group / GroupNonUniform subgroup ops: x[3] is Scope
            for (uint32_t k = 4; k < len; k++) PUSH(x[k]);
            continue;
        }
        if (op == OpSampledImage || op == OpImage || (op >= 87 && op <= 98)) {
            if (op == 88 && len == 7 && x[5] == 2) { PUSH(x[3]); PUSH(x[4]); PUSH(x[6]); continue; }
            if (len > 5) { fallback = 1; break; }
            for (uint32_t k = 3; k < len; k++) PUSH(x[k]);
            continue;
        }
        fallback = 1;
    }
    free(vq);

out:
    if (oom || fallback) {
        for (size_t i = m->first_fn; i < m->n;) {
            uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16;
            if (fp_arith(op) && len >= 3 && m->w[i + 2] < b && !had[m->w[i + 2]]) { had[m->w[i + 2]] = 1; INS(A, OpDecorate, m->w[i + 2], DecNoContraction); }
            i += len;
        }
    } else {
        for (size_t i = m->first_fn; i < m->n;) {
            uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16;
            if (fp_arith(op) && len >= 3 && m->w[i + 2] < b && need[m->w[i + 2]] && !had[m->w[i + 2]]) {
                had[m->w[i + 2]] = 1; INS(A, OpDecorate, m->w[i + 2], DecNoContraction);
            }
            i += len;
        }
    }
    #undef PUSH
    #undef GROW
    free(pos_ptr); free(need); free(var_need); free(unsafe_root); free(ret_need); free(param_need); free(is_ptr_phi);
    free(var_root); free(param_fn); free(param_idx); free(queue); free(def_off);
    free(stores); free(rets); free(call_ptrs); free(calls); free(fns); free(fn_params);
}

// ---------- Task / mesh as compute ----------
typedef struct { uint32_t var; uint32_t idx[6]; int n; } chain_t;
uint32_t *vka_memu_cs(const uint32_t *w, size_t nw, uint64_t keep, size_t *out_nw, char *err, size_t errn) {
    mod_t m; bld_t B; memset(&B, 0, sizeof B); sb_t A = {0}, F = {0}, O = {0};
    chain_t *ch = NULL; uint32_t *oid = NULL;   // oid: per id, 1 + the output it is (an output variable or a chain into one), 0 none
    uint8_t *wgch = NULL;   // per id: a chain into the workgroup ID variable (retyped as Private)
    outvar ov[64]; int nov = 0; vka_memu_layout L; uint32_t payload = 0, lidvar = 0, wgvar = 0;
    err[0] = 0;
    if (!mod_read(&m, w, nw, err, errn)) { mod_free(&m); return NULL; }
    if (!layout_read(&m, &L, ov, &nov, &payload, &lidvar, &wgvar, err, errn)) goto fail;
    B.m = &m; B.next = m.bound;
    bld_base_types(&B);
    ch = calloc(m.bound, sizeof *ch); oid = calloc(m.bound, 4); wgch = calloc(m.bound, 1);
    if (!ch || !oid || !wgch) FAIL("out of memory");
    for (int i = 0; i < nov; i++) oid[ov[i].id] = (uint32_t)i + 1;
    // Position invariance (docs/reference/rendering.md "Mesh draws through compute: depth that differs between two programs"): only FP arithmetic ops in the
    // backward slice feeding K_POS (Position / PointSize) get NoContraction so normals, UVs, skinning, and culling can still fuse fmul+fadd into mad.f32.
    if (!L.task) {
        uint8_t *had = calloc(m.bound, 1);
        if (!had) FAIL("out of memory");
        for (size_t i = 5; i < m.first_fn;) { uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; if (op == OpDecorate && len >= 3 && m.w[i + 1] < m.bound && m.w[i + 2] == DecNoContraction) had[m.w[i + 1]] = 1; i += len; }
        mark_pos_nocontraction(&m, ov, nov, had, &A);
        free(had);
    }
    // New declarations: the arena and the records (storage buffers of words), the push constant, the dispatch's workgroup ID and counts, the private values
    uint32_t sbw = words_block(&B, &A, 0), p_sbw = ptr(&B, SCStorageBuffer, sbw), p_sb_u32 = ptr(&B, SCStorageBuffer, B.t_u32);
    uint32_t arena = gvar(&B, p_sbw, SCStorageBuffer), recs = gvar(&B, p_sbw, SCStorageBuffer);
    INS(&A, OpDecorate, arena, DecDescriptorSet, 0); INS(&A, OpDecorate, arena, DecBinding, VKA_MEMU_ARENA_BINDING);
    INS(&A, OpDecorate, recs, DecDescriptorSet, 0); INS(&A, OpDecorate, recs, DecBinding, VKA_MEMU_REC_BINDING);
    uint32_t pcs = B.next++; INS(&B.T, OpTypeStruct, pcs, B.t_u32); INS(&A, OpDecorate, pcs, DecBlock); INS(&A, OpMemberDecorate, pcs, 0, DecOffset, 0);
    uint32_t pc = gvar(&B, ptr(&B, SCPushConstant, pcs), SCPushConstant), p_pc_u32 = ptr(&B, SCPushConstant, B.t_u32);
    uint32_t p_in_v3u = ptr(&B, SCInput, B.t_v3u);
    uint32_t in_wg = gvar(&B, p_in_v3u, SCInput), in_nwg = gvar(&B, p_in_v3u, SCInput);
    INS(&A, OpDecorate, in_wg, DecBuiltIn, BIWorkgroupId); INS(&A, OpDecorate, in_nwg, DecBuiltIn, BINumWorkgroups);
    if (!lidvar) { lidvar = gvar(&B, ptr(&B, SCInput, B.t_u32), SCInput); INS(&A, OpDecorate, lidvar, DecBuiltIn, BILocalInvocationIndex); }
    uint32_t p_priv_u32 = ptr(&B, SCPrivate, B.t_u32), p_priv_v3u = ptr(&B, SCPrivate, B.t_v3u), p_wg_u32 = ptr(&B, SCWorkgroup, B.t_u32);
    uint32_t pv_a = gvar(&B, p_priv_u32, SCPrivate), pv_b = gvar(&B, p_priv_u32, SCPrivate), pv_c = gvar(&B, p_priv_u32, SCPrivate);   // mesh: vertex base, primitive base, index bias; task: its slot
    uint32_t new_wgvar = wgvar;   // the program's WorkgroupId variable, re-declared Private (same id) after the new types
    // The chains into the old workgroup ID variable: their pointer types as Private (made before the functions are copied)
    uint32_t pin_from[8] = {0}, pin_to[8] = {0}; int npin = 0;
    for (size_t i = m.first_fn; i < m.n;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16;
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len >= 4) {
            uint32_t base = m.w[i + 3], rt = m.w[i + 1], res = m.w[i + 2];
            if (wgvar && (base == wgvar || wgch[base])) {
                wgch[res] = 1; int k = 0; while (k < npin && pin_from[k] != rt) k++;
                if (k == npin) { if (npin == 8) FAIL("too many workgroup ID pointer types"); uint32_t sc = 0, pe = ptr_pointee(&m, rt, &sc); pin_from[npin] = rt; pin_to[npin++] = ptr(&B, SCPrivate, pe); }
            }
        }
        i += len;
    }
    uint32_t c0 = cu(&B, 0), c1 = cu(&B, 1), c32 = cu(&B, VKA_MEMU_REC_WORDS), cwg = cu(&B, 2), csem = cu(&B, 0x108);   // (Workgroup scope; AcquireRelease | WorkgroupMemory)
    uint32_t t_fnv = ty(&B, OpTypeFunction, B.t_void, 0, 0, 1), t_fnvu = ty(&B, OpTypeFunction, B.t_void, B.t_u32, 0, 2);
    uint32_t emu_main = B.next++, task_out = L.task ? B.next++ : 0, cfalse = 0;
    if (new_wgvar) INS(&B.T, OpVariable, p_priv_v3u, new_wgvar, SCPrivate);   // (after its pointer type)

    // The header, capabilities, extensions, entry point, modes, debug and decorations
    sb_raw(&O, m.w, 5);
    for (size_t i = 5; i < m.first_fn;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        i += len;
        if (op == OpCapability && x[1] == CapMeshShading) continue;
        if (op == OpExtension && !strcmp((const char *)(x + 1), "SPV_EXT_mesh_shader")) continue;
        if (op == OpEntryPoint) {
            size_t sw = strlen((const char *)(x + 3)) / 4 + 1;
            uint32_t ifc[256]; uint32_t ni = 0;
            for (size_t k = 3 + sw; k < len; k++) if (!(x[k] < m.bound && oid[x[k]]) && x[k] != wgvar && ni < 240) ifc[ni++] = x[k];
            uint32_t add[] = {arena, recs, pc, in_wg, in_nwg, pv_a, pv_b, pv_c, new_wgvar, lidvar};
            for (size_t k = 0; k < sizeof add / 4; k++) if (add[k]) { int dup = 0; for (uint32_t j = 0; j < ni; j++) dup |= ifc[j] == add[k]; if (!dup) ifc[ni++] = add[k]; }
            uint32_t pre[2] = {EMGLCompute, emu_main};
            sb_str_ins(&O, OpEntryPoint, pre, 2, (const char *)(x + 3), ifc, ni);
            continue;
        }
        if (op == OpExecutionMode || op == OpExecutionModeId) {
            if (x[1] != m.entry) { sb_raw(&O, x, len); continue; }
            if (op == OpExecutionMode && (x[2] == XMOutputVertices || x[2] == XMOutputPrimitives || x[2] == XMOutputPoints || x[2] == XMOutputTriangles || x[2] == XMOutputLines)) continue;
            sb_put(&O, x[0]); sb_put(&O, emu_main); sb_raw(&O, x + 2, len - 2); continue;
        }
        if ((op == OpName || op == OpMemberName) && x[1] < m.bound && oid[x[1]]) continue;
        if (op == OpDecorate || op == OpDecorateId || op == OpDecorateString) {
            uint32_t t = x[1];
            if (t < m.bound && oid[t]) continue;
            if (t == wgvar && x[2] == DecBuiltIn) continue;
            int pvb = 0; for (int k = 0; k < nov; k++) pvb |= ov[k].kind == K_POS && ov[k].elem == t;
            if (pvb && x[2] == DecBlock) continue;
        }
        if (op == OpMemberDecorate || op == OpMemberDecorateString) {
            int pvb = 0; for (int k = 0; k < nov; k++) pvb |= ov[k].kind == K_POS && ov[k].elem == x[1];
            if (pvb) continue;
        }
        if (op == OpTypeFunction || type_decl(op) || op == OpConstant || op == OpVariable || (op >= 41 && op <= 52) || op == OpUndef || op == OpLine || op == OpNoLine || op == OpExtInst) {
            // The declarations: first the annotations made here, once, before the first type (the decorations section ends where the types begin)
            if (A.n) { sb_raw(&O, A.w, A.n); A.n = 0; }
            if (op == OpVariable && x[3] == SCOutput) continue;
            if (op == OpVariable && x[2] == wgvar) continue;
            if (op == OpTypePointer && x[2] == SCTaskPayload) { INS(&O, OpTypePointer, x[1], SCWorkgroup, x[3]); continue; }
            if (op == OpVariable && x[3] == SCTaskPayload) { sb_put(&O, x[0]); sb_put(&O, x[1]); sb_put(&O, x[2]); sb_put(&O, SCWorkgroup); sb_raw(&O, x + 4, len - 4); continue; }
        }
        sb_raw(&O, x, len);
    }
    if (A.n) { sb_raw(&O, A.w, A.n); A.n = 0; }
    // (B.T now only grows by constants made below: ids are taken as we go, the words placed at the end of the declarations, before the functions)
    size_t tpos = O.n;

    // The functions, with the outputs' stores turned into arena stores
    for (size_t i = m.first_fn; i < m.n;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        i += len;
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len >= 4) {
            uint32_t base = x[3], res = x[2];
            if (base < m.bound && oid[base]) {
                chain_t c = {0}; if (ch[base].var) c = ch[base]; else c.var = base;
                for (uint32_t k = 4; k < len; k++) { if (c.n == 6) FAIL("an output chain of more than 6 indices"); c.idx[c.n++] = x[k]; }
                ch[res] = c; oid[res] = oid[base]; continue;
            }
            if (wgch[res]) {
                uint32_t rt = x[1]; for (int k = 0; k < npin; k++) if (pin_from[k] == rt) rt = pin_to[k];
                sb_put(&O, x[0]); sb_put(&O, rt); sb_raw(&O, x + 2, len - 2); continue;
            }
        }
        if (op == OpLoad && len >= 4 && x[3] < m.bound && oid[x[3]]) FAIL("a load from an output");
        if ((op == OpCopyMemory || op == OpCopyMemorySized) && ((x[1] < m.bound && oid[x[1]]) || (x[2] < m.bound && oid[x[2]]))) FAIL("a copy of an output");
        if (op == OpFunctionCall) for (uint32_t k = 4; k < len; k++) if (x[k] < m.bound && oid[x[k]]) FAIL("an output passed to a function");
        if (op == OpSetMeshOutputsEXT) continue;
        // A Function bool without an initializer starts false: the translated code spills predicates to such locals and may read one its branch never wrote (a
        // visibility test passed over), which SPIR-V leaves undefined; a driver that kept the stale value dropped whole mesh workgroups (Forgejo PR #170's finding
        // on Qualcomm's driver: one primitive of 32 in most foliage workgroups). Numeric locals are left as they are
        if (op == OpVariable && len == 4 && x[3] == SCFunction && scalar_kind(&m, ptr_pointee(&m, x[1], NULL)) == 'b') {
            if (!cfalse) { cfalse = B.next++; INS(&B.T, OpConstantFalse, B.t_bool, cfalse); }
            INS(&O, OpVariable, x[1], x[2], SCFunction, cfalse); continue;
        }
        if (op == OpEmitMeshTasksEXT) { uint32_t r = B.next++; INS(&O, OpFunctionCall, B.t_void, r, task_out, x[1]); INS(&O, OpReturn); continue; }
        if (op == OpStore && len >= 3 && x[1] < m.bound && oid[x[1]]) {
            const outvar *o = &ov[oid[x[1]] - 1];
            if ((o->kind == K_VLOC || o->kind == K_PLOC) && keep != VKA_MEMU_KEEP_ALL) {   // a location the paired pixel shader does not read: no store
                int32_t lo = m.loc[o->id];
                if (lo >= 0 && lo < 64 && !(keep >> lo & 1)) continue;
            }
            chain_t c = ch[x[1]];
            if (!c.var || c.n < 1) FAIL("a store into a whole output");
            fn_t f = {&B, &O};
            int prim = o->kind == K_PLOC || o->kind == K_IDX || o->kind == K_CULL;
            uint32_t stride = prim ? (L.indexed ? 3 : L.pw) : L.vw, off = 0;
            uint32_t pidx = c.idx[0];
            int isg = scalar_kind(&m, m.rtype[pidx]) == 'i';
            if (isg) pidx = op1(&f, OpBitcast, B.t_u32, pidx);
            uint32_t t = m.rtype[x[2]];   // the stored value's type
            int k = 1; uint32_t dyn = 0;
            switch (o->kind) {
            case K_POS: {
                if (c.n < 2 || !m.isc[c.idx[1]] || m.cval[c.idx[1]] >= 8) FAIL("a per-vertex block store without a constant member");
                int32_t b = o->mb[m.cval[c.idx[1]]]; off = b == BIPosition ? 0 : 4; k = 2; break; }
            case K_VLOC: off = 4 + (uint32_t)L.point_size + 4 * (uint32_t)o->k; break;
            case K_PLOC: off = (L.points ? 1u : 3u) + (uint32_t)L.cull + 4 * (uint32_t)o->k; break;
            case K_IDX: off = 0; break;
            case K_CULL: off = L.points ? 1 : 3; break;
            }
            if (k < c.n) {   // a component
                if (c.n > k + 1) FAIL("an output chain past a component");
                uint32_t ci = c.idx[k];
                if (m.isc[ci]) off += m.cval[ci];
                else { dyn = ci; if (scalar_kind(&m, m.rtype[ci]) == 'i') dyn = op1(&f, OpBitcast, B.t_u32, ci); }
            }
            uint32_t basev = ld(&f, B.t_u32, prim ? pv_b : pv_a);
            uint32_t a = op2(&f, OpIAdd, B.t_u32, basev, op2(&f, OpIMul, B.t_u32, pidx, cu(&B, stride)));
            if (off) a = op2(&f, OpIAdd, B.t_u32, a, cu(&B, off));
            if (dyn) a = op2(&f, OpIAdd, B.t_u32, a, dyn);
            uint32_t bias = o->kind == K_IDX && L.indexed ? ld(&f, B.t_u32, pv_c) : 0;
            uint32_t vt = t, nc = 1, ct = t;
            if (T_op(&m, t) == OpTypeVector) { nc = T_w(&m, t)[3]; ct = T_w(&m, t)[2]; }
            int sk = scalar_kind(&m, ct);
            if (!sk || nc > 4) FAIL("a store of type %u into an output", t);
            for (uint32_t j = 0; j < nc; j++) {
                uint32_t v = nc > 1 ? ext(&f, ct, x[2], j) : x[2];
                uint32_t u = sk == 'u' ? v : sk == 'b' ? sel(&f, B.t_u32, v, c1, c0) : op1(&f, OpBitcast, B.t_u32, v);
                if (bias) u = op2(&f, OpIAdd, B.t_u32, u, bias);
                uint32_t aj = j ? op2(&f, OpIAdd, B.t_u32, a, cu(&B, j)) : a;
                INS(&O, OpStore, chain2(&f, p_sb_u32, arena, c0, aj), u);
            }
            (void)vt;
            continue;
        }
        sb_raw(&O, x, len);
    }
    // The record word k of this draw: its pointer
    #define RECW(f, rb, k) chain2((f), p_sb_u32, recs, c0, op2((f), OpIAdd, B.t_u32, (rb), cu(&B, (k))))
    #define AREA(f, a) chain2((f), p_sb_u32, arena, c0, (a))
    {   // The entry point: which workgroup of the draw this is, its record; past the draw's count it returns
        fn_t f = {&B, &O};
        INS(&O, OpFunction, B.t_void, emu_main, 0, t_fnv); label(&f);
        uint32_t wv = ld(&f, B.t_v3u, in_wg), nv = ld(&f, B.t_v3u, in_nwg);
        uint32_t flat = op2(&f, OpIAdd, B.t_u32, ext(&f, B.t_u32, wv, 0), op2(&f, OpIMul, B.t_u32, ext(&f, B.t_u32, wv, 1), ext(&f, B.t_u32, nv, 0)));
        uint32_t rb = op2(&f, OpIMul, B.t_u32, ld(&f, B.t_u32, chain1(&f, p_pc_u32, pc, c0)), c32);
        uint32_t lim = ld(&f, B.t_u32, RECW(&f, rb, L.task ? VKA_MEMU_R_NTASK : VKA_MEMU_R_TOTAL));
        uint32_t mg = fn_if(&f, op2(&f, OpULessThan, B.t_bool, flat, lim));
        uint32_t first = ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_FIRST));
        uint32_t own;
        if (L.task) {
            own = op2(&f, OpIAdd, B.t_u32, flat, first);
            INS(&O, OpStore, pv_c, flat);
        } else {
            // With a task: the task t whose first mesh workgroup is the last one not past this one (dynamic while(rem > 1) binary search skipped completely when !istask or nt <= 1),
            // and this one's index among t's; t's payload into the workgroup's own. Workgroup-uniform branch avoids 18 global memory loads per thread on non-task / small-task draws.
            uint32_t flags = ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_FLAGS));
            uint32_t istask = op2(&f, OpINotEqual, B.t_bool, op2(&f, OpBitwiseAnd, B.t_u32, flags, cu(&B, VKA_MEMU_F_TASK)), c0);
            uint32_t lbl_task = B.next++, lbl_loop = B.next++, lbl_body = B.next++, lbl_after = B.next++, lbl_notask = B.next++, lbl_merge = B.next++;
            uint32_t t_phi = B.next++, rem_phi = B.next++, t_next = B.next++, rem_next = B.next++;
            INS(&O, OpSelectionMerge, lbl_merge, 0);
            INS(&O, OpBranchConditional, istask, lbl_task, lbl_notask);
            INS(&O, OpLabel, lbl_task);
            uint32_t nt = ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_NTASK)), cb = ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_COUNTS));
            uint32_t last = op2(&f, OpISub, B.t_u32, sel(&f, B.t_u32, op2(&f, OpULessThan, B.t_bool, nt, c1), c1, nt), c1);
            INS(&O, OpBranch, lbl_loop);
            INS(&O, OpLabel, lbl_loop);
            INS(&O, OpPhi, B.t_u32, t_phi, c0, lbl_task, t_next, lbl_body);
            INS(&O, OpPhi, B.t_u32, rem_phi, nt, lbl_task, rem_next, lbl_body);
            uint32_t more = op2(&f, OpULessThan, B.t_bool, c1, rem_phi);
            INS(&O, OpLoopMerge, lbl_after, lbl_body, 0);
            INS(&O, OpBranchConditional, more, lbl_body, lbl_after);
            INS(&O, OpLabel, lbl_body);
            uint32_t half = op2(&f, OpShiftRightLogical, B.t_u32, rem_phi, c1);
            uint32_t mid = op2(&f, OpIAdd, B.t_u32, t_phi, half);
            mid = sel(&f, B.t_u32, op2(&f, OpULessThan, B.t_bool, mid, last), mid, last);
            uint32_t o = ld(&f, B.t_u32, AREA(&f, op2(&f, OpIAdd, B.t_u32, cb, mid)));
            INS(&O, OpSelect, B.t_u32, t_next, op2(&f, OpULessThanEqual, B.t_bool, o, flat), mid, t_phi);
            INS(&O, OpISub, B.t_u32, rem_next, rem_phi, half);
            INS(&O, OpBranch, lbl_loop);
            INS(&O, OpLabel, lbl_after);
            uint32_t ot = ld(&f, B.t_u32, AREA(&f, op2(&f, OpIAdd, B.t_u32, cb, t_phi)));
            uint32_t own_t = op2(&f, OpISub, B.t_u32, flat, ot);
            INS(&O, OpBranch, lbl_merge);
            INS(&O, OpLabel, lbl_notask);
            uint32_t own_nt = op2(&f, OpIAdd, B.t_u32, flat, first);
            INS(&O, OpBranch, lbl_merge);
            INS(&O, OpLabel, lbl_merge);
            uint32_t t = B.next++; INS(&O, OpPhi, B.t_u32, t, t_phi, lbl_after, c0, lbl_notask);
            own = B.next++; INS(&O, OpPhi, B.t_u32, own, own_t, lbl_after, own_nt, lbl_notask);
            if (payload) {   // words past the task's own (or every word without a task) read 0, without touching global memory when !istask
                uint32_t lid = ld(&f, B.t_u32, lidvar);
                uint32_t lbl_pt = B.next++, lbl_pn = B.next++, lbl_pm = B.next++;
                INS(&O, OpSelectionMerge, lbl_pm, 0);
                INS(&O, OpBranchConditional, istask, lbl_pt, lbl_pn);
                INS(&O, OpLabel, lbl_pt);
                uint32_t wt = ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_WT)), pl = ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_PAYLOAD));
                uint32_t src0 = op2(&f, OpIAdd, B.t_u32, pl, op2(&f, OpIMul, B.t_u32, t, wt));
                for (uint32_t k = 0; k * L.threads < L.payload_words; k++) {
                    uint32_t i = k ? op2(&f, OpIAdd, B.t_u32, lid, cu(&B, k * L.threads)) : lid, mg2 = 0;
                    if ((k + 1) * L.threads > L.payload_words) mg2 = fn_if(&f, op2(&f, OpULessThan, B.t_bool, i, cu(&B, L.payload_words)));
                    uint32_t use = op2(&f, OpULessThan, B.t_bool, i, wt);
                    uint32_t v = ld(&f, B.t_u32, AREA(&f, sel(&f, B.t_u32, use, op2(&f, OpIAdd, B.t_u32, src0, i), c0)));
                    INS(&O, OpStore, chain1(&f, p_wg_u32, payload, i), sel(&f, B.t_u32, use, v, c0));
                    if (mg2) fn_endif(&f, mg2);
                }
                INS(&O, OpBranch, lbl_pm);
                INS(&O, OpLabel, lbl_pn);
                for (uint32_t k = 0; k * L.threads < L.payload_words; k++) {
                    uint32_t i = k ? op2(&f, OpIAdd, B.t_u32, lid, cu(&B, k * L.threads)) : lid, mg2 = 0;
                    if ((k + 1) * L.threads > L.payload_words) mg2 = fn_if(&f, op2(&f, OpULessThan, B.t_bool, i, cu(&B, L.payload_words)));
                    INS(&O, OpStore, chain1(&f, p_wg_u32, payload, i), c0);
                    if (mg2) fn_endif(&f, mg2);
                }
                INS(&O, OpBranch, lbl_pm);
                INS(&O, OpLabel, lbl_pm);
                INS(&O, OpControlBarrier, cwg, cwg, csem);
            }
            uint32_t vb = op2(&f, OpIAdd, B.t_u32, ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_VBASE)), op2(&f, OpIMul, B.t_u32, flat, ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_VSTRIDE))));
            uint32_t pb = op2(&f, OpIAdd, B.t_u32, ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_PBASE)), op2(&f, OpIMul, B.t_u32, flat, ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_PSTRIDE))));
            INS(&O, OpStore, pv_a, vb); INS(&O, OpStore, pv_b, pb);
            INS(&O, OpStore, pv_c, op2(&f, OpUDiv, B.t_u32, vb, cu(&B, L.vw)));
        }
        if (new_wgvar) { uint32_t v = B.next++; INS(&O, OpCompositeConstruct, B.t_v3u, v, own, c0, c0); INS(&O, OpStore, new_wgvar, v); }
        uint32_t r = B.next++; INS(&O, OpFunctionCall, B.t_void, r, m.entry);
        fn_endif(&f, mg);
        INS(&O, OpReturn); INS(&O, OpFunctionEnd);
    }
    if (L.task) {   // OpEmitMeshTasksEXT(count, 1, 1): the payload and the count into the arena (after the program's last barrier, in uniform control flow)
        fn_t f = {&B, &O};
        uint32_t cnt = B.next++;
        INS(&O, OpFunction, B.t_void, task_out, 0, t_fnvu); INS(&O, OpFunctionParameter, B.t_u32, cnt); label(&f);
        uint32_t rb = op2(&f, OpIMul, B.t_u32, ld(&f, B.t_u32, chain1(&f, p_pc_u32, pc, c0)), c32);
        uint32_t ts = ld(&f, B.t_u32, pv_c), lid = ld(&f, B.t_u32, lidvar);
        if (payload) {
            uint32_t base = op2(&f, OpIAdd, B.t_u32, ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_PAYLOAD)), op2(&f, OpIMul, B.t_u32, ts, cu(&B, L.payload_words)));
            for (uint32_t k = 0; k * L.threads < L.payload_words; k++) {
                uint32_t i = k ? op2(&f, OpIAdd, B.t_u32, lid, cu(&B, k * L.threads)) : lid, mg2 = 0;
                if ((k + 1) * L.threads > L.payload_words) mg2 = fn_if(&f, op2(&f, OpULessThan, B.t_bool, i, cu(&B, L.payload_words)));
                INS(&O, OpStore, AREA(&f, op2(&f, OpIAdd, B.t_u32, base, i)), ld(&f, B.t_u32, chain1(&f, p_wg_u32, payload, i)));
                if (mg2) fn_endif(&f, mg2);
            }
        }
        uint32_t mg = fn_if(&f, op2(&f, OpIEqual, B.t_bool, lid, c0));
        INS(&O, OpStore, AREA(&f, op2(&f, OpIAdd, B.t_u32, ld(&f, B.t_u32, RECW(&f, rb, VKA_MEMU_R_COUNTS)), ts)), cnt);
        fn_endif(&f, mg);
        INS(&O, OpReturn); INS(&O, OpFunctionEnd);
    }
    #undef RECW
    #undef AREA
    // The new declarations go before the functions
    if (B.T.oom || O.oom || A.oom) FAIL("out of memory");
    {
        uint32_t *o = malloc((O.n + B.T.n) * 4); if (!o) FAIL("out of memory");
        memcpy(o, O.w, tpos * 4); memcpy(o + tpos, B.T.w, B.T.n * 4); memcpy(o + tpos + B.T.n, O.w + tpos, (O.n - tpos) * 4);
        o[3] = B.next; *out_nw = O.n + B.T.n;
        free(O.w); free(A.w); free(B.T.w); free(F.w); free(ch); free(oid); free(wgch); mod_free(&m);
        return o;
    }
fail:
    free(O.w); free(A.w); free(B.T.w); free(F.w); free(ch); free(oid); free(wgch); mod_free(&m);
    return NULL;
}

// ---------- The vertex shader ----------
uint32_t *vka_memu_vs(const vka_memu_layout *L, size_t *out_nw, char *err, size_t errn) {
    bld_t B; memset(&B, 0, sizeof B); sb_t A = {0}, O = {0}, F = {0};
    err[0] = 0;
    if (L->task || !L->max_v || !L->max_p || L->vw < 4) { snprintf(err, errn, "not a mesh layout"); return NULL; }
    B.next = 1;
    bld_base_types(&B);
    uint32_t t_i32 = ty(&B, OpTypeInt, 32, 1, 0, 2);
    uint32_t sbw = words_block(&B, &A, 1), arena = gvar(&B, ptr(&B, SCStorageBuffer, sbw), SCStorageBuffer), p_sb_u32 = ptr(&B, SCStorageBuffer, B.t_u32);
    INS(&A, OpDecorate, arena, DecDescriptorSet, 0); INS(&A, OpDecorate, arena, DecBinding, VKA_MEMU_ARENA_BINDING);
    uint32_t vid = gvar(&B, ptr(&B, SCInput, t_i32), SCInput); INS(&A, OpDecorate, vid, DecBuiltIn, BIVertexIndex);
    uint32_t p_out_v4 = ptr(&B, SCOutput, B.t_v4f), p_out_f = ptr(&B, SCOutput, B.t_f32);
    uint32_t pos = gvar(&B, p_out_v4, SCOutput); INS(&A, OpDecorate, pos, DecBuiltIn, BIPosition); INS(&A, OpDecorate, pos, DecInvariant);
    uint32_t psz = 0; if (L->points) { psz = gvar(&B, p_out_f, SCOutput); INS(&A, OpDecorate, psz, DecBuiltIn, BIPointSize); }
    uint32_t vo[32], po[32];
    for (int k = 0; k < L->nvloc; k++) { vo[k] = gvar(&B, p_out_v4, SCOutput); INS(&A, OpDecorate, vo[k], DecLocation, L->vloc[k]); }
    for (int k = 0; k < L->nploc; k++) { po[k] = gvar(&B, p_out_v4, SCOutput); INS(&A, OpDecorate, po[k], DecLocation, L->ploc[k]); }
    uint32_t c0 = cu(&B, 0), t_fnv = ty(&B, OpTypeFunction, B.t_void, 0, 0, 1), main_ = B.next++;
    uint32_t f2 = cf(&B, 2.0f), f1 = cf(&B, 1.0f), fh = cf(&B, 0.5f);
    fn_t f = {&B, &F};
    INS(&F, OpFunction, B.t_void, main_, 0, t_fnv); label(&f);
    #define WORD(a) ld(&f, B.t_u32, chain2(&f, p_sb_u32, arena, c0, (a)))
    #define FWORD(a) op1(&f, OpBitcast, B.t_f32, WORD(a))
    uint32_t n = op1(&f, OpBitcast, B.t_u32, ld(&f, t_i32, vid));
    uint32_t vb, pb = 0, culled = 0;
    if (L->indexed) vb = op2(&f, OpIMul, B.t_u32, n, cu(&B, L->vw));
    else {
        uint32_t vpp = L->points ? 1 : 3, dv = L->max_p * vpp, sw = L->max_v * L->vw + L->max_p * L->pw;
        uint32_t slot = op2(&f, OpUDiv, B.t_u32, n, cu(&B, dv)), r = op2(&f, OpUMod, B.t_u32, n, cu(&B, dv));
        uint32_t p = vpp == 1 ? r : op2(&f, OpUDiv, B.t_u32, r, cu(&B, vpp)), corner = vpp == 1 ? c0 : op2(&f, OpUMod, B.t_u32, r, cu(&B, vpp));
        uint32_t sb = op2(&f, OpIMul, B.t_u32, slot, cu(&B, sw));
        pb = op2(&f, OpIAdd, B.t_u32, op2(&f, OpIAdd, B.t_u32, sb, cu(&B, L->max_v * L->vw)), op2(&f, OpIMul, B.t_u32, p, cu(&B, L->pw)));
        uint32_t vi = WORD(op2(&f, OpIAdd, B.t_u32, pb, corner)), lastv = cu(&B, L->max_v - 1);
        vi = sel(&f, B.t_u32, op2(&f, OpULessThan, B.t_bool, vi, lastv), vi, lastv);
        vb = op2(&f, OpIAdd, B.t_u32, sb, op2(&f, OpIMul, B.t_u32, vi, cu(&B, L->vw)));
        if (L->cull) culled = op2(&f, OpINotEqual, B.t_bool, WORD(op2(&f, OpIAdd, B.t_u32, pb, cu(&B, L->points ? 1 : 3))), c0);
    }
    uint32_t pc_[4];
    for (uint32_t c = 0; c < 4; c++) pc_[c] = FWORD(c ? op2(&f, OpIAdd, B.t_u32, vb, cu(&B, c)) : vb);
    if (culled) {   // a culled point: outside the clip volume (x = y = 2w), which drops it
        pc_[0] = sel(&f, B.t_f32, culled, f2, pc_[0]); pc_[1] = sel(&f, B.t_f32, culled, f2, pc_[1]);
        pc_[2] = sel(&f, B.t_f32, culled, fh, pc_[2]); pc_[3] = sel(&f, B.t_f32, culled, f1, pc_[3]);
    }
    { uint32_t v = B.next++; INS(&F, OpCompositeConstruct, B.t_v4f, v, pc_[0], pc_[1], pc_[2], pc_[3]); INS(&F, OpStore, pos, v); }
    if (psz) INS(&F, OpStore, psz, L->point_size ? FWORD(op2(&f, OpIAdd, B.t_u32, vb, cu(&B, 4))) : f1);
    for (int k = 0; k < L->nvloc + L->nploc; k++) {
        int prim = k >= L->nvloc; uint32_t base = prim ? pb : vb, o = prim ? (L->points ? 1u : 3u) + (uint32_t)L->cull + 4u * (uint32_t)(k - L->nvloc) : 4u + (uint32_t)L->point_size + 4u * (uint32_t)k;
        uint32_t c4[4]; for (uint32_t c = 0; c < 4; c++) c4[c] = FWORD(op2(&f, OpIAdd, B.t_u32, base, cu(&B, o + c)));
        uint32_t v = B.next++; INS(&F, OpCompositeConstruct, B.t_v4f, v, c4[0], c4[1], c4[2], c4[3]); INS(&F, OpStore, prim ? po[k - L->nvloc] : vo[k], v);
    }
    #undef WORD
    #undef FWORD
    INS(&F, OpReturn); INS(&F, OpFunctionEnd);
    // The module: SPIR-V 1.3 (the interface lists the inputs and outputs only)
    uint32_t hdr[5] = {0x07230203, 0x00010300, 0, 0, 0}; sb_raw(&O, hdr, 5);
    INS(&O, OpCapability, CapShader);
    INS(&O, OpMemoryModel, 0, 1);
    { uint32_t ifc[72]; uint32_t ni = 0; ifc[ni++] = vid; ifc[ni++] = pos; if (psz) ifc[ni++] = psz;
      for (int k = 0; k < L->nvloc; k++) ifc[ni++] = vo[k]; for (int k = 0; k < L->nploc; k++) ifc[ni++] = po[k];
      uint32_t pre[2] = {EMVertex, main_}; sb_str_ins(&O, OpEntryPoint, pre, 2, "main", ifc, ni); }
    sb_raw(&O, A.w, A.n); sb_raw(&O, B.T.w, B.T.n); sb_raw(&O, F.w, F.n);
    if (O.oom || A.oom || B.T.oom || F.oom) { snprintf(err, errn, "out of memory"); free(O.w); free(A.w); free(B.T.w); free(F.w); return NULL; }
    O.w[3] = B.next; *out_nw = O.n;
    free(A.w); free(B.T.w); free(F.w);
    return O.w;
}

// ---------- The pixel shader of per-primitive inputs ----------
uint32_t *vka_memu_fs_flat(const uint32_t *w, size_t nw, size_t *out_nw, char *err, size_t errn) {
    err[0] = 0;
    if (nw < 5 || w[0] != 0x07230203) { snprintf(err, errn, "not SPIR-V"); return NULL; }
    uint32_t bound = w[3]; uint8_t *flat = calloc(bound, 1), *pp = calloc(bound, 1); int any = 0, other_mesh = 0;
    if (!flat || !pp) { free(flat); free(pp); snprintf(err, errn, "out of memory"); return NULL; }
    for (size_t i = 5; i < nw;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > nw) { free(flat); free(pp); snprintf(err, errn, "bad instruction at word %zu", i); return NULL; }
        if (op == OpDecorate && len >= 3 && w[i + 1] < bound) { if (w[i + 2] == DecPerPrimitive) { pp[w[i + 1]] = 1; any = 1; } else if (w[i + 2] == DecFlat) flat[w[i + 1]] = 1; }
        if (op == OpMemberDecorate && len >= 4 && w[i + 3] == DecPerPrimitive) other_mesh = 1;
        if (op == OpEntryPoint && w[i + 1] != EMFragment) other_mesh = 1;
        i += len;
    }
    if (!any) { free(flat); free(pp); return NULL; }
    if (other_mesh) { free(flat); free(pp); snprintf(err, errn, "per-primitive block members, or not a pixel shader"); return NULL; }
    uint32_t *o = malloc((nw + 64) * 4); size_t n = 5;
    if (!o) { free(flat); free(pp); snprintf(err, errn, "out of memory"); return NULL; }
    memcpy(o, w, 20);
    for (size_t i = 5; i < nw;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (op == OpCapability && w[i + 1] == CapMeshShading) { i += len; continue; }
        if (op == OpExtension && !strcmp((const char *)(w + i + 1), "SPV_EXT_mesh_shader")) { i += len; continue; }
        if (op == OpDecorate && len >= 3 && w[i + 2] == DecPerPrimitive) {
            uint32_t t = w[i + 1];
            if (!flat[t]) { o[n++] = 3u << 16 | OpDecorate; o[n++] = t; o[n++] = DecFlat; flat[t] = 1; }   // (n stays within nw + 64: each such line is replaced by one no longer)
            i += len; continue;
        }
        memcpy(o + n, w + i, len * 4); n += len; i += len;
    }
    free(flat); free(pp);
    *out_nw = n; return o;
}

// ---------- What a vertex shader of a layout writes, what a pixel shader reads ----------
uint64_t vka_memu_vs_locs(const vka_memu_layout *L) {
    uint64_t m = 0;
    for (int k = 0; k < L->nvloc; k++) m |= 1ull << L->vloc[k];
    for (int k = 0; k < L->nploc; k++) m |= 1ull << L->ploc[k];
    return m;
}
int vka_memu_fs_input_locs(const uint32_t *w, size_t nw, uint64_t *mask) {
    mod_t m; char err[64]; *mask = 0;
    if (!mod_read(&m, w, nw, err, sizeof err)) { mod_free(&m); return 0; }
    int ok = 1;
    for (size_t i = 5; i < m.first_fn && ok;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16;
        if (op == OpVariable && len >= 4 && m.w[i + 3] == SCInput) {
            uint32_t id = m.w[i + 2], t = ptr_pointee(&m, m.w[i + 1], NULL), n = 1, el = t;
            if (m.bi[id] < 0) {
                if (T_op(&m, t) == OpTypeArray) { n = array_len(&m, t, &el); if (!n) ok = 0; }
                uint32_t ct = T_op(&m, el) == OpTypeVector ? T_w(&m, el)[2] : el;
                if (m.loc[id] < 0 || !scalar_kind(&m, ct) || m.loc[id] + n > 64) ok = 0;   // (a block, a 64-bit or matrix input, past 63)
                else for (uint32_t k = 0; k < n; k++) *mask |= 1ull << (m.loc[id] + k);
            }
        }
        i += len;
    }
    mod_free(&m);
    if (!ok) *mask = 0;
    return ok;
}

// ---------- Subgroup shuffles through workgroup memory (compute form) ----------
static uint32_t type_bytes(const mod_t *m, uint32_t t, int depth) {
    if (depth > 16) return ~0u;
    uint32_t op = T_op(m, t); if (!op) return ~0u;
    const uint32_t *d = T_w(m, t);
    if (op == OpTypeInt || op == OpTypeFloat) return d[2] >= 8 ? d[2] / 8u : ~0u;
    if (op == OpTypeBool) return 4u;
    if (op == OpTypeVector || op == OpTypeMatrix) {
        uint32_t e = type_bytes(m, d[2], depth + 1);
        return e == ~0u || !d[3] || e > (~0u - 1u) / d[3] ? ~0u : e * d[3];
    }
    if (op == OpTypeArray) {
        uint32_t el = 0, len = array_len(m, t, &el); if (!len) return ~0u;
        uint32_t e = type_bytes(m, el, depth + 1);
        return e == ~0u || e > (~0u - 1u) / len ? ~0u : e * len;
    }
    if (op == OpTypeStruct) {
        uint32_t nm = (d[0] >> 16) - 2u, sum = 0;
        for (uint32_t k = 0; k < nm; k++) {
            uint32_t e = type_bytes(m, d[2 + k], depth + 1);
            if (e == ~0u || e > (~0u - 16u) - sum) return ~0u;
            sum += e;
        }
        return (sum + 15u) & ~15u;
    }
    return ~0u;
}
static int workgroup_bytes(const mod_t *m, uint32_t *out) {
    uint64_t sum = 0;
    for (size_t i = 5; i < m->first_fn;) {
        uint32_t op = m->w[i] & 0xffff, len = m->w[i] >> 16;
        if (op == OpVariable && len >= 4 && m->w[i + 3] == SCWorkgroup) {
            uint32_t pe = ptr_pointee(m, m->w[i + 1], NULL), b = type_bytes(m, pe, 0);
            if (b == ~0u || sum + b > UINT32_MAX) return 0;
            sum += b;
        }
        i += len;
    }
    *out = (uint32_t)sum;
    return 1;
}
static int shuf_ok(const mod_t *m, const uint32_t *x, uint32_t len, const uint32_t *rtype, uint32_t rcap) {
    if (len != 6) return 0;
    int sk = scalar_kind(m, x[1]);
    if (sk != 'u' && sk != 'i' && sk != 'f') return 0;
    if (x[3] >= m->bound || !m->isc[x[3]] || m->cval[x[3]] != 3u) return 0;   // ScopeSubgroup
    uint32_t lt = x[5] < rcap ? rtype[x[5]] : 0;
    int lsk = scalar_kind(m, lt);
    return lsk == 'u' || lsk == 'i';
}

enum { SHUF_MAX_ROWS = 4, SHUF_MAX_PEND = 8, SHUF_MAX_DEF = 24, SHUF_MAX_DEF_W = 24 * 8 };
typedef struct {
    const mod_t *m; bld_t *B; sb_t *O; fn_t f;
    uint32_t cap;
    uint32_t *canon, *fvar_val, *fvar_gen, *rtype;
    uint8_t *is_fvar, *is_pdep;
    uint32_t gen, sgl_val, xs, p_wg_u32;
    uint32_t sgid_var, sgid_ty, sgsz_var, sgsz_ty, sgl_var, sgl_ty;
    uint32_t sg_base[SHUF_MAX_ROWS], row_base_c[SHUF_MAX_ROWS];
    uint32_t c_scope_sg, c_sem_wg, nrows;
    int single_sg, oom;
    uint32_t rows[SHUF_MAX_ROWS], last_use[SHUF_MAX_ROWS], tick;
    uint8_t dirty[SHUF_MAX_ROWS], pending[SHUF_MAX_ROWS], unbarriered[SHUF_MAX_ROWS];
    struct { uint32_t res_ty, res_id, lane_u, row; } pend[SHUF_MAX_PEND];
    int npend;
    uint32_t def_w[SHUF_MAX_DEF_W], def_res[SHUF_MAX_DEF];
    uint16_t def_off[SHUF_MAX_DEF], def_len[SHUF_MAX_DEF];
    int ndef, ndef_w;
} sctx_t;

static int sctx_grow(sctx_t *C, uint32_t need) {
    if (C->oom) return 0;
    if (need <= C->cap) return 1;
    uint32_t oc = C->cap, nc = oc ? oc : 256;
    while (nc < need) { if (nc > UINT32_MAX / 2) { C->oom = 1; return 0; } nc *= 2; }
    uint32_t *c1 = realloc(C->canon, nc * 4), *c2 = realloc(C->fvar_val, nc * 4), *c3 = realloc(C->fvar_gen, nc * 4), *c4 = realloc(C->rtype, nc * 4);
    uint8_t *b1 = realloc(C->is_fvar, nc), *b2 = realloc(C->is_pdep, nc);
    if (c1) C->canon = c1; if (c2) C->fvar_val = c2; if (c3) C->fvar_gen = c3; if (c4) C->rtype = c4;
    if (b1) C->is_fvar = b1; if (b2) C->is_pdep = b2;
    if (!c1 || !c2 || !c3 || !c4 || !b1 || !b2) { C->oom = 1; return 0; }
    for (uint32_t k = oc; k < nc; k++) C->canon[k] = k;
    memset(C->fvar_val + oc, 0, (size_t)(nc - oc) * 4);
    memset(C->fvar_gen + oc, 0, (size_t)(nc - oc) * 4);
    memset(C->rtype + oc, 0, (size_t)(nc - oc) * 4);
    memset(C->is_fvar + oc, 0, nc - oc);
    memset(C->is_pdep + oc, 0, nc - oc);
    C->cap = nc;
    return 1;
}

typedef struct { uint32_t old_id, new_id; } imap_ent;
static uint32_t imap_get(const imap_ent *im, int n, uint32_t v) {
    for (int k = 0; k < n; k++) if (im[k].old_id == v) return im[k].new_id;
    return v;
}
static uint32_t sctx_row_addr(sctx_t *C, uint32_t row, uint32_t idx) {
    if (C->single_sg) return row == 0 ? idx : op2(&C->f, OpIAdd, C->B->t_u32, C->row_base_c[row], idx);
    if (!C->sg_base[0]) {
        uint32_t idv = ld(&C->f, C->sgid_ty, C->sgid_var);
        if (C->sgid_ty != C->B->t_u32) idv = op1(&C->f, OpBitcast, C->B->t_u32, idv);
        uint32_t szv = ld(&C->f, C->sgsz_ty, C->sgsz_var);
        if (C->sgsz_ty != C->B->t_u32) szv = op1(&C->f, OpBitcast, C->B->t_u32, szv);
        C->sg_base[0] = op2(&C->f, OpIMul, C->B->t_u32, idv, szv);
    }
    if (row > 0 && !C->sg_base[row]) C->sg_base[row] = op2(&C->f, OpIAdd, C->B->t_u32, C->sg_base[0], C->row_base_c[row]);
    return op2(&C->f, OpIAdd, C->B->t_u32, C->sg_base[row], idx);
}

static int sctx_uses_pdep(const sctx_t *C, const uint32_t *x, uint32_t len) {
    if (!C->npend && !C->ndef) return 0;
    uint32_t op = x[0] & 0xffff;
    if (!no_result(op)) {
        uint32_t k0 = (op == OpExtInst) ? 5u : (op == OpFunctionCall) ? 4u : 3u;
        uint32_t k1 = (op == OpCompositeExtract) ? 4u : (op == OpCompositeInsert || op == OpVectorShuffle) ? 5u : len;
        if (k1 > len) k1 = len;
        for (uint32_t k = k0; k < k1; k++) if (x[k] < C->cap && C->is_pdep[x[k]]) return 1;
        return 0;
    }
    uint32_t k1 = (op == OpStore) ? (len > 3 ? 3u : len) : len;
    for (uint32_t k = 1; k < k1; k++) if (x[k] < C->cap && C->is_pdep[x[k]]) return 1;
    return 0;
}

static void sctx_load_row(sctx_t *C, uint32_t row, uint32_t res_ty, uint32_t res_id, uint32_t lu) {
    uint32_t ptr_r = chain1(&C->f, C->p_wg_u32, C->xs, sctx_row_addr(C, row, lu));
    if (res_ty == C->B->t_u32) INS(C->O, OpLoad, C->B->t_u32, res_id, ptr_r);
    else { uint32_t raw = ld(&C->f, C->B->t_u32, ptr_r); INS(C->O, OpBitcast, res_ty, res_id, raw); }
    C->dirty[row] = 1; C->last_use[row] = ++C->tick;
}

static void sctx_flush_pend(sctx_t *C) {
    if (!C->npend && !C->ndef) return;
    INS(C->O, OpControlBarrier, C->c_scope_sg, C->c_scope_sg, C->c_sem_wg);
    for (uint32_t r = 0; r < C->nrows; r++) { C->dirty[r] = 0; C->unbarriered[r] = 0; }
    for (int k = 0; k < C->npend; k++) {
        uint32_t row = C->pend[k].row, res_id = C->pend[k].res_id;
        sctx_load_row(C, row, C->pend[k].res_ty, res_id, C->pend[k].lane_u);
        C->pending[row] = 0;
        if (res_id < C->cap) C->is_pdep[res_id] = 0;
    }
    for (int k = 0; k < C->ndef; k++) {
        sb_raw(C->O, C->def_w + C->def_off[k], C->def_len[k]);
        if (C->def_res[k] < C->cap) C->is_pdep[C->def_res[k]] = 0;
    }
    C->npend = 0; C->ndef = 0; C->ndef_w = 0;
}

static void sctx_reset_blk(sctx_t *C, int clear_base) {
    memset(C->rows, 0, sizeof C->rows);
    memset(C->dirty, 0, sizeof C->dirty);
    memset(C->pending, 0, sizeof C->pending);
    memset(C->unbarriered, 0, sizeof C->unbarriered);
    if (clear_base) { memset(C->sg_base, 0, sizeof C->sg_base); C->sgl_val = 0; }
}

static int sctx_pick_row(sctx_t *C) {
    for (int pass = 0; pass < 2; pass++) {
        int best = -1;
        for (uint32_t r = 0; r < C->nrows; r++) if (!C->pending[r] && !C->dirty[r]) {
            if (!C->rows[r]) return (int)r;
            if (best < 0 || C->last_use[r] < C->last_use[best]) best = (int)r;
        }
        if (best >= 0) return best;
        if (!pass && C->npend > 0) sctx_flush_pend(C);
    }
    INS(C->O, OpControlBarrier, C->c_scope_sg, C->c_scope_sg, C->c_sem_wg);
    for (uint32_t r = 0; r < C->nrows; r++) { C->dirty[r] = 0; C->unbarriered[r] = 0; }
    int best = 0;
    for (uint32_t r = 1; r < C->nrows; r++) if (C->last_use[r] < C->last_use[best]) best = (int)r;
    return best;
}

static void sctx_emit(sctx_t *C, const uint32_t *x, uint32_t len, const uint8_t *exch) {
    uint32_t op = x[0] & 0xffff;
    if (op == OpLabel || op == OpFunctionEnd) {
        sctx_flush_pend(C);
        sctx_reset_blk(C, 1);
        C->gen++;
        sb_raw(C->O, x, len);
        return;
    }
    if (op == OpSelectionMerge || op == OpLoopMerge || op == OpBranch || op == OpBranchConditional || op == OpSwitch
        || op == OpReturn || op == OpReturnValue || op == OpUnreachable || op == OpKill || op == OpTerminateInvocation) {
        sctx_flush_pend(C);
        int any_d = 0; for (uint32_t r = 0; r < C->nrows; r++) any_d |= C->dirty[r];
        if (any_d) INS(C->O, OpControlBarrier, C->c_scope_sg, C->c_scope_sg, C->c_sem_wg);
        sctx_reset_blk(C, 0);
        sb_raw(C->O, x, len);
        return;
    }
    if (op == OpFunctionCall) {
        C->gen++;
        if (sctx_uses_pdep(C, x, len)) sctx_flush_pend(C);
        if (len >= 4 && x[3] < C->m->bound && exch[x[3]]) {
            sctx_flush_pend(C);
            int any_d = 0; for (uint32_t r = 0; r < C->nrows; r++) any_d |= C->dirty[r];
            if (any_d) INS(C->O, OpControlBarrier, C->c_scope_sg, C->c_scope_sg, C->c_sem_wg);
            sctx_reset_blk(C, 0);
        }
        sb_raw(C->O, x, len);
        return;
    }
    if (op == OpGroupNonUniformShuffle && shuf_ok(C->m, x, len, C->rtype, C->cap)) {
        if (sctx_uses_pdep(C, x, len)) sctx_flush_pend(C);
        uint32_t res_ty = x[1], res_id = x[2], val = x[4], lane = x[5];
        if (!sctx_grow(C, res_id + 1)) return;
        uint32_t lu = scalar_kind(C->m, lane < C->cap ? C->rtype[lane] : 0) == 'u' ? lane : op1(&C->f, OpBitcast, C->B->t_u32, lane);
        uint32_t key = val < C->cap ? C->canon[val] : val;
        int row = -1;
        for (uint32_t r = 0; r < C->nrows; r++) if (C->rows[r] == key) { row = (int)r; break; }
        if (row >= 0 && !C->unbarriered[row]) {
            sctx_load_row(C, (uint32_t)row, res_ty, res_id, lu);
            return;
        }
        if (C->npend >= SHUF_MAX_PEND) {
            sctx_flush_pend(C);
            if (row >= 0) { sctx_load_row(C, (uint32_t)row, res_ty, res_id, lu); return; }
        }
        if (row < 0) {
            row = sctx_pick_row(C);
            if (!C->sgl_val) {
                C->sgl_val = ld(&C->f, C->sgl_ty, C->sgl_var);
                if (C->sgl_ty != C->B->t_u32) C->sgl_val = op1(&C->f, OpBitcast, C->B->t_u32, C->sgl_val);
            }
            uint32_t vu = res_ty == C->B->t_u32 ? val : op1(&C->f, OpBitcast, C->B->t_u32, val);
            INS(C->O, OpStore, chain1(&C->f, C->p_wg_u32, C->xs, sctx_row_addr(C, (uint32_t)row, C->sgl_val)), vu);
            C->rows[row] = key; C->dirty[row] = 0; C->unbarriered[row] = 1;
        }
        C->pending[row] = 1; C->last_use[row] = ++C->tick;
        C->pend[C->npend++] = (typeof(C->pend[0])){res_ty, res_id, lu, (uint32_t)row};
        C->is_pdep[res_id] = 1;
        return;
    }

    int pdep_in = sctx_uses_pdep(C, x, len);
    int defer = 0;
    if (pdep_in) {
        if ((op == OpBitcast || op == OpCopyObject || op == OpSelect) && !no_result(op) && len >= 3 && len <= 8 && C->ndef < SHUF_MAX_DEF
            && C->ndef_w + (int)len <= SHUF_MAX_DEF_W && sctx_grow(C, x[2] + 1)) {
            defer = 1;
        } else {
            sctx_flush_pend(C);
        }
    }
    if (op == OpVariable && len >= 4 && x[3] == SCFunction && sctx_grow(C, x[2] + 1) && scalar_kind(C->m, ptr_pointee(C->m, x[1], NULL))) C->is_fvar[x[2]] = 1;
    else if (op == OpStore && len >= 3 && x[1] < C->cap && C->is_fvar[x[1]] && x[2] < C->cap) { C->fvar_val[x[1]] = C->canon[x[2]]; C->fvar_gen[x[1]] = C->gen; }
    else if (op == OpLoad && len >= 4 && x[3] < C->cap && C->is_fvar[x[3]] && C->fvar_gen[x[3]] == C->gen && sctx_grow(C, x[2] + 1)) C->canon[x[2]] = C->fvar_val[x[3]];
    else if ((op == OpBitcast || op == OpCopyObject) && len >= 4 && x[3] < C->cap && sctx_grow(C, x[2] + 1)) C->canon[x[2]] = C->canon[x[3]];

    if (defer) {
        C->def_off[C->ndef] = (uint16_t)C->ndef_w; C->def_len[C->ndef] = (uint16_t)len; C->def_res[C->ndef] = x[2];
        memcpy(C->def_w + C->ndef_w, x, len * 4);
        C->ndef_w += (int)len; C->ndef++;
        C->is_pdep[x[2]] = 1;
    } else {
        sb_raw(C->O, x, len);
    }
}

uint32_t *vka_memu_shuffle_lds(const uint32_t *w, size_t nw, uint32_t shared_max, uint32_t sg_min, size_t *out_nw, uint32_t *added_bytes, char *err, size_t errn) {
    mod_t m; bld_t B; memset(&B, 0, sizeof B); sb_t A = {0}, O = {0};
    uint8_t *exch = NULL, *has_dec = NULL, *inlinable = NULL;
    size_t *fn_start = NULL, *fn_end = NULL;
    struct { uint32_t caller, callee; } *edges = NULL; size_t nedges = 0, cap_edges = 0;
    sctx_t C; memset(&C, 0, sizeof C);
    err[0] = 0; if (added_bytes) *added_bytes = 0;
    if (!mod_read(&m, w, nw, err, errn)) { mod_free(&m); return NULL; }
    if (m.model != EMGLCompute) goto nope;
    uint32_t lx = m.local[0] ? m.local[0] : 1u, ly = m.local[1] ? m.local[1] : 1u, lz = m.local[2] ? m.local[2] : 1u;
    uint64_t th64 = (uint64_t)lx * ly * lz;
    if (!th64 || th64 > 65536u) goto nope;
    int single_sg = sg_min > 0 && th64 <= sg_min;
    uint32_t words = single_sg ? (uint32_t)th64 : (((uint32_t)th64 + 127u) / 128u) * 128u;
    uint32_t used = 0;
    if (!workgroup_bytes(&m, &used)) goto nope;
    uint32_t nrows = ((uint64_t)used + 16u * words <= shared_max) ? 4u : 2u;
    uint32_t add_b = 4u * nrows * words;
    if ((uint64_t)used + add_b > shared_max) goto nope;

    // Pass 1: find eligible 32-bit subgroup shuffles, callers, and single-block leaf shuffle helpers eligible for inlining
    exch = calloc(m.bound, 1); has_dec = calloc(m.bound, 1); inlinable = calloc(m.bound, 1);
    fn_start = calloc(m.bound, sizeof *fn_start); fn_end = calloc(m.bound, sizeof *fn_end);
    if (!exch || !has_dec || !inlinable || !fn_start || !fn_end) FAIL("out of memory");
    for (size_t i = 5; i < m.first_fn;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        if ((op == OpDecorate || op == OpDecorateId || op == OpDecorateString) && len >= 2 && x[1] < m.bound) has_dec[x[1]] = 1;
        i += len;
    }
    uint32_t nshuf = 0, cur_fn = 0;
    int h_bad = 0, h_lbl = 0, h_shuf = 0, h_parm = 0, h_ins = 0, h_ret_seen = 0;
    for (size_t i = m.first_fn; i < m.n;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        if (op == OpFunction && len >= 3 && x[2] < m.bound) {
            cur_fn = x[2]; fn_start[cur_fn] = i + len;
            h_bad = (cur_fn == m.entry); h_lbl = 0; h_shuf = 0; h_parm = 0; h_ins = 0; h_ret_seen = 0;
        } else if (op == OpFunctionEnd) {
            if (cur_fn) {
                fn_end[cur_fn] = i;
                if (!h_bad && h_shuf >= 1 && h_lbl == 1 && h_ret_seen && h_ins <= 128 && h_parm <= 16) inlinable[cur_fn] = 1;
            }
            cur_fn = 0;
        } else if (cur_fn) {
            h_ins++;
            if (h_ret_seen || len > 16) h_bad = 1;
            if (op == OpLabel) h_lbl++;
            else if (op == OpFunctionParameter) { h_parm++; if (len >= 3 && x[2] < m.bound && has_dec[x[2]]) h_bad = 1; }
            else {
                if (!no_result(op) && len >= 3 && x[2] < m.bound && has_dec[x[2]]) h_bad = 1;
                if (op == OpGroupNonUniformShuffle) {
                    if (shuf_ok(&m, x, len, m.rtype, m.bound)) { nshuf++; h_shuf++; exch[cur_fn] = 1; }
                    else h_bad = 1;
                } else if (op == OpReturn || op == OpReturnValue) {
                    h_ret_seen = 1;
                } else if (op == OpVariable || op == OpControlBarrier || op == OpMemoryBarrier || op == OpPhi
                           || op == OpSelectionMerge || op == OpLoopMerge || op == OpBranch || op == OpBranchConditional
                           || op == OpSwitch || op == OpKill || op == OpUnreachable || op == OpTerminateInvocation) {
                    h_bad = 1;
                } else if (op == OpFunctionCall && len >= 4 && x[3] < m.bound) {
                    h_bad = 1;
                    if (nedges == cap_edges) {
                        size_t nc = cap_edges ? cap_edges * 2 : 64;
                        void *p = realloc(edges, nc * sizeof *edges); if (!p) FAIL("out of memory");
                        edges = p; cap_edges = nc;
                    }
                    edges[nedges].caller = cur_fn; edges[nedges].callee = x[3]; nedges++;
                }
            }
        }
        i += len;
    }
    if (!nshuf) goto nope;
    for (int chg = 1; chg;) {
        chg = 0;
        for (size_t k = 0; k < nedges; k++) if (exch[edges[k].callee] && !exch[edges[k].caller]) { exch[edges[k].caller] = 1; chg = 1; }
    }

    // Existing capability and subgroup built-in input variables
    int has_cap_gnu = 0; size_t last_cap = 0;
    uint32_t sgid_var = 0, sgid_ty = 0, sgsz_var = 0, sgsz_ty = 0, sgl_var = 0, sgl_ty = 0;
    for (size_t i = 5; i < m.first_fn;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        if (op == OpCapability) { last_cap = i; if (len >= 2 && x[1] == CapGroupNonUniform) has_cap_gnu = 1; }
        else if (op == OpVariable && len >= 4 && x[3] == SCInput && x[2] < m.bound) {
            uint32_t id = x[2], pe = ptr_pointee(&m, x[1], NULL);
            int32_t bi = m.bi[id];
            if (bi == BISubgroupId) { sgid_var = id; sgid_ty = pe; }
            else if (bi == BISubgroupSize) { sgsz_var = id; sgsz_ty = pe; }
            else if (bi == BISubgroupLocalInvocationId) { sgl_var = id; sgl_ty = pe; }
        }
        i += len;
    }
    if ((!single_sg && ((sgid_var && scalar_kind(&m, sgid_ty) != 'u' && scalar_kind(&m, sgid_ty) != 'i')
                        || (sgsz_var && scalar_kind(&m, sgsz_ty) != 'u' && scalar_kind(&m, sgsz_ty) != 'i')))
        || (sgl_var && scalar_kind(&m, sgl_ty) != 'u' && scalar_kind(&m, sgl_ty) != 'i')) goto nope;

    // New types, constants, workgroup scratch array (nrows alternating rows), and any missing subgroup built-ins
    B.m = &m; B.next = m.bound;
    B.t_u32 = ty(&B, OpTypeInt, 32, 0, 0, 2);
    uint32_t c_tot = cu(&B, nrows * words), c_scope_sg = cu(&B, 3u), c_sem_wg = cu(&B, 0x108u);
    uint32_t row_base_c[SHUF_MAX_ROWS] = {0};
    for (uint32_t r = 1; r < nrows; r++) row_base_c[r] = cu(&B, r * words);
    uint32_t t_arr = ty(&B, OpTypeArray, B.t_u32, c_tot, 0, 2);
    uint32_t p_arr = ptr(&B, SCWorkgroup, t_arr), p_wg_u32 = ptr(&B, SCWorkgroup, B.t_u32);
    uint32_t xs = gvar(&B, p_arr, SCWorkgroup);
    uint32_t add_ifc[4] = {0}; int nadd = 0;
    if (m.w[1] >= 0x00010400u) add_ifc[nadd++] = xs;
    {
        uint32_t p_in_u32 = (!sgl_var || (!single_sg && (!sgid_var || !sgsz_var))) ? ptr(&B, SCInput, B.t_u32) : 0;
        if (!single_sg && !sgid_var) { sgid_var = gvar(&B, p_in_u32, SCInput); sgid_ty = B.t_u32; INS(&A, OpDecorate, sgid_var, DecBuiltIn, BISubgroupId); add_ifc[nadd++] = sgid_var; }
        if (!single_sg && !sgsz_var) { sgsz_var = gvar(&B, p_in_u32, SCInput); sgsz_ty = B.t_u32; INS(&A, OpDecorate, sgsz_var, DecBuiltIn, BISubgroupSize); add_ifc[nadd++] = sgsz_var; }
        if (!sgl_var) { sgl_var = gvar(&B, p_in_u32, SCInput); sgl_ty = B.t_u32; INS(&A, OpDecorate, sgl_var, DecBuiltIn, BISubgroupLocalInvocationId); add_ifc[nadd++] = sgl_var; }
    }

    // Header and declarations
    sb_raw(&O, m.w, 5);
    int cap_done = has_cap_gnu;
    for (size_t i = 5; i < m.first_fn;) {
        size_t pos = i;
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        i += len;
        if (!cap_done && !last_cap && op != OpCapability) { INS(&O, OpCapability, CapGroupNonUniform); cap_done = 1; }
        if (pos == m.ep && op == OpEntryPoint && nadd) {
            size_t sw = strlen((const char *)(x + 3)) / 4 + 1;
            uint32_t *ifc = malloc((len + 8) * 4); if (!ifc) FAIL("out of memory");
            uint32_t ni = 0;
            for (size_t k = 3 + sw; k < len; k++) ifc[ni++] = x[k];
            for (int k = 0; k < nadd; k++) { int dup = 0; for (uint32_t j = 0; j < ni; j++) dup |= ifc[j] == add_ifc[k]; if (!dup) ifc[ni++] = add_ifc[k]; }
            sb_str_ins(&O, OpEntryPoint, x + 1, 2, (const char *)(x + 3), ifc, ni);
            free(ifc);
            continue;
        }
        if (A.n && (op == OpTypeFunction || type_decl(op) || op == OpConstant || op == OpVariable || (op >= 41 && op <= 52) || op == OpUndef || op == OpLine || op == OpNoLine || op == OpExtInst)) {
            sb_raw(&O, A.w, A.n); A.n = 0;
        }
        sb_raw(&O, x, len);
        if (!cap_done && pos == last_cap) { INS(&O, OpCapability, CapGroupNonUniform); cap_done = 1; }
    }
    if (A.n) { sb_raw(&O, A.w, A.n); A.n = 0; }
    size_t tpos = O.n;

    // Pass 2: rewrite eligible shuffles in function bodies with single-block leaf inlining, up to 4 LDS rows, and batched subgroup barriers
    C.m = &m; C.B = &B; C.O = &O; C.f = (fn_t){&B, &O}; C.gen = 1;
    C.xs = xs; C.p_wg_u32 = p_wg_u32; C.sgid_var = sgid_var; C.sgid_ty = sgid_ty; C.sgsz_var = sgsz_var; C.sgsz_ty = sgsz_ty;
    C.sgl_var = sgl_var; C.sgl_ty = sgl_ty; C.c_scope_sg = c_scope_sg; C.c_sem_wg = c_sem_wg; C.nrows = nrows; C.single_sg = single_sg;
    memcpy(C.row_base_c, row_base_c, sizeof row_base_c);
    if (!sctx_grow(&C, m.bound + 256)) FAIL("out of memory");
    memcpy(C.rtype, m.rtype, (size_t)m.bound * 4);

    for (size_t i = m.first_fn; i < m.n;) {
        uint32_t op = m.w[i] & 0xffff, len = m.w[i] >> 16; const uint32_t *x = m.w + i;
        i += len;
        if (op == OpFunctionCall && len >= 4 && x[3] < m.bound && inlinable[x[3]]) {
            uint32_t callee = x[3], call_rt = x[1], call_res = x[2];
            imap_ent imap[160];
            int nimap = 0, pidx = 0, narg = (int)(len - 4);
            for (size_t h = fn_start[callee]; h < fn_end[callee];) {
                uint32_t hop = m.w[h] & 0xffff, hlen = m.w[h] >> 16; const uint32_t *hx = m.w + h;
                h += hlen;
                if (hop == OpFunctionParameter) {
                    if (pidx < narg && nimap < 160) { imap[nimap].old_id = hx[2]; imap[nimap].new_id = x[4 + pidx]; nimap++; }
                    pidx++;
                    continue;
                }
                if (hop == OpLabel || hop == OpReturn) continue;
                if (hop == OpReturnValue) {
                    if (!sctx_grow(&C, call_res + 1)) FAIL("out of memory");
                    C.rtype[call_res] = call_rt;
                    uint32_t copy[4] = {4u << 16 | OpCopyObject, call_rt, call_res, imap_get(imap, nimap, hx[1])};
                    sctx_emit(&C, copy, 4, exch);
                    continue;
                }
                uint32_t buf[16];
                buf[0] = hx[0];
                if (!no_result(hop)) {
                    uint32_t nid = B.next++;
                    if (!sctx_grow(&C, nid + 1)) FAIL("out of memory");
                    C.rtype[nid] = hx[1];
                    if (nimap < 160) { imap[nimap].old_id = hx[2]; imap[nimap].new_id = nid; nimap++; }
                    buf[1] = hx[1]; buf[2] = nid;
                    uint32_t k0 = (hop == OpExtInst) ? 5u : 3u;
                    uint32_t k1 = (hop == OpCompositeExtract) ? 4u : (hop == OpCompositeInsert || hop == OpVectorShuffle) ? 5u : hlen;
                    if (k1 > hlen) k1 = hlen;
                    for (uint32_t k = 3; k < hlen; k++) buf[k] = (k >= k0 && k < k1) ? imap_get(imap, nimap, hx[k]) : hx[k];
                } else {
                    uint32_t k1 = (hop == OpStore && hlen > 3) ? 3u : hlen;
                    for (uint32_t k = 1; k < hlen; k++) buf[k] = k < k1 ? imap_get(imap, nimap, hx[k]) : hx[k];
                }
                sctx_emit(&C, buf, hlen, exch);
            }
            continue;
        }
        sctx_emit(&C, x, len, exch);
    }

    if (B.T.oom || O.oom || A.oom || C.oom) FAIL("out of memory");
    {
        uint32_t *o = malloc((O.n + B.T.n) * 4); if (!o) FAIL("out of memory");
        memcpy(o, O.w, tpos * 4); memcpy(o + tpos, B.T.w, B.T.n * 4); memcpy(o + tpos + B.T.n, O.w + tpos, (O.n - tpos) * 4);
        o[3] = B.next; *out_nw = O.n + B.T.n;
        if (added_bytes) *added_bytes = add_b;
        free(O.w); free(A.w); free(B.T.w); free(exch); free(has_dec); free(inlinable); free(fn_start); free(fn_end); free(edges);
        free(C.canon); free(C.fvar_val); free(C.fvar_gen); free(C.rtype); free(C.is_fvar); free(C.is_pdep); mod_free(&m);
        return o;
    }
nope:
fail:
    free(O.w); free(A.w); free(B.T.w); free(exch); free(has_dec); free(inlinable); free(fn_start); free(fn_end); free(edges);
    free(C.canon); free(C.fvar_val); free(C.fvar_gen); free(C.rtype); free(C.is_fvar); free(C.is_pdep); mod_free(&m);
    return NULL;
}
