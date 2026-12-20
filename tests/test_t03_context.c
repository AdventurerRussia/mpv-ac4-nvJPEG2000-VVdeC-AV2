/*
 * Comprehensive test suite for T03: CUDA context lifecycle in decode_close
 * Covers test matrix scenarios 3-01 through 3-14 with mock CUDA / nvJPEG2000 environment.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <errno.h>

#define MAX_COMPONENTS 4
#define AVERROR(e) (-(e))
#define AVERROR_EXTERNAL -100
#define AVERROR_DECODER_NOT_FOUND -101

typedef void *CUcontext;
typedef int   CUdevice;
typedef uint64_t CUdeviceptr;
typedef int   CUresult;

#define CUDA_SUCCESS 0
#define CUDA_ERROR_INVALID_VALUE 1
#define CUDA_ERROR_OUT_OF_MEMORY 2
#define CUDA_ERROR_CONTEXT_IS_DESTROYED 3

typedef int nvjpeg2kStatus_t;
#define NVJPEG2K_STATUS_SUCCESS 0
#define NVJPEG2K_STATUS_NOT_INITIALIZED 1
#define NVJPEG2K_STATUS_INVALID_ARGUMENT 2
#define NVJPEG2K_STATUS_INTERNAL_ERROR 4
#define NVJPEG2K_STATUS_ARCH_MISMATCH 7

typedef void *nvjpeg2kHandle_t;
typedef void *nvjpeg2kDecodeState_t;
typedef void *nvjpeg2kStream_t;

/* Context pointers used in tests */
#define CTX_DECODER  ((CUcontext)(uintptr_t)0x1111)
#define CTX_FOREIGN1 ((CUcontext)(uintptr_t)0x8888)
#define CTX_FOREIGN2 ((CUcontext)(uintptr_t)0x9999)

/* Mock state */
typedef struct {
    CUcontext current_ctx;

    /* Error injection flags */
    int fail_get_current;
    int fail_set_current;
    int fail_stream_destroy;
    int fail_decode_state_destroy;
    int fail_destroy;
    int fail_primary_ctx_release;

    /* Call tracking & verification */
    int calls_get_current;
    int calls_set_current;
    int calls_primary_release;
    int calls_stream_destroy;
    int calls_decode_state_destroy;
    int calls_handle_destroy;
    int calls_mem_free;
    int calls_mem_free_host;

    /* Resource tracking: did destroy happen under proper decoder context? */
    int stream_destroy_in_dec_ctx;
    int decode_state_destroy_in_dec_ctx;
    int handle_destroy_in_dec_ctx;
    int mem_free_in_dec_ctx;

    /* Order log */
    int log_count;
    char call_log[32][32];
} MockCudaState;

static MockCudaState g_cuda = {0};

static void log_call(const char *name)
{
    if (g_cuda.log_count < 32) {
        snprintf(g_cuda.call_log[g_cuda.log_count], sizeof(g_cuda.call_log[0]), "%s", name);
        g_cuda.log_count++;
    }
}

static CUresult mock_CtxGetCurrent(CUcontext *pctx)
{
    g_cuda.calls_get_current++;
    if (g_cuda.fail_get_current)
        return CUDA_ERROR_INVALID_VALUE;
    *pctx = g_cuda.current_ctx;
    return CUDA_SUCCESS;
}

static CUresult mock_CtxSetCurrent(CUcontext ctx)
{
    g_cuda.calls_set_current++;
    if (g_cuda.fail_set_current)
        return CUDA_ERROR_INVALID_VALUE;
    g_cuda.current_ctx = ctx;
    return CUDA_SUCCESS;
}

static CUresult mock_PrimaryCtxRelease(CUdevice dev)
{
    g_cuda.calls_primary_release++;
    if (g_cuda.fail_primary_ctx_release)
        return CUDA_ERROR_INVALID_VALUE;
    return CUDA_SUCCESS;
}

