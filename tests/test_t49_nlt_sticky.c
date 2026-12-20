#include "jpeg2000_api_helpers.h"
#include "nvjpeg2k_loader.h"

/* The decoder keeps this prefix at the start of its private context.  This
 * focused test injects one Decode status while retaining the real CUDA path
 * for the next packet. */
typedef struct NVJPEG2KTestContextPrefix {
    AVClass *av_class;
    int gpu_device;
    HMODULE nvjpeg2k_dll;
    HMODULE nvcuda_dll;
    NVJPEG2KFunctions fn;
} NVJPEG2KTestContextPrefix;

static PFN_nvjpeg2kDecode real_decode;
static int decode_calls;

static nvjpeg2kStatus_t reject_first_decode(nvjpeg2kHandle_t handle,
                                           nvjpeg2kDecodeState_t state,
                                           nvjpeg2kStream_t stream,
                                           nvjpeg2kImage_t *destination,
                                           void *cuda_stream)
{
    decode_calls++;
    if (decode_calls == 1)
        return NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED;
    return real_decode(handle, state, stream, destination, cuda_stream);
}

static enum AVPixelFormat select_cuda(AVCodecContext *ctx,
                                      const enum AVPixelFormat *formats)
{
    (void)ctx;
    for (; *formats != AV_PIX_FMT_NONE; formats++)
        if (*formats == AV_PIX_FMT_CUDA)
            return *formats;
    return AV_PIX_FMT_NONE;
}

static AVPacket *insert_nlt_marker(const AVPacket *source, uint8_t nlt_type)
{
    uint8_t marker[] = {
        0xFF, 0x76,             /* NLT marker */
        0x00, 0x06,             /* L_nlt: Cnlt(2) + BDnlt(1) + Tnlt(1) */
        0x00, 0x00,             /* Cnlt = component 0 */
        0x08, nlt_type,         /* BDnlt = 8, Tnlt = 1/2 */
    };
    AVPacket *packet = av_packet_alloc();
    int insert_at = -1;

    CHECK(packet);
    for (int i = 0; i + 1 < source->size; i++) {
        if (source->data[i] == 0xFF && source->data[i + 1] == 0x90) {
            insert_at = i;
            break;
        }
    }
    CHECK(insert_at >= 0);
    CHECK(av_new_packet(packet, source->size + (int)sizeof(marker)) == 0);
    memcpy(packet->data, source->data, insert_at);
    memcpy(packet->data + insert_at, marker, sizeof(marker));
    memcpy(packet->data + insert_at + sizeof(marker), source->data + insert_at,
           source->size - insert_at);
    packet->pts = source->pts;
    packet->dts = source->dts;
    return packet;
}

int main(void)
{
    AVPacket *control = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");
    AVCodecContext *ctx = open_decoder(1);
    NVJPEG2KTestContextPrefix *private_ctx = ctx->priv_data;
    AVFrame *reference;
    AVCodecContext *reference_ctx;
    unsigned char reference_hash[32];
    unsigned char resumed_hash[32];

    ctx->get_format = select_cuda;

    reference_ctx = open_decoder(0);
    reference = decode_one(reference_ctx, control);
    frame_hash(reference, reference_hash);

    for (uint8_t nlt_type = 1; nlt_type <= 2; nlt_type++) {
        AVPacket *unsupported = insert_nlt_marker(control, nlt_type);
        AVFrame *fallback = decode_one(ctx, unsupported);
        AVFrame *gpu;
        unsigned char gpu_hash[32];

        CHECK(fallback->format != AV_PIX_FMT_CUDA);
        av_frame_free(&fallback);

        /* NVIDIA v0.12 rejects this NLT type with JPEG_NOT_SUPPORTED.  The
         * next packet has the same image signature and must retry GPU parsing
         * after the unsupported NLT marker has been included in the sticky
         * signature. */
        gpu = decode_one(ctx, control);
        CHECK(gpu->format == AV_PIX_FMT_CUDA);
        frame_hash(gpu, gpu_hash);
        CHECK(!memcmp(gpu_hash, reference_hash, sizeof(gpu_hash)));
        av_frame_free(&gpu);
        av_packet_free(&unsupported);
    }

    /* A Decode() rejection can depend on frame coding parameters that are
     * absent from the SIZ signature.  It must not pin later packets with the
     * same dimensions and component layout to software decoding. */
    CHECK(private_ctx->fn.Decode);
    real_decode = private_ctx->fn.Decode;
    private_ctx->fn.Decode = reject_first_decode;
    decode_calls = 0;
    AVFrame *rejected = decode_one(ctx, control);
    CHECK(rejected->format != AV_PIX_FMT_CUDA);
    av_frame_free(&rejected);

    AVFrame *resumed = decode_one(ctx, control);
    CHECK(decode_calls == 2);
    CHECK(resumed->format == AV_PIX_FMT_CUDA);
    frame_hash(resumed, resumed_hash);
    CHECK(!memcmp(resumed_hash, reference_hash, sizeof(resumed_hash)));
    av_frame_free(&resumed);
    private_ctx->fn.Decode = real_decode;

    puts("T49 PASS: NLT and transient Decode fallback do not poison the next matching stream; CUDA resumes");
    av_frame_free(&reference);
    avcodec_free_context(&reference_ctx);
    av_packet_free(&control);
    avcodec_free_context(&ctx);
    return 0;
}
