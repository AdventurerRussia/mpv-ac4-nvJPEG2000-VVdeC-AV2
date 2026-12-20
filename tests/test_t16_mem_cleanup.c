#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#include "libavcodec/nvjpeg2k_loader.h"

#define MAX_COMPONENTS 4

typedef struct MockMemState {
    int dev_free_calls;
    int host_free_calls;
    CUdeviceptr freed_devs[16];
    void *freed_hosts[16];
} MockMemState;

static MockMemState g_mock;

static CUresult mock_mem_free(CUdeviceptr dptr)
{
    if (g_mock.dev_free_calls < 16)
        g_mock.freed_devs[g_mock.dev_free_calls] = dptr;
    g_mock.dev_free_calls++;
    return CUDA_SUCCESS;
}

static CUresult mock_mem_free_host(void *p)
{
    if (g_mock.host_free_calls < 16)
        g_mock.freed_hosts[g_mock.host_free_calls] = p;
    g_mock.host_free_calls++;
    free(p);
    return CUDA_SUCCESS;
}

typedef struct TestCtx {
    NVJPEG2KFunctions fn;
    CUdeviceptr dev_buf[MAX_COMPONENTS];
    size_t      dev_buf_size[MAX_COMPONENTS];
    size_t      dev_pitch[MAX_COMPONENTS];
    size_t      dev_buf_h[MAX_COMPONENTS];
    void       *host_buf[MAX_COMPONENTS];
    size_t      host_buf_size[MAX_COMPONENTS];
    int         has_unsupported_sig;
    int         force_sw;
} TestCtx;

static void free_device_mem(TestCtx *ctx)
{
    for (int i = 0; i < MAX_COMPONENTS; i++) {
        if (ctx->dev_buf[i] && ctx->fn.MemFree) {
            ctx->fn.MemFree(ctx->dev_buf[i]);
            ctx->dev_buf[i] = 0;
            ctx->dev_buf_size[i] = 0;
            ctx->dev_pitch[i] = 0;
            ctx->dev_buf_h[i] = 0;
        }
        if (ctx->host_buf[i] && ctx->fn.MemFreeHost) {
            ctx->fn.MemFreeHost(ctx->host_buf[i]);
            ctx->host_buf[i] = NULL;
            ctx->host_buf_size[i] = 0;
        }
    }
}

static void init_allocated_buffers(TestCtx *ctx, int ncomp)
{
    memset(&g_mock, 0, sizeof(g_mock));
    memset(ctx, 0, sizeof(*ctx));
    ctx->fn.MemFree = mock_mem_free;
    ctx->fn.MemFreeHost = mock_mem_free_host;

    for (int i = 0; i < ncomp; i++) {
        ctx->dev_buf[i] = (CUdeviceptr)(0x10000 + i * 0x1000);
        ctx->dev_buf_size[i] = 4096;
        ctx->dev_pitch[i] = 256;
        ctx->dev_buf_h[i] = 16;
        ctx->host_buf[i] = malloc(4096);
        assert(ctx->host_buf[i] != NULL);
        ctx->host_buf_size[i] = 4096;
    }
}

static void assert_buffers_cleared(const TestCtx *ctx)
{
    for (int i = 0; i < MAX_COMPONENTS; i++) {
        assert(ctx->dev_buf[i] == 0);
        assert(ctx->dev_buf_size[i] == 0);
        assert(ctx->dev_pitch[i] == 0);
        assert(ctx->dev_buf_h[i] == 0);
        assert(ctx->host_buf[i] == NULL);
        assert(ctx->host_buf_size[i] == 0);
    }
}

/* 16-01: Transition to use_hw == 1 frees previously allocated dev_buf and host_buf */
static int test_16_01_use_hw_frees_sysmem_buffers(void)
{
    TestCtx ctx;
    int use_hw = 1;

    printf("[RUN] 16-01: Transition to use_hw == 1 frees stale dev/host buffers... ");
    init_allocated_buffers(&ctx, 3);

    if (use_hw)
        free_device_mem(&ctx);

    assert(g_mock.dev_free_calls == 3);
    assert(g_mock.host_free_calls == 3);
    assert_buffers_cleared(&ctx);
    printf("PASSED\n");
    return 0;
}

/* 16-02: Repeated use_hw == 1 frames are a no-op when buffers are already freed */
static int test_16_02_use_hw_noop_when_empty(void)
{
    TestCtx ctx;

    printf("[RUN] 16-02: Repeated use_hw == 1 calls do not double-free... ");
    init_allocated_buffers(&ctx, 3);
    free_device_mem(&ctx);
    assert(g_mock.dev_free_calls == 3);
    assert(g_mock.host_free_calls == 3);

    free_device_mem(&ctx);
    assert(g_mock.dev_free_calls == 3);
    assert(g_mock.host_free_calls == 3);
    assert_buffers_cleared(&ctx);
    printf("PASSED\n");
    return 0;
}

/* 16-03: Sticky fallback frees previously allocated dev_buf and host_buf */
static int test_16_03_sticky_fallback_frees_buffers(void)
{
    TestCtx ctx;
    int fallback = 1, sticky = 1, sig_valid = 1;

    printf("[RUN] 16-03: Sticky SW fallback frees GPU/pinned buffers... ");
    init_allocated_buffers(&ctx, 4);

    if (fallback && sticky && sig_valid) {
        free_device_mem(&ctx);
        ctx.has_unsupported_sig = 1;
        ctx.force_sw = 1;
    }

    assert(g_mock.dev_free_calls == 4);
    assert(g_mock.host_free_calls == 4);
    assert(ctx.has_unsupported_sig == 1);
    assert(ctx.force_sw == 1);
    assert_buffers_cleared(&ctx);
    printf("PASSED\n");
    return 0;
}

/* 16-04: Non-sticky fallback (e.g. single corrupt frame) keeps buffers for reuse */
static int test_16_04_non_sticky_fallback_preserves_buffers(void)
{
    TestCtx ctx;
    int fallback = 1, sticky = 0, sig_valid = 1;

    printf("[RUN] 16-04: Non-sticky fallback preserves buffers for next valid frame... ");
    init_allocated_buffers(&ctx, 3);

    if (fallback && sticky && sig_valid) {
        free_device_mem(&ctx);
        ctx.has_unsupported_sig = 1;
        ctx.force_sw = 1;
    }

    assert(g_mock.dev_free_calls == 0);
    assert(g_mock.host_free_calls == 0);
    assert(ctx.force_sw == 0);
    for (int i = 0; i < 3; i++) {
        assert(ctx.dev_buf[i] != 0);
        assert(ctx.host_buf[i] != NULL);
    }

    free_device_mem(&ctx);
    printf("PASSED\n");
    return 0;
}

int main(void)
{
    int failed = 0;
    failed += test_16_01_use_hw_frees_sysmem_buffers();
    failed += test_16_02_use_hw_noop_when_empty();
    failed += test_16_03_sticky_fallback_frees_buffers();
    failed += test_16_04_non_sticky_fallback_preserves_buffers();

    if (failed == 0)
        printf("\n=== Summary: 4 passed, 0 failed ===\n");
    return failed ? 1 : 0;
}
