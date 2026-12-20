#include "jpeg2000_api_helpers.h"
#include "nvjpeg2k_loader.h"

typedef struct NVJPEG2KTestContextPrefix {
    AVClass *av_class;
    int gpu_device;
    HMODULE nvjpeg2k_dll;
    HMODULE nvcuda_dll;
    NVJPEG2KFunctions fn;
} NVJPEG2KTestContextPrefix;

static PFN_cuCtxSetCurrent real_ctx_set;
static PFN_nvjpeg2kDecodeStateDestroy real_state_destroy;
static int injected_set_failures;
static int fail_next_set = 1;
static int state_destroy_calls;

static CUresult fail_first_ctx_set(CUcontext context)
{
    if (fail_next_set) {
        fail_next_set = 0;
        injected_set_failures++;
        return 1; /* CUDA_ERROR_INVALID_VALUE */
    }
    return real_ctx_set(context);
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

    CHECK(frame);
    decoder->get_format = select_system_memory;
    CHECK(private_ctx->fn.CtxGetCurrent);
    CHECK(private_ctx->fn.CtxSetCurrent);
    CHECK(private_ctx->fn.DecodeStateDestroy);
    real_ctx_set = private_ctx->fn.CtxSetCurrent;
    real_state_destroy = private_ctx->fn.DecodeStateDestroy;

    CHECK(avcodec_send_packet(decoder, packet) == 0);
    CHECK(avcodec_receive_frame(decoder, frame) == 0);
    CHECK(frame->format != AV_PIX_FMT_CUDA);
    av_frame_free(&frame);

    /* Force close to enter the decoder's context from a different context. */
    CHECK(real_ctx_set(NULL) == CUDA_SUCCESS);
    private_ctx->fn.CtxSetCurrent = fail_first_ctx_set;
    private_ctx->fn.DecodeStateDestroy = count_state_destroy;
    av_packet_free(&packet);
    avcodec_free_context(&decoder);

    CHECK(injected_set_failures == 1);
    CHECK(state_destroy_calls == 1);
    puts("T52 PASS: close retries a transient CUDA context-entry failure and destroys decoder state");
    return 0;
}
