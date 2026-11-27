// Unit tests for F5 tiled-GPU frame planner (dm/gfx/vk_android/vka_fplan.h)
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_fplan.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    vkfp f; vkfp_stats st; uint8_t sm = 0; int split = 0;
    memset(&st, 0, sizeof st);
    vkfp_reset(&f);

    // 1. Disjoint passes accumulate with zero barriers
    uint64_t c1[] = {101};
    CHECK(vkfp_on_rp_end(&f, c1, 1, 201, 1, &st, &sm) == VKFP_NONE, "pass 1 deferred");
    CHECK(f.n == 2 && f.mask == (VKFP_FL_COLOR | VKFP_FL_DS), "2 pending attachments");
    uint64_t att2[] = {102, 202};
    CHECK(vkfp_on_rp_begin(&f, att2, 2, &st, &sm) == VKFP_NONE, "disjoint pass 2 needs no barrier");
    uint64_t c2[] = {102};
    CHECK(vkfp_on_rp_end(&f, c2, 1, 202, 0, &st, &sm) == VKFP_NONE, "pass 2 deferred (depth not written)");
    CHECK(f.n == 3 && !vkfp_has(&f, 202), "unwritten depth not tracked");

    // 2. Reopening same attachment emits narrow VKFP_B_ATT and clears pending
    uint64_t att3[] = {101, 203};
    CHECK(vkfp_on_rp_begin(&f, att3, 2, &st, &sm) == VKFP_B_ATT && sm == (VKFP_FL_COLOR | VKFP_FL_DS), "same attachment -> narrow ATT barrier");
    CHECK(f.n == 0 && st.b_att == 1, "pending cleared after ATT barrier");

    // 3. Sampling pending attachment emits VKFP_B_GFX (and marks late_split if pass already open)
    CHECK(vkfp_on_rp_end(&f, c1, 1, 0, 0, &st, &sm) == VKFP_NONE, "pass deferred");
    uint64_t s_miss[] = {999};
    CHECK(vkfp_on_draw_sample(&f, s_miss, 1, 0, 1, &split, &st, &sm) == VKFP_NONE && !split, "sampling unrelated image -> no barrier");
    uint64_t s_hit[] = {101};
    CHECK(vkfp_on_draw_sample(&f, s_hit, 1, 0, 1, &split, &st, &sm) == VKFP_B_GFX && split == 1 && sm == VKFP_FL_COLOR, "sampling pending -> GFX barrier + split");
    CHECK(f.n == 0 && st.b_gfx == 1 && st.late_split == 1, "gfx stats updated");

    // 4. Bindless texture pool triggers VKFP_B_GFX
    CHECK(vkfp_on_rp_end(&f, c1, 1, 0, 0, &st, &sm) == VKFP_NONE, "pass deferred");
    CHECK(vkfp_on_draw_sample(&f, NULL, 0, 1, 0, &split, &st, &sm) == VKFP_B_GFX && !split, "bindless pool -> GFX barrier, no split when pass closed");
    CHECK(f.n == 0 && st.b_gfx == 2, "bindless gfx count");

    // 5. Compute dispatch triggers VKFP_B_COMP
    CHECK(vkfp_on_rp_end(&f, NULL, 0, 201, 1, &st, &sm) == VKFP_NONE, "depth-only pass deferred");
    CHECK(vkfp_on_cmd(&f, VKGB_C_DISPATCH, 0, 0, &st, &sm) == VKFP_B_COMP && sm == VKFP_FL_DS, "compute dispatch -> COMP barrier");
    CHECK(f.n == 0 && st.b_comp == 1, "comp count");

    // 6. Full barrier absorbs pending for free; in_ub skips copy settle; rp_checked skips begin_rp settle
    CHECK(vkfp_on_rp_end(&f, c1, 1, 0, 0, &st, &sm) == VKFP_NONE, "pass deferred");
    CHECK(vkfp_on_cmd(&f, VKGB_C_WORK, 0, 1, &st, &sm) == VKFP_NONE && f.n == 1, "in_ub copy does not settle");
    CHECK(vkfp_on_cmd(&f, VKFP_C_BEGIN_RP, 1, 0, &st, &sm) == VKFP_NONE && f.n == 1, "rp_checked begin_rp does not settle");
    CHECK(vkfp_on_cmd(&f, VKGB_C_FULL, 0, 0, &st, &sm) == VKFP_NONE && f.n == 0 && st.b_merged == 1, "full barrier absorbs pending");

    // 7. Unchecked begin_rp or non-ub work settles with VKFP_B_ALL
    CHECK(vkfp_on_rp_end(&f, c1, 1, 0, 0, &st, &sm) == VKFP_NONE, "pass deferred");
    CHECK(vkfp_on_cmd(&f, VKFP_C_BEGIN_RP, 0, 0, &st, &sm) == VKFP_B_ALL && f.n == 0 && st.b_all == 1, "unchecked begin_rp settles with ALL");

    // 8. Table overflow settles with VKFP_B_ALL and keeps new attachments
    for (uint64_t i = 1; i <= VKFP_MAX; i++) {
        uint64_t a[] = {1000 + i};
        CHECK(vkfp_on_rp_end(&f, a, 1, 0, 0, &st, &sm) == VKFP_NONE, "fill slot %llu", (unsigned long long)i);
    }
    uint64_t ov[] = {9999};
    CHECK(vkfp_on_rp_end(&f, ov, 1, 0, 0, &st, &sm) == VKFP_B_ALL && f.n == 1 && vkfp_has(&f, 9999), "overflow settles then records new");

    printf("t_android_fplan: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
