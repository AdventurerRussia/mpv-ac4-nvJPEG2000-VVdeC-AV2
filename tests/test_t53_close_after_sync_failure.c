#include "jpeg2000_api_helpers.h"
#include "nvjpeg2k_loader.h"

/* CUDA_ERROR_INVALID_VALUE is 1 in the Driver API; the production loader
 * intentionally exposes only the CUDA_SUCCESS constant. */
enum { NVJPEG2K_CUDA_ERROR_INVALID_VALUE = 1 };

typedef struct NVJPEG2KTestContextPrefix {
    AVClass *av_class;
    int gpu_device;
    HMODULE nvjpeg2k_dll;
    HMODULE nvcuda_dll;
    NVJPEG2KFunctions fn;
    CUdevice cuda_dev;
    CUcontext cuda_ctx;
} NVJPEG2KTestContextPrefix;

static PFN_nvjpeg2kDecodeStateDestroy real_state_destroy;
static PFN_cuMemcpyDtoHAsync_v2 real_dtoh;
static PFN_cuMemFreeHost real_free_host;
static PFN_cuStreamSynchronize real_stream_sync;
static PFN_cuEventSynchronize real_event_sync;
static PFN_cuCtxSynchronize real_context_sync;
static void *copy_destinations[4];
static CUstream copy_stream;
static int dtoh_calls;
static int sync_calls;
static int state_destroy_calls;
static int premature_host_free_calls;
static int pooled_plane_free_calls;

static CUresult record_dtoh(void *dst, CUdeviceptr src, size_t size,
                            CUstream stream)
{
    CUresult ret = real_dtoh(dst, src, size, stream);
    CHECK(ret == CUDA_SUCCESS);
    CHECK(dtoh_calls < 4);
    copy_destinations[dtoh_calls++] = dst;
    copy_stream = stream;
    return ret;
}

static CUresult count_host_free(void *ptr)
{
    for (int i = 0; i < dtoh_calls; i++) {
        if (ptr == copy_destinations[i]) {
            premature_host_free_calls++;
            /* The copy may still be running. Do not actually free this buffer. */
            return CUDA_SUCCESS;
        }
    }
    return real_free_host(ptr);
}

static CUresult fail_event_sync(CUevent event)
{
    if (!dtoh_calls)
        return real_event_sync(event);
    sync_calls++;
    return 1; /* Keep the DtoH completion status indeterminate. */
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
    AVBufferRef *cuda_device_ref = av_buffer_ref(decoder->hw_device_ctx);
    NVJPEG2KTestContextPrefix *private_ctx = decoder->priv_data;
    HMODULE nvjpeg2k_module = private_ctx->nvjpeg2k_dll;
    CUcontext decoder_cuda_context = private_ctx->cuda_ctx;
    PFN_cuCtxGetCurrent real_get_current = private_ctx->fn.CtxGetCurrent;
    PFN_cuCtxSetCurrent real_set_current = private_ctx->fn.CtxSetCurrent;
    PFN_cuStreamSynchronize stream_sync_orig = private_ctx->fn.StreamSynchronize;
    PFN_cuCtxSynchronize context_sync_orig = private_ctx->fn.CtxSynchronize;
    PFN_cuEventSynchronize event_sync_orig = private_ctx->fn.EventSynchronize;
    CUcontext previous_context = NULL;
    int ret;

    CHECK(frame && cuda_device_ref);
    decoder->get_format = select_system_memory;
    CHECK(private_ctx->fn.MemcpyDtoHAsync);
    CHECK(private_ctx->fn.MemFreeHost && real_get_current && real_set_current);
    CHECK(private_ctx->fn.StreamSynchronize || private_ctx->fn.CtxSynchronize);
    CHECK(private_ctx->fn.DecodeStateDestroy);
    real_state_destroy = private_ctx->fn.DecodeStateDestroy;
    real_dtoh = private_ctx->fn.MemcpyDtoHAsync;
    real_free_host = private_ctx->fn.MemFreeHost;
    real_stream_sync = stream_sync_orig;
    real_event_sync = event_sync_orig;
    real_context_sync = context_sync_orig;
    private_ctx->fn.MemcpyDtoHAsync = record_dtoh;
    private_ctx->fn.MemFreeHost = count_host_free;
    private_ctx->fn.StreamSynchronize = fail_stream_sync;
    if (event_sync_orig)
        private_ctx->fn.EventSynchronize = fail_event_sync;
    private_ctx->fn.CtxSynchronize = fail_context_sync;
    private_ctx->fn.DecodeStateDestroy = count_state_destroy;

    ret = avcodec_send_packet(decoder, packet);
    if (ret >= 0)
        ret = avcodec_receive_frame(decoder, frame);
    CHECK(ret < 0);
    CHECK(dtoh_calls > 0);
    CHECK(sync_calls > 0);

    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);

    /* With no successful synchronization, destroying the state or unloading
     * the DLL could invalidate work still in flight. Keep both alive until
     * process teardown instead. */
    CHECK(state_destroy_calls == 0);
    CHECK(GetModuleHandleA("nvjpeg2k_0.dll") == nvjpeg2k_module);

    /* Restore the real CUDA synchronizer before releasing the tracked host
     * destinations, including on the red run. This test injects failures;
     * it does not assert that a real failed synchronization leaves work live. */
    CHECK(real_get_current(&previous_context) == CUDA_SUCCESS);
    CHECK(real_set_current(decoder_cuda_context) == CUDA_SUCCESS);
    if (copy_stream && real_stream_sync)
        CHECK(real_stream_sync(copy_stream) == CUDA_SUCCESS);
    else
        CHECK(real_context_sync() == CUDA_SUCCESS);
    for (int i = 0; i < dtoh_calls; i++) {
        CUresult free_ret = real_free_host(copy_destinations[i]);
        /* The pinned planar path gives DtoH the individual plane addresses
         * inside one pooled allocation.  After the failed synchronization the
         * pool deliberately retains that allocation, so cuMemFreeHost on an
         * interior plane pointer returns CUDA_ERROR_INVALID_VALUE.  The
         * allocation remains protected by the retained pool until teardown. */
        if (free_ret == NVJPEG2K_CUDA_ERROR_INVALID_VALUE) {
            pooled_plane_free_calls++;
            continue;
        }
        CHECK(free_ret == CUDA_SUCCESS);
    }
    CHECK(real_set_current(previous_context) == CUDA_SUCCESS);
    av_buffer_unref(&cuda_device_ref);

    CHECK(premature_host_free_calls == 0);
    printf("T53 PASS: persistent CUDA sync failure retains state, DLL and in-flight host buffers (pooled plane frees=%d)\n",
           pooled_plane_free_calls);
    return 0;
}
