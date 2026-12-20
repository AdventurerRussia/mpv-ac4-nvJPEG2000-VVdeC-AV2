#include <stdio.h>
#include <assert.h>

typedef struct MockAVCodecContext {
    int extra_hw_frames;
} MockAVCodecContext;

static int nvjpeg2k_compute_pool_size(const MockAVCodecContext *avctx, int hw_pool_size)
{
    if (hw_pool_size > 0)
        return hw_pool_size;
    return 2 + (avctx->extra_hw_frames > 0 ? avctx->extra_hw_frames : 0);
}

static int test_18_01_default_pool_size(void)
{
    MockAVCodecContext avctx = { .extra_hw_frames = 0 };
    printf("[RUN] 18-01: Default pool size is 2 (down from 4)... ");
    assert(nvjpeg2k_compute_pool_size(&avctx, 0) == 2);
    avctx.extra_hw_frames = -1;
    assert(nvjpeg2k_compute_pool_size(&avctx, 0) == 2);
    printf("PASSED\n");
    return 0;
}

static int test_18_02_extra_hw_frames(void)
{
    MockAVCodecContext avctx = { .extra_hw_frames = 3 };
    printf("[RUN] 18-02: extra_hw_frames adds to base pool size... ");
    assert(nvjpeg2k_compute_pool_size(&avctx, 0) == 5);
    printf("PASSED\n");
    return 0;
}

static int test_18_03_explicit_hw_pool_size_override(void)
{
    MockAVCodecContext avctx = { .extra_hw_frames = 3 };
    printf("[RUN] 18-03: Explicit hw_pool_size overrides auto calculation... ");
    assert(nvjpeg2k_compute_pool_size(&avctx, 6) == 6);
    assert(nvjpeg2k_compute_pool_size(&avctx, 1) == 1);
    printf("PASSED\n");
    return 0;
}

int main(void)
{
    int failed = 0;
    failed += test_18_01_default_pool_size();
    failed += test_18_02_extra_hw_frames();
    failed += test_18_03_explicit_hw_pool_size_override();

    if (failed == 0)
        printf("\n=== Summary: 3 passed, 0 failed ===\n");
    return failed ? 1 : 0;
}
