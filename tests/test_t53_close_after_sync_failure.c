#include "jpeg2000_api_helpers.h"
#include "nvjpeg2k_loader.h"

typedef struct NVJPEG2KTestContextPrefix {
    AVClass *av_class;
    int gpu_device;
    HMODULE nvjpeg2k_dll;
    HMODULE nvcuda_dll;
    NVJPEG2KFunctions fn;
} NVJPEG2KTestContextPrefix;

static PFN_nvjpeg2kDecodeStateDestroy real_state_destroy;
static int dtoh_calls;
static int sync_calls;
static int state_destroy_calls;

static CUresult fail_dtoh(void *dst, CUdeviceptr src, size_t size,
                           CUstream stream)
{
    (void)dst;
    (void)src;
    (void)size;
    (void)stream;
    dtoh_calls++;
    return 1; /* CUDA_ERROR_INVALID_VALUE */
}

static CUresult fail_stream_sync(CUstream stream)
{
    (void)stream;
    sync_calls++;
    return 1; /* Keep the decode completion status indeterminate. */
}

static CUresult fail_context_sync(void)
{
    sync_calls++;
    return 1;
}

static nvjpeg2kStatus_t count_state_destroy(nvjpeg2kDecodeState_t state)
{
    state_destroy_calls++;
    return real_state_destroy(state);
}

static enum AVPixelFormat select_system_memory(AVCodecContext *ctx,
                                                const enum AVPixelFormat *formats)
{
    (void)ctx;
    for (; *formats != AV_PIX_FMT_NONE; formats++)
        if (*formats != AV_PIX_FMT_CUDA)
            return *formats;
    return AV_PIX_FMT_NONE;
}

int main(void)
{
    AVPacket *packet = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");
    AVCodecContext *decoder = open_decoder(1);
    AVFrame *frame = av_frame_alloc();
    NVJPEG2KTestContextPrefix *private_ctx = decoder->priv_data;
    HMODULE nvjpeg2k_module = private_ctx->nvjpeg2k_dll;
    int ret;

    CHECK(frame);
    decoder->get_format = select_system_memory;
    CHECK(private_ctx->fn.MemcpyDtoHAsync);
    CHECK(private_ctx->fn.StreamSynchronize || private_ctx->fn.CtxSynchronize);
    CHECK(private_ctx->fn.DecodeStateDestroy);
    real_state_destroy = private_ctx->fn.DecodeStateDestroy;
    private_ctx->fn.MemcpyDtoHAsync = fail_dtoh;
    private_ctx->fn.StreamSynchronize = fail_stream_sync;
    private_ctx->fn.CtxSynchronize = fail_context_sync;
    private_ctx->fn.DecodeStateDestroy = count_state_destroy;

    ret = avcodec_send_packet(decoder, packet);
    if (ret >= 0)
        ret = avcodec_receive_frame(decoder, frame);
    CHECK(ret < 0);
    CHECK(dtoh_calls == 1);
    CHECK(sync_calls > 0);

    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);

    /* With no successful synchronization, destroying the state or unloading
     * the DLL could invalidate work still in flight. Keep both alive until
     * process teardown instead. */
    CHECK(state_destroy_calls == 0);
    CHECK(GetModuleHandleA("nvjpeg2k_0.dll") == nvjpeg2k_module);
    puts("T53 PASS: close retains decoder state and DLL after persistent CUDA sync failure");
    return 0;
}