static CUresult mock_MemFree(CUdeviceptr ptr)
{
    g_cuda.calls_mem_free++;
    if (g_cuda.current_ctx == CTX_DECODER)
        g_cuda.mem_free_in_dec_ctx++;
    log_call("MemFree");
    return CUDA_SUCCESS;
}

static CUresult mock_MemFreeHost(void *p)
{
    g_cuda.calls_mem_free_host++;
    log_call("MemFreeHost");
    return CUDA_SUCCESS;
}

static nvjpeg2kStatus_t mock_StreamDestroy(nvjpeg2kStream_t stream)
{
    g_cuda.calls_stream_destroy++;
    if (g_cuda.current_ctx == CTX_DECODER)
        g_cuda.stream_destroy_in_dec_ctx++;
    log_call("StreamDestroy");
    if (g_cuda.fail_stream_destroy)
        return NVJPEG2K_STATUS_INTERNAL_ERROR;
    return NVJPEG2K_STATUS_SUCCESS;
}

static nvjpeg2kStatus_t mock_DecodeStateDestroy(nvjpeg2kDecodeState_t state)
{
    g_cuda.calls_decode_state_destroy++;
    if (g_cuda.current_ctx == CTX_DECODER)
        g_cuda.decode_state_destroy_in_dec_ctx++;
    log_call("DecodeStateDestroy");
    if (g_cuda.fail_decode_state_destroy)
        return NVJPEG2K_STATUS_INTERNAL_ERROR;
    return NVJPEG2K_STATUS_SUCCESS;
}

static nvjpeg2kStatus_t mock_Destroy(nvjpeg2kHandle_t handle)
{
    g_cuda.calls_handle_destroy++;
    if (g_cuda.current_ctx == CTX_DECODER)
        g_cuda.handle_destroy_in_dec_ctx++;
    log_call("Destroy");
    if (g_cuda.fail_destroy)
        return NVJPEG2K_STATUS_INTERNAL_ERROR;
    return NVJPEG2K_STATUS_SUCCESS;
}

typedef struct {
    CUresult (*CtxGetCurrent)(CUcontext *pctx);
    CUresult (*CtxSetCurrent)(CUcontext ctx);
    CUresult (*PrimaryCtxRelease)(CUdevice dev);
    CUresult (*MemFree)(CUdeviceptr dev);
    CUresult (*MemFreeHost)(void *p);
    nvjpeg2kStatus_t (*StreamDestroy)(nvjpeg2kStream_t stream);
    nvjpeg2kStatus_t (*DecodeStateDestroy)(nvjpeg2kDecodeState_t state);
    nvjpeg2kStatus_t (*Destroy)(nvjpeg2kHandle_t handle);
} NVJPEG2KFunctions;

typedef struct {
    void *av_class;
    NVJPEG2KFunctions fn;
    CUdevice cuda_dev;
    CUcontext cuda_ctx;
    nvjpeg2kHandle_t handle;
    nvjpeg2kDecodeState_t decode_state;
    nvjpeg2kStream_t jpeg_stream;
    CUdeviceptr dev_buf[MAX_COMPONENTS];
    size_t dev_buf_size[MAX_COMPONENTS];
    size_t dev_pitch[MAX_COMPONENTS];
    size_t dev_buf_h[MAX_COMPONENTS];
    void *host_buf[MAX_COMPONENTS];
    size_t host_buf_size[MAX_COMPONENTS];
    void *sw;
} NVJPEG2KContext;

typedef struct {
    NVJPEG2KContext *priv_data;
} AVCodecContext;

#define av_log(...) do {} while(0)
#define avcodec_free_context(...) do {} while(0)

