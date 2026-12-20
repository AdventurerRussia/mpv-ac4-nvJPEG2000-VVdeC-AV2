#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#include "libavcodec/nvjpeg2k_loader.h"

#define AVERROR_EXTERNAL (-1)

typedef struct MockStreamState {
    int create_calls;
    unsigned int last_create_flags;
    int create_fail;

    int destroy_calls;
    CUstream destroyed_stream;

    int decode_calls;
    void *last_decode_stream;

    int dtoh_calls;
    void *last_dtoh_stream;

    int stream_sync_calls;
    CUstream last_sync_stream;
    int stream_sync_fail;

    int ctx_sync_calls;
} MockStreamState;

static MockStreamState g_mock;
static int g_fake_stream_obj = 0x1234;

static CUresult mock_stream_create(CUstream *phStream, unsigned int Flags)
{
    g_mock.create_calls++;
    g_mock.last_create_flags = Flags;
    if (g_mock.create_fail) {
        *phStream = NULL;
        return 2; /* CUDA_ERROR_OUT_OF_MEMORY */
    }
    *phStream = (CUstream)&g_fake_stream_obj;
    return CUDA_SUCCESS;
}

static CUresult mock_stream_destroy(CUstream hStream)
{
    g_mock.destroy_calls++;
    g_mock.destroyed_stream = hStream;
    return CUDA_SUCCESS;
}

static CUresult mock_stream_sync(CUstream hStream)
{
    g_mock.stream_sync_calls++;
    g_mock.last_sync_stream = hStream;
    if (g_mock.stream_sync_fail)
        return 700; /* CUDA_ERROR_ILLEGAL_ADDRESS */
    return CUDA_SUCCESS;
}

static CUresult mock_ctx_sync(void)
{
    g_mock.ctx_sync_calls++;
    return CUDA_SUCCESS;
}

static nvjpeg2kStatus_t mock_decode(nvjpeg2kHandle_t handle,
                                    nvjpeg2kDecodeState_t decode_state,
                                    nvjpeg2kStream_t jpeg_stream,
                                    nvjpeg2kImage_t *destination,
                                    void *cuda_stream)
{
    (void)handle;
    (void)decode_state;
    (void)jpeg_stream;
    (void)destination;
    g_mock.decode_calls++;
    g_mock.last_decode_stream = cuda_stream;
    return NVJPEG2K_STATUS_SUCCESS;
}

static CUresult mock_dtoh(void *dstHost, CUdeviceptr srcDevice,
                          size_t ByteCount, CUstream hStream)
{
    (void)dstHost;
    (void)srcDevice;
    (void)ByteCount;
    g_mock.dtoh_calls++;
    g_mock.last_dtoh_stream = hStream;
    return CUDA_SUCCESS;
}

typedef struct TestStreamCtx {
    NVJPEG2KFunctions fn;
    CUstream cuda_stream;
} TestStreamCtx;

static void init_stream(TestStreamCtx *ctx)
{
    if (ctx->fn.StreamCreateCU && ctx->fn.StreamDestroyCU && ctx->fn.StreamSynchronize) {
        CUresult cr = ctx->fn.StreamCreateCU(&ctx->cuda_stream, CU_STREAM_NON_BLOCKING);
        if (cr != CUDA_SUCCESS)
            ctx->cuda_stream = NULL;
    }
}

static int run_frame_sync(TestStreamCtx *ctx, int use_hw)
{
    nvjpeg2kImage_t img = {0};
    CUresult cr;

    assert(ctx->fn.Decode(NULL, NULL, NULL, &img, ctx->cuda_stream) == NVJPEG2K_STATUS_SUCCESS);
    if (!use_hw) {
        assert(ctx->fn.MemcpyDtoHAsync(NULL, 0, 1024, ctx->cuda_stream) == CUDA_SUCCESS);
    }
    if (ctx->cuda_stream && ctx->fn.StreamSynchronize) {
        cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
        if (cr != CUDA_SUCCESS)
            return AVERROR_EXTERNAL;
    } else {
        cr = ctx->fn.CtxSynchronize();
        if (cr != CUDA_SUCCESS)
            return AVERROR_EXTERNAL;
    }
    return 0;
}

static void close_stream(TestStreamCtx *ctx)
{
    if (ctx->cuda_stream && ctx->fn.StreamDestroyCU) {
        ctx->fn.StreamDestroyCU(ctx->cuda_stream);
        ctx->cuda_stream = NULL;
    }
}

