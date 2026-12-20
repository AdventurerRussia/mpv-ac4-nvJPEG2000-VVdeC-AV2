#include "jpeg2000_api_helpers.h"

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
    const uint8_t marker[] = {
        0xFF, 0x54,             /* NLT marker */
        0x00, 0x06,             /* one four-byte component record */
        0x00, 0x00,             /* component 0 */
        nlt_type, 0x08,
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

static AVCodecContext *open_native_decoder(void)
{
    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000");
    AVCodecContext *ctx;

    CHECK(codec);
    ctx = avcodec_alloc_context3(codec);
    CHECK(ctx && avcodec_open2(ctx, codec, NULL) == 0);
    return ctx;
}

int main(void)
{
    AVPacket *control = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");
    AVCodecContext *reference_ctx = open_decoder(0);
    AVFrame *reference = decode_one(reference_ctx, control);
    unsigned char reference_hash[32];

    frame_hash(reference, reference_hash);

    /* Exercise repeated production CUDA decode and close cycles. Keep the
     * last hardware frame alive across avcodec_free_context(), then download
     * and hash it to verify decoder teardown did not invalidate its pool. */
    for (int cycle = 0; cycle < 8; cycle++) {
        AVCodecContext *ctx = open_decoder(1);
        AVFrame *last = NULL;

        ctx->get_format = select_cuda;
        for (int frame_index = 0; frame_index < 4; frame_index++) {
            AVFrame *frame = decode_one(ctx, control);
            CHECK(frame->format == AV_PIX_FMT_CUDA && frame->hw_frames_ctx);
            av_frame_free(&last);
            last = frame;
        }

        avcodec_free_context(&ctx);

        unsigned char actual_hash[32];
        frame_hash(last, actual_hash);
        CHECK(!memcmp(actual_hash, reference_hash, sizeof(actual_hash)));
        av_frame_free(&last);
    }

    /* Also close immediately after production software fallback for the two
     * reserved NLT forms documented as unsupported by nvJPEG2000 v0.12. The
     * direct native decoder provides the reference for this fallback path. */
    for (uint8_t nlt_type = 1; nlt_type <= 2; nlt_type++) {
        AVPacket *unsupported = insert_nlt_marker(control, nlt_type);
        AVCodecContext *ctx = open_decoder(1);
        AVCodecContext *native_ctx = open_native_decoder();
        AVFrame *fallback;
        AVFrame *native;
        unsigned char actual_hash[32];
        unsigned char native_hash[32];

        ctx->get_format = select_cuda;
        fallback = decode_one(ctx, unsupported);
        CHECK(fallback->format != AV_PIX_FMT_CUDA);
        avcodec_free_context(&ctx);
        native = decode_one(native_ctx, unsupported);
        avcodec_free_context(&native_ctx);
        frame_hash(fallback, actual_hash);
        frame_hash(native, native_hash);
        CHECK(!memcmp(actual_hash, native_hash, sizeof(actual_hash)));

        av_frame_free(&native);
        av_frame_free(&fallback);
        av_packet_free(&unsupported);
    }

    av_frame_free(&reference);
    avcodec_free_context(&reference_ctx);
    av_packet_free(&control);
    puts("T50 PASS: 32 CUDA decodes survived repeated close; retained CUDA frames remained readable; NLT fallback close matched software reference");
    return 0;
}
