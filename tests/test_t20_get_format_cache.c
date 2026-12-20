#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

typedef enum MockPixFmt {
    FMT_NONE = -1,
    FMT_CUDA = 1,
    FMT_GBRP12LE = 2,
    FMT_YUV420P = 3,
} MockPixFmt;

typedef struct MockNegotiationCtx {
    MockPixFmt neg_sw_pix_fmt;
    MockPixFmt neg_selected;
    uint32_t   neg_width;
    uint32_t   neg_height;
    int        neg_valid;
    int        hw_frames_ctx_present;
    int        get_format_calls;
    MockPixFmt next_get_format_result;
} MockNegotiationCtx;

static MockPixFmt mock_ff_get_format(MockNegotiationCtx *ctx)
{
    ctx->get_format_calls++;
    return ctx->next_get_format_result;
}

static MockPixFmt negotiate_step(MockNegotiationCtx *ctx, int hw_mode,
                                 MockPixFmt pix_fmt, uint32_t w, uint32_t h)
{
    if (hw_mode && pix_fmt == FMT_GBRP12LE) {
        MockPixFmt selected;
        int need_neg = !ctx->neg_valid ||
                       ctx->neg_sw_pix_fmt != pix_fmt ||
                       ctx->neg_width != w ||
                       ctx->neg_height != h ||
                       (ctx->neg_selected == FMT_CUDA && !ctx->hw_frames_ctx_present);
        if (need_neg) {
            selected = mock_ff_get_format(ctx);
            ctx->neg_sw_pix_fmt = pix_fmt;
            ctx->neg_selected = selected;
            ctx->neg_width = w;
            ctx->neg_height = h;
            ctx->neg_valid = (selected != FMT_NONE);
            if (selected == FMT_CUDA)
                ctx->hw_frames_ctx_present = 1;
        } else {
            selected = ctx->neg_selected;
        }
        return selected;
    } else {
        ctx->neg_valid = 0;
        return pix_fmt;
    }
}

static int test_20_01_steady_state_caches_result(void)
{
    MockNegotiationCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.next_get_format_result = FMT_CUDA;

    printf("[RUN] 20-01: Steady-state 10 frames call ff_get_format only once... ");
    for (int i = 0; i < 10; i++) {
        MockPixFmt sel = negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080);
        assert(sel == FMT_CUDA);
    }
    assert(ctx.get_format_calls == 1);
    assert(ctx.neg_valid == 1);
    printf("PASSED\n");
    return 0;
}

static int test_20_02_resolution_change_invalidates_cache(void)
{
    MockNegotiationCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.next_get_format_result = FMT_CUDA;

    printf("[RUN] 20-02: Resolution change triggers re-negotiation... ");
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_CUDA);
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_CUDA);
    assert(ctx.get_format_calls == 1);

    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 3840, 2160) == FMT_CUDA);
    assert(ctx.get_format_calls == 2);
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 3840, 2160) == FMT_CUDA);
    assert(ctx.get_format_calls == 2);
    printf("PASSED\n");
    return 0;
}

static int test_20_03_non_hw_switch_resets_cache(void)
{
    MockNegotiationCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.next_get_format_result = FMT_CUDA;

    printf("[RUN] 20-03: Switch to non-hw format and back re-negotiates... ");
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_CUDA);
    assert(ctx.get_format_calls == 1);

    assert(negotiate_step(&ctx, 1, FMT_YUV420P, 1998, 1080) == FMT_YUV420P);
    assert(ctx.neg_valid == 0);

    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_CUDA);
    assert(ctx.get_format_calls == 2);
    printf("PASSED\n");
    return 0;
}

static int test_20_04_missing_hw_frames_ctx_or_none_renegotiates(void)
{
    MockNegotiationCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.next_get_format_result = FMT_NONE;

    printf("[RUN] 20-04: FMT_NONE not cached; dropped hw_frames_ctx re-negotiates... ");
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_NONE);
    assert(ctx.neg_valid == 0);

    ctx.next_get_format_result = FMT_CUDA;
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_CUDA);
    assert(ctx.get_format_calls == 2);

    ctx.hw_frames_ctx_present = 0;
    assert(negotiate_step(&ctx, 1, FMT_GBRP12LE, 1998, 1080) == FMT_CUDA);
    assert(ctx.get_format_calls == 3);
    printf("PASSED\n");
    return 0;
}

int main(void)
{
    int failed = 0;
    failed += test_20_01_steady_state_caches_result();
    failed += test_20_02_resolution_change_invalidates_cache();
    failed += test_20_03_non_hw_switch_resets_cache();
    failed += test_20_04_missing_hw_frames_ctx_or_none_renegotiates();

    if (failed == 0)
        printf("\n=== Summary: 4 passed, 0 failed ===\n");
    return failed ? 1 : 0;
}