/* 17-01: Dedicated non-blocking stream is used for Decode, DtoH, StreamSynchronize; CtxSynchronize is avoided */
static int test_17_01_dedicated_nonblocking_stream(void)
{
    TestStreamCtx ctx;
    memset(&g_mock, 0, sizeof(g_mock));
    memset(&ctx, 0, sizeof(ctx));

    printf("[RUN] 17-01: Dedicated CU_STREAM_NON_BLOCKING stream path... ");
    ctx.fn.StreamCreateCU = mock_stream_create;
    ctx.fn.StreamDestroyCU = mock_stream_destroy;
    ctx.fn.StreamSynchronize = mock_stream_sync;
    ctx.fn.CtxSynchronize = mock_ctx_sync;
    ctx.fn.Decode = mock_decode;
    ctx.fn.MemcpyDtoHAsync = mock_dtoh;

    init_stream(&ctx);
    assert(g_mock.create_calls == 1);
    assert(g_mock.last_create_flags == CU_STREAM_NON_BLOCKING);
    assert(ctx.cuda_stream == (CUstream)&g_fake_stream_obj);

    assert(run_frame_sync(&ctx, 0) == 0);
    assert(g_mock.decode_calls == 1);
    assert(g_mock.last_decode_stream == ctx.cuda_stream);
    assert(g_mock.dtoh_calls == 1);
    assert(g_mock.last_dtoh_stream == ctx.cuda_stream);
    assert(g_mock.stream_sync_calls == 1);
    assert(g_mock.last_sync_stream == ctx.cuda_stream);
    assert(g_mock.ctx_sync_calls == 0);

    close_stream(&ctx);
    assert(g_mock.destroy_calls == 1);
    assert(g_mock.destroyed_stream == (CUstream)&g_fake_stream_obj);
    assert(ctx.cuda_stream == NULL);
    printf("PASSED\n");
    return 0;
}

/* 17-02: Graceful fallback to default stream + CtxSynchronize if cuStreamCreate fails */
static int test_17_02_fallback_when_stream_create_fails(void)
{
    TestStreamCtx ctx;
    memset(&g_mock, 0, sizeof(g_mock));
    memset(&ctx, 0, sizeof(ctx));

    printf("[RUN] 17-02: Fallback to NULL stream + CtxSynchronize on create failure... ");
    g_mock.create_fail = 1;
    ctx.fn.StreamCreateCU = mock_stream_create;
    ctx.fn.StreamDestroyCU = mock_stream_destroy;
    ctx.fn.StreamSynchronize = mock_stream_sync;
    ctx.fn.CtxSynchronize = mock_ctx_sync;
    ctx.fn.Decode = mock_decode;
    ctx.fn.MemcpyDtoHAsync = mock_dtoh;

    init_stream(&ctx);
    assert(ctx.cuda_stream == NULL);

    assert(run_frame_sync(&ctx, 1) == 0);
    assert(g_mock.last_decode_stream == NULL);
    assert(g_mock.dtoh_calls == 0);
    assert(g_mock.stream_sync_calls == 0);
    assert(g_mock.ctx_sync_calls == 1);

    close_stream(&ctx);
    assert(g_mock.destroy_calls == 0);
    printf("PASSED\n");
    return 0;
}

/* 17-03: StreamSynchronize error propagates as AVERROR_EXTERNAL */
static int test_17_03_stream_sync_error_propagates(void)
{
    TestStreamCtx ctx;
    memset(&g_mock, 0, sizeof(g_mock));
    memset(&ctx, 0, sizeof(ctx));

    printf("[RUN] 17-03: StreamSynchronize error returns AVERROR_EXTERNAL... ");
    ctx.fn.StreamCreateCU = mock_stream_create;
    ctx.fn.StreamDestroyCU = mock_stream_destroy;
    ctx.fn.StreamSynchronize = mock_stream_sync;
    ctx.fn.CtxSynchronize = mock_ctx_sync;
    ctx.fn.Decode = mock_decode;
    ctx.fn.MemcpyDtoHAsync = mock_dtoh;

    init_stream(&ctx);
    g_mock.stream_sync_fail = 1;
    assert(run_frame_sync(&ctx, 1) == AVERROR_EXTERNAL);
    assert(g_mock.stream_sync_calls == 1);
    assert(g_mock.ctx_sync_calls == 0);

    close_stream(&ctx);
    assert(g_mock.destroy_calls == 1);
    printf("PASSED\n");
    return 0;
}

int main(void)
{
    int failed = 0;
    failed += test_17_01_dedicated_nonblocking_stream();
    failed += test_17_02_fallback_when_stream_create_fails();
    failed += test_17_03_stream_sync_error_propagates();

    if (failed == 0)
        printf("\n=== Summary: 3 passed, 0 failed ===\n");
    return failed ? 1 : 0;
}
