#include "jpeg2000_api_helpers.h"
#include "nvjpeg2k_loader.h"

/* The decoder keeps this prefix at the start of its private context.  This
 * focused white-box test wraps only the CUDA function pointers after init;
 * nvJPEG2000 parsing and the decode itself still run through the real DLL. */
typedef struct NVJPEG2KTestContextPrefix {
    AVClass *av_class;
    int gpu_device;
    HMODULE nvjpeg2k_dll;
    HMODULE nvcuda_dll;
    NVJPEG2KFunctions fn;
} NVJPEG2KTestContextPrefix;

static PFN_cuMemcpyDtoHAsync_v2 real_dtoh;
static PFN_cuStreamSynchronize real_stream_sync;
static PFN_cuEventSynchronize real_event_sync;
static PFN_cuCtxSynchronize real_ctx_sync;
static PFN_nvjpeg2kDecode real_decode;
static PFN_nvjpeg2kDecodeStateDestroy real_state_destroy;
static int injected_dtoh_error;
static int sync_calls;
static int decode_calls;
static int fail_next_sync;
static int successful_sync_calls;
static int state_destroyed_before_sync;

static CUresult fail_first_dtoh(void *dst, CUdeviceptr src, size_t size,
                                 CUstream stream)
{
    if (!injected_dtoh_error++)
        return 1; /* CUDA_ERROR_INVALID_VALUE */
    return real_dtoh(dst, src, size, stream);
}

static CUresult count_event_sync(CUevent event)
{
    sync_calls++;
    if (fail_next_sync && injected_dtoh_error) {
        fail_next_sync = 0;
        return 1; /* Inject a failed synchronization after async decode. */
    }
    CUresult ret = real_event_sync(event);
    if (ret == CUDA_SUCCESS)
        successful_sync_calls++;
    return ret;
}

static CUresult count_stream_sync(CUstream stream)
{
    sync_calls++;
    if (fail_next_sync) {
        fail_next_sync = 0;
        return 1; /* Inject a failed synchronization after async decode. */
    }
    CUresult ret = real_stream_sync(stream);
    if (ret == CUDA_SUCCESS)
        successful_sync_calls++;
    return ret;
}

static CUresult count_context_sync(void)
{
    sync_calls++;
    if (fail_next_sync) {
        fail_next_sync = 0;
        return 1;
    }
    CUresult ret = real_ctx_sync();
    if (ret == CUDA_SUCCESS)
        successful_sync_calls++;
    return ret;
}

static nvjpeg2kStatus_t count_decode(nvjpeg2kHandle_t handle,
                                    nvjpeg2kDecodeState_t state,
                                    nvjpeg2kStream_t stream,
                                    nvjpeg2kImage_t *destination,
                                    void *cuda_stream)
{
    decode_calls++;
    return real_decode(handle, state, stream, destination, cuda_stream);
}

static nvjpeg2kStatus_t check_state_destroy(nvjpeg2kDecodeState_t state)
{
    if (!successful_sync_calls)
        state_destroyed_before_sync = 1;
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
    int ret;

    CHECK(frame);
    decoder->get_format = select_system_memory;
    CHECK(private_ctx->fn.MemcpyDtoHAsync);
    CHECK(private_ctx->fn.StreamSynchronize || private_ctx->fn.CtxSynchronize);

    real_dtoh = private_ctx->fn.MemcpyDtoHAsync;
    real_stream_sync = private_ctx->fn.StreamSynchronize;
    real_event_sync = private_ctx->fn.EventSynchronize;
    real_ctx_sync = private_ctx->fn.CtxSynchronize;
    real_decode = private_ctx->fn.Decode;
    real_state_destroy = private_ctx->fn.DecodeStateDestroy;
    private_ctx->fn.MemcpyDtoHAsync = fail_first_dtoh;
    private_ctx->fn.Decode = count_decode;
    private_ctx->fn.DecodeStateDestroy = check_state_destroy;
    if (real_stream_sync)
        private_ctx->fn.StreamSynchronize = count_stream_sync;
    if (real_event_sync)
        private_ctx->fn.EventSynchronize = count_event_sync;
    private_ctx->fn.CtxSynchronize = count_context_sync;
    fail_next_sync = 1;

    ret = avcodec_send_packet(decoder, packet);
    if (ret >= 0)
        ret = avcodec_receive_frame(decoder, frame);
    CHECK(ret < 0);
    CHECK(injected_dtoh_error == 1);
    CHECK(sync_calls > 0);
    CHECK(decode_calls == 1);

    /* A failed sync does not establish that the nvJPEG2K state is reusable.
     * The decoder must quarantine the GPU path and decode this packet in SW. */
    av_frame_unref(frame);
    ret = avcodec_send_packet(decoder, packet);
    if (ret >= 0)
        ret = avcodec_receive_frame(decoder, frame);
    CHECK(ret >= 0);
    CHECK(frame->format != AV_PIX_FMT_CUDA);
    CHECK(decode_calls == 1);

    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    CHECK(successful_sync_calls > 0);
    CHECK(!state_destroyed_before_sync);
    puts("T51 PASS: async DtoH/sync failures quarantine GPU state and close after a final sync");
    return 0;
}