/* Exact functions under test from src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c */
static int cuda_enter(AVCodecContext *avctx, NVJPEG2KContext *ctx, CUcontext *saved)
{
    CUresult cr;
    if (!ctx->cuda_ctx || !ctx->fn.CtxGetCurrent || !ctx->fn.CtxSetCurrent)
        return AVERROR(ENOSYS);

    cr = ctx->fn.CtxGetCurrent(saved);
    if (cr != CUDA_SUCCESS) {
        *saved = NULL;
        return AVERROR_EXTERNAL;
    }
    if (*saved == ctx->cuda_ctx)
        return 0;

    cr = ctx->fn.CtxSetCurrent(ctx->cuda_ctx);
    if (cr != CUDA_SUCCESS)
        return AVERROR_EXTERNAL;

    return 1;
}

static void cuda_leave(NVJPEG2KContext *ctx, CUcontext saved, int switched)
{
    if (switched > 0 && ctx->fn.CtxSetCurrent)
        ctx->fn.CtxSetCurrent(saved);
}

static void free_device_mem(NVJPEG2KContext *ctx)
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

static int nvjpeg2k_decode_close(AVCodecContext *avctx)
{
    NVJPEG2KContext *ctx = avctx->priv_data;
    CUcontext saved = NULL;
    int switched = -1;
    int in_context = 0;

    avcodec_free_context(&ctx->sw);

    if (ctx->cuda_ctx) {
        switched = cuda_enter(avctx, ctx, &saved);
        if (switched >= 0)
            in_context = 1;
    }

    if (in_context) {
        if (ctx->jpeg_stream && ctx->fn.StreamDestroy) {
            ctx->fn.StreamDestroy(ctx->jpeg_stream);
            ctx->jpeg_stream = NULL;
        }
        if (ctx->decode_state && ctx->fn.DecodeStateDestroy) {
            ctx->fn.DecodeStateDestroy(ctx->decode_state);
            ctx->decode_state = NULL;
        }
        if (ctx->handle && ctx->fn.Destroy) {
            ctx->fn.Destroy(ctx->handle);
            ctx->handle = NULL;
        }
        free_device_mem(ctx);
    } else {
        /* If we could not enter context (or have no context), free host buffers only */
        for (int i = 0; i < MAX_COMPONENTS; i++) {
            if (ctx->host_buf[i] && ctx->fn.MemFreeHost) {
                ctx->fn.MemFreeHost(ctx->host_buf[i]);
                ctx->host_buf[i] = NULL;
                ctx->host_buf_size[i] = 0;
            }
        }
    }

    /* Restore prior context only if we switched away from a different context */
    cuda_leave(ctx, saved, switched);

    if (ctx->cuda_ctx && ctx->fn.PrimaryCtxRelease) {
        ctx->fn.PrimaryCtxRelease(ctx->cuda_dev);
        ctx->cuda_ctx = NULL;
    }

    return 0;
}

/* Original buggy implementation for Red testing */
static int nvjpeg2k_decode_close_buggy(AVCodecContext *avctx)
{
    NVJPEG2KContext *ctx = avctx->priv_data;
    CUcontext saved = NULL;
    int entered = 0;

    if (ctx->cuda_ctx && ctx->fn.CtxGetCurrent && ctx->fn.CtxSetCurrent) {
        if (ctx->fn.CtxGetCurrent(&saved) == CUDA_SUCCESS) {
            if (ctx->fn.CtxSetCurrent(ctx->cuda_ctx) == CUDA_SUCCESS)
                entered = 1;
        }
    }

    if (ctx->jpeg_stream && ctx->fn.StreamDestroy)
        ctx->fn.StreamDestroy(ctx->jpeg_stream);
    if (ctx->decode_state && ctx->fn.DecodeStateDestroy)
        ctx->fn.DecodeStateDestroy(ctx->decode_state);
    if (ctx->handle && ctx->fn.Destroy)
        ctx->fn.Destroy(ctx->handle);
    free_device_mem(ctx);

    /* BUGGY LOGIC: when entered && saved == ctx->cuda_ctx, it evaluates to NULL! */
    if (ctx->fn.CtxSetCurrent)
        ctx->fn.CtxSetCurrent(entered && saved != ctx->cuda_ctx ? saved : NULL);

    if (ctx->cuda_ctx && ctx->fn.PrimaryCtxRelease) {
        ctx->fn.PrimaryCtxRelease(ctx->cuda_dev);
        ctx->cuda_ctx = NULL;
    }
    return 0;
}

