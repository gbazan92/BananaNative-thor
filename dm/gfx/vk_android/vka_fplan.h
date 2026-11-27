// F5 tiled-GPU frame planner (pure state machine, no Vulkan headers): tested by dm/host/tests/t_android_fplan.c.
// Tracks render-pass attachment writes whose end-of-pass barrier was deferred (VKFP_BAR), deciding the narrowest Vulkan barrier needed when a later render pass, draw,
// compute dispatch, transfer, or submission end consumes those attachments:
// - disjoint render passes that neither share attachments nor sample pending ones need no barrier between them;
// - a pass reusing a pending attachment needs only an attachment-to-attachment barrier (VKFP_B_ATT), never ALL_COMMANDS / UCHE flush;
// - a draw sampling a pending attachment (or using the bindless texture pool while attachments are pending) needs only a narrow graphics barrier (VKFP_B_GFX);
// - a compute dispatch needs only an attachment-to-compute barrier (VKFP_B_COMP);
// - a full barrier (vka_barrier, e.g. ub_flush's trailing barrier) absorbs pending attachments for free (b_merged);
// - any other work (copies, clears, blits, submission / chunk end) settles with VKFP_B_ALL.
// DM_VK_FPLAN (live bitmask, default 7): bit 1 = deferred/narrow RP-end barriers, bit 2 = look-ahead STORE_OP_DONT_CARE, bit 4 = memu look-ahead crosses OP_SIGNAL_EVENT.
#ifndef VKA_FPLAN_H
#define VKA_FPLAN_H
#include <stdint.h>
#include <string.h>
#include "vka_gbar.h"

enum { VKFP_BAR = 1, VKFP_STORE_DC = 2, VKFP_MEMU_EVENT = 4, VKFP_DEFAULT = 7 };
enum { VKFP_MAX = 32 };
enum { VKFP_FL_COLOR = 1, VKFP_FL_DS = 2 };
enum { VKFP_NONE = 0, VKFP_B_ATT = 1, VKFP_B_GFX = 2, VKFP_B_COMP = 3, VKFP_B_ALL = 4 };
// Extra command kind passed only inside vka_gbar.c for vkCmdBeginRendering / vkCmdBeginRenderPass
enum { VKFP_C_BEGIN_RP = 16 };

typedef struct {
    uint64_t serial[VKFP_MAX];
    uint8_t flags[VKFP_MAX];
    int n;
    uint8_t mask;   // union of flags[]
} vkfp;

typedef struct {
    uint64_t rp_defer;
    uint64_t b_att;
    uint64_t b_gfx;
    uint64_t b_comp;
    uint64_t b_all;
    uint64_t b_merged;
    uint64_t b_ub_war;
    uint64_t late_split;
    uint64_t store_dc_c;
    uint64_t store_dc_d;
} vkfp_stats;

static inline void vkfp_reset(vkfp *f) { f->n = 0; f->mask = 0; }

static inline int vkfp_has(const vkfp *f, uint64_t serial) {
    if (!serial) return 0;
    for (int i = 0; i < f->n; i++) if (f->serial[i] == serial) return 1;
    return 0;
}

static inline int vkfp_add_one(vkfp *f, uint64_t serial, uint8_t fl) {
    if (!serial || !fl) return 1;
    for (int i = 0; i < f->n; i++) {
        if (f->serial[i] == serial) { f->flags[i] |= fl; f->mask |= fl; return 1; }
    }
    if (f->n >= VKFP_MAX) return 0;
    f->serial[f->n] = serial; f->flags[f->n] = fl; f->n++; f->mask |= fl;
    return 1;
}

// Called when a render pass without shader writes ends and its barrier is deferred.
// Returns VKFP_B_ALL (with *src_mask set) if the pending table would overflow and must be settled first; the new attachments are recorded either way.
static inline int vkfp_on_rp_end(vkfp *f, const uint64_t *cser, int nc, uint64_t dser, int dw, vkfp_stats *st, uint8_t *src_mask) {
    int bar = VKFP_NONE;
    if (src_mask) *src_mask = 0;
    int need = 0;
    for (int i = 0; i < nc; i++) if (cser[i] && !vkfp_has(f, cser[i])) need++;
    if (dser && dw && !vkfp_has(f, dser)) need++;
    if (f->n + need > VKFP_MAX) {
        bar = VKFP_B_ALL;
        if (src_mask) *src_mask = f->mask;
        if (st) st->b_all++;
        vkfp_reset(f);
    }
    int added = 0;
    for (int i = 0; i < nc; i++) if (cser[i]) { vkfp_add_one(f, cser[i], VKFP_FL_COLOR); added = 1; }
    if (dser && dw) { vkfp_add_one(f, dser, VKFP_FL_DS); added = 1; }
    if (added && st) st->rp_defer++;
    return bar;
}

// Called when a full ALL_COMMANDS barrier runs: absorbs any pending attachment writes at zero extra cost.
static inline void vkfp_on_full(vkfp *f, vkfp_stats *st) {
    if (f->n) { if (st) st->b_merged++; vkfp_reset(f); }
}

// Called before a draw (when f->n > 0) to check sampled textures / bindless pool against pending attachments.
// Returns VKFP_B_GFX (and sets *need_rp_end if rp_open) or VKFP_NONE.
static inline int vkfp_on_draw_sample(vkfp *f, const uint64_t *samp, int nsamp, int any_pool, int rp_open, int *need_rp_end, vkfp_stats *st, uint8_t *src_mask) {
    if (need_rp_end) *need_rp_end = 0;
    if (src_mask) *src_mask = 0;
    if (!f->n) return VKFP_NONE;
    int hit = any_pool != 0;
    for (int i = 0; i < nsamp && !hit; i++) if (vkfp_has(f, samp[i])) hit = 1;
    if (!hit) return VKFP_NONE;
    if (need_rp_end && rp_open) { *need_rp_end = 1; if (st) st->late_split++; }
    if (src_mask) *src_mask = f->mask;
    if (st) st->b_gfx++;
    vkfp_reset(f);
    return VKFP_B_GFX;
}

// Called right before opening a new render pass over attachments att[0..natt-1].
// Returns VKFP_B_ATT if any attachment overlaps pending writes, else VKFP_NONE (disjoint passes overlap freely).
static inline int vkfp_on_rp_begin(vkfp *f, const uint64_t *att, int natt, vkfp_stats *st, uint8_t *src_mask) {
    if (src_mask) *src_mask = 0;
    if (!f->n) return VKFP_NONE;
    int hit = 0;
    for (int i = 0; i < natt && !hit; i++) if (vkfp_has(f, att[i])) hit = 1;
    if (!hit) return VKFP_NONE;
    if (src_mask) *src_mask = f->mask;
    if (st) st->b_att++;
    vkfp_reset(f);
    return VKFP_B_ATT;
}

// Called from vka_gbar.c before non-draw GPU commands.
static inline int vkfp_on_cmd(vkfp *f, int kind, int rp_checked, int in_ub, vkfp_stats *st, uint8_t *src_mask) {
    if (src_mask) *src_mask = 0;
    if (!f->n) return VKFP_NONE;
    if (kind == VKGB_C_FULL) { if (st) st->b_merged++; vkfp_reset(f); return VKFP_NONE; }
    if (kind == VKGB_C_STATE) return VKFP_NONE;
    if (in_ub) return VKFP_NONE;
    if (kind == VKFP_C_BEGIN_RP && rp_checked) return VKFP_NONE;
    *src_mask = f->mask;
    vkfp_reset(f);
    if (kind == VKGB_C_DISPATCH || kind == VKGB_C_DISPATCH_IND) { if (st) st->b_comp++; return VKFP_B_COMP; }
    if (st) st->b_all++;
    return VKFP_B_ALL;
}
#endif