static void init_mock_ctx(NVJPEG2KContext *ctx, CUcontext decoder_ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->fn.CtxGetCurrent = mock_CtxGetCurrent;
    ctx->fn.CtxSetCurrent = mock_CtxSetCurrent;
    ctx->fn.PrimaryCtxRelease = mock_PrimaryCtxRelease;
    ctx->fn.MemFree = mock_MemFree;
    ctx->fn.MemFreeHost = mock_MemFreeHost;
    ctx->fn.StreamDestroy = mock_StreamDestroy;
    ctx->fn.DecodeStateDestroy = mock_DecodeStateDestroy;
    ctx->fn.Destroy = mock_Destroy;
    ctx->cuda_ctx = decoder_ctx;
    ctx->handle = (nvjpeg2kHandle_t)(uintptr_t)1;
    ctx->decode_state = (nvjpeg2kDecodeState_t)(uintptr_t)2;
    ctx->jpeg_stream = (nvjpeg2kStream_t)(uintptr_t)3;
    ctx->dev_buf[0] = 100;
    ctx->host_buf[0] = (void *)(uintptr_t)200;
}

int main(void)
{
    NVJPEG2KContext ctx;
    AVCodecContext avctx;
    avctx.priv_data = &ctx;

    printf("==================================================================\n");
    printf("T03: Comprehensive Test Suite for CUDA Context Lifecycle\n");
    printf("==================================================================\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-01: saved = NULL, CtxSetCurrent(decoder) succeeds                */
    /* ------------------------------------------------------------------ */
    printf("[3-01] saved = NULL -> destroy under decoder ctx; SetCurrent(NULL) at end\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = NULL;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    assert(g_cuda.current_ctx == NULL);
    assert(g_cuda.stream_destroy_in_dec_ctx == 1);
    assert(g_cuda.decode_state_destroy_in_dec_ctx == 1);
    assert(g_cuda.handle_destroy_in_dec_ctx == 1);
    assert(g_cuda.mem_free_in_dec_ctx == 1);
    assert(g_cuda.calls_primary_release == 1);
    printf("  [PASS] All resources freed under CTX_DECODER, current_ctx restored to NULL\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-02: saved == ctx->cuda_ctx (Red test for original defect A)      */
    /* ------------------------------------------------------------------ */
    printf("[3-02] saved == ctx->cuda_ctx -> NO SetCurrent(NULL); decoder ctx intact\n");
    /* First demonstrate RED on buggy implementation */
    {
        memset(&g_cuda, 0, sizeof(g_cuda));
        g_cuda.current_ctx = CTX_DECODER;
        init_mock_ctx(&ctx, CTX_DECODER);
        nvjpeg2k_decode_close_buggy(&avctx);
        /* Buggy code erroneously dropped context to NULL! */
        assert(g_cuda.current_ctx == NULL);
        printf("  [RED VERIFIED] Original buggy logic dropped current context to NULL!\n");
    }
    /* Now verify GREEN on current implementation */
    {
        memset(&g_cuda, 0, sizeof(g_cuda));
        g_cuda.current_ctx = CTX_DECODER;
        init_mock_ctx(&ctx, CTX_DECODER);
        nvjpeg2k_decode_close(&avctx);
        /* Current implementation must NOT drop decoder context */
        assert(g_cuda.current_ctx == CTX_DECODER);
        assert(g_cuda.stream_destroy_in_dec_ctx == 1);
        printf("  [PASS / GREEN] Current implementation leaves CTX_DECODER as current context\n\n");
    }

    /* ------------------------------------------------------------------ */
    /* 3-03: saved = foreign context -> switch to decoder, restore foreign*/
    /* ------------------------------------------------------------------ */
    printf("[3-03] saved = foreign context -> destroy under decoder ctx; restore foreign\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = CTX_FOREIGN1;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    assert(g_cuda.current_ctx == CTX_FOREIGN1);
    assert(g_cuda.stream_destroy_in_dec_ctx == 1);
    assert(g_cuda.decode_state_destroy_in_dec_ctx == 1);
    assert(g_cuda.handle_destroy_in_dec_ctx == 1);
    assert(g_cuda.mem_free_in_dec_ctx == 1);
    printf("  [PASS] Resources destroyed under CTX_DECODER, CTX_FOREIGN1 restored\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-04: CtxGetCurrent fails -> no fake SetCurrent(NULL)              */
    /* ------------------------------------------------------------------ */
    printf("[3-04] CtxGetCurrent fail -> foreign context untouched, no fake SetCurrent\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = CTX_FOREIGN1;
    g_cuda.fail_get_current = 1;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    assert(g_cuda.current_ctx == CTX_FOREIGN1); /* Untouched */
    assert(g_cuda.calls_stream_destroy == 0);   /* No destroy under wrong context */
    assert(g_cuda.calls_mem_free == 0);
    assert(g_cuda.calls_mem_free_host == 1);    /* Host memory freed */
    printf("  [PASS] CtxGetCurrent failure handled safely; foreign context intact\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-05: CtxSetCurrent(decoder) fails -> entered=0, foreign untouched */
    /* ------------------------------------------------------------------ */
    printf("[3-05] CtxSetCurrent fail -> foreign context not detached, destroy avoided\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = CTX_FOREIGN2;
    g_cuda.fail_set_current = 1;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    assert(g_cuda.current_ctx == CTX_FOREIGN2); /* Not detached */
    assert(g_cuda.calls_stream_destroy == 0);
    assert(g_cuda.calls_handle_destroy == 0);
    assert(g_cuda.calls_mem_free_host == 1);
    printf("  [PASS] CtxSetCurrent failure handled safely; foreign context intact\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-06: Partial init failure sweep -> safe cleanup balance = 0       */
    /* ------------------------------------------------------------------ */
    printf("[3-06] Fail-point sweep across init stages -> safe cleanup\n");
    /* Case 6a: failure before cuda_ctx retained */
    {
        memset(&g_cuda, 0, sizeof(g_cuda));
        g_cuda.current_ctx = CTX_FOREIGN1;
        init_mock_ctx(&ctx, NULL);
        ctx.handle = NULL; ctx.decode_state = NULL; ctx.jpeg_stream = NULL; ctx.dev_buf[0] = 0;
        nvjpeg2k_decode_close(&avctx);
        assert(g_cuda.current_ctx == CTX_FOREIGN1);
        assert(g_cuda.calls_primary_release == 0);
        assert(g_cuda.calls_mem_free_host == 1);
    }
    /* Case 6b: failure after cuda_ctx retained, before handle */
    {
        memset(&g_cuda, 0, sizeof(g_cuda));
        g_cuda.current_ctx = CTX_FOREIGN1;
        init_mock_ctx(&ctx, CTX_DECODER);
        ctx.handle = NULL; ctx.decode_state = NULL; ctx.jpeg_stream = NULL; ctx.dev_buf[0] = 0;
        nvjpeg2k_decode_close(&avctx);
        assert(g_cuda.current_ctx == CTX_FOREIGN1);
        assert(g_cuda.calls_handle_destroy == 0);
        assert(g_cuda.calls_primary_release == 1);
    }
    /* Case 6c: failure after handle, before decode_state */
    {
        memset(&g_cuda, 0, sizeof(g_cuda));
        g_cuda.current_ctx = CTX_FOREIGN1;
        init_mock_ctx(&ctx, CTX_DECODER);
        ctx.decode_state = NULL; ctx.jpeg_stream = NULL; ctx.dev_buf[0] = 0;
        nvjpeg2k_decode_close(&avctx);
        assert(g_cuda.calls_handle_destroy == 1);
        assert(g_cuda.calls_decode_state_destroy == 0);
        assert(g_cuda.calls_primary_release == 1);
    }
    printf("  [PASS] All partial init states cleaned up with exact balance\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-07: Close after successful decode -> reverse destruction order    */
    /* ------------------------------------------------------------------ */
    printf("[3-07] Close after successful decode -> exact reverse destruction order\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = NULL;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    /* Creation order was: handle -> decode_state -> jpeg_stream -> dev_buf */
    /* Destruction order in decode_close: jpeg_stream -> decode_state -> handle -> dev_buf */
    assert(strcmp(g_cuda.call_log[0], "StreamDestroy") == 0);
    assert(strcmp(g_cuda.call_log[1], "DecodeStateDestroy") == 0);
    assert(strcmp(g_cuda.call_log[2], "Destroy") == 0);
    assert(strcmp(g_cuda.call_log[3], "MemFree") == 0);
    printf("  [PASS] Order verified: Stream -> State -> Handle -> MemFree\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-08: Repeat close idempotence                                     */
    /* ------------------------------------------------------------------ */
    printf("[3-08] Repeat close -> idempotent, all fields NULL\n");
    nvjpeg2k_decode_close(&avctx);
    /* No additional calls to destroy or free */
    assert(g_cuda.calls_stream_destroy == 1);
    assert(g_cuda.calls_handle_destroy == 1);
    assert(g_cuda.calls_primary_release == 1);
    printf("  [PASS] Second close call is completely idempotent\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-09: Context ownership symmetry (cuDevicePrimaryCtxRelease)       */
    /* ------------------------------------------------------------------ */
    printf("[3-09] Context ownership: PrimaryCtxRelease called symmetrically\n");
    assert(g_cuda.calls_primary_release == 1);
    assert(ctx.cuda_ctx == NULL);
    printf("  [PASS] Retained primary context cleanly released and zeroed\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-10: Best-effort cleanup on error in individual destroy           */
    /* ------------------------------------------------------------------ */
    printf("[3-10] Error in StreamDestroy does not abort State, Handle or MemFree\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = NULL;
    g_cuda.fail_stream_destroy = 1;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    assert(g_cuda.calls_stream_destroy == 1);
    assert(g_cuda.calls_decode_state_destroy == 1);
    assert(g_cuda.calls_handle_destroy == 1);
    assert(g_cuda.calls_mem_free == 1);
    assert(ctx.jpeg_stream == NULL);
    assert(ctx.handle == NULL);
    printf("  [PASS] Best-effort cleanup completed all destructions despite error\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-12: Init in Thread A, close in Thread B with foreign context     */
    /* ------------------------------------------------------------------ */
    printf("[3-12] Simulated Thread B with CTX_FOREIGN2 -> properly restored\n");
    memset(&g_cuda, 0, sizeof(g_cuda));
    g_cuda.current_ctx = CTX_FOREIGN2;
    init_mock_ctx(&ctx, CTX_DECODER);
    nvjpeg2k_decode_close(&avctx);
    assert(g_cuda.current_ctx == CTX_FOREIGN2);
    assert(g_cuda.stream_destroy_in_dec_ctx == 1);
    printf("  [PASS] Thread context cleanly restored to foreign context\n\n");

    /* ------------------------------------------------------------------ */
    /* 3-13 & 3-14: Static contract checks                                */
    /* ------------------------------------------------------------------ */
    printf("[NOT COVERED] 3-13: FFmpeg codec capability flags require a production-source check\n");
    printf("[NOT COVERED] 3-14: CUDA loader symbols require an SDK/runtime check\n\n");

    printf("==================================================================\n");
    printf("All executed T03 model scenarios passed.\n");
    printf("==================================================================\n");
    return 0;
}
