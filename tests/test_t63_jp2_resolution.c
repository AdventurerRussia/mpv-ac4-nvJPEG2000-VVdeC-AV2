#include "jpeg2000_api_helpers.h"
#include "libavutil/intreadwrite.h"

static enum AVPixelFormat select_cuda(AVCodecContext *ctx,
                                      const enum AVPixelFormat *formats)
{
    (void)ctx;
    for (; *formats != AV_PIX_FMT_NONE; formats++)
        if (*formats == AV_PIX_FMT_CUDA)
            return *formats;
    return AV_PIX_FMT_NONE;
}

/* A valid resolution box can use exponent differences above nine even when
 * the final sample aspect ratio is small and exactly representable. */
static AVPacket *make_packet(int large_exponent, int reverse, int negative_exponents)
{
    const char *path = SAMPLE_DIR "sample_colr_srgb.jp2";
    FILE *f = fopen(path, "rb");
    CHECK(f && fseek(f, 0, SEEK_END) == 0);
    long length = ftell(f);
    CHECK(length > 12 && length < INT_MAX - 26 && fseek(f, 0, SEEK_SET) == 0);
    uint8_t *input = av_malloc(length);
    CHECK(input && fread(input, 1, length, f) == (size_t)length);
    fclose(f);
    size_t off = 0, size = 0;
    while (off + 8 <= (size_t)length) {
        size = AV_RB32(input + off);
        CHECK(size >= 8 && size <= (size_t)length - off);
        if (!memcmp(input + off + 4, "jp2h", 4))
            break;
        off += size;
    }
    CHECK(off + 8 <= (size_t)length);
    AVPacket *packet = av_packet_alloc();
    CHECK(packet && av_new_packet(packet, length + 26) == 0);
    size_t end = off + size;
    memcpy(packet->data, input, end);
    AV_WB32(packet->data + off, size + 26);
    uint8_t *p = packet->data + end;
    AV_WB32(p, 26); memcpy(p + 4, "res ", 4);
    AV_WB32(p + 8, 18); memcpy(p + 12, "resc", 4);
    if (!large_exponent) {
        AV_WB16(p + 16, 4); AV_WB16(p + 18, 1);
        AV_WB16(p + 20, 3); AV_WB16(p + 22, 1);
        p[24] = p[25] = 0;
    } else if (!reverse) {
        AV_WB16(p + 16, 1); AV_WB16(p + 18, 50000);
        AV_WB16(p + 20, 50000); AV_WB16(p + 22, 1);
        p[24] = negative_exponents ? (uint8_t)-110 : 10;
        p[25] = negative_exponents ? (uint8_t)-120 : 0;
    } else {
        AV_WB16(p + 16, 50000); AV_WB16(p + 18, 1);
        AV_WB16(p + 20, 1); AV_WB16(p + 22, 50000);
        p[24] = negative_exponents ? (uint8_t)-120 : 0;
        p[25] = negative_exponents ? (uint8_t)-110 : 10;
    }
    memcpy(p + 26, input + end, length - end);
    av_free(input);
    return packet;
}

int main(void)
{
    AVBufferRef *device = NULL;
    create_test_cuda_device(&device);
    av_buffer_unref(&device);
    int failed = 0;
    const char *names[] = { "jpeg2000", "jpeg2000_nvjpeg", "jpeg2000_nvjpeg" };
    const AVRational expected[] = { {4, 3}, {4, 1}, {1, 4}, {4, 1}, {1, 4} };
    for (int decoder = 0; decoder < 3; decoder++) {
        const AVCodec *codec = avcodec_find_decoder_by_name(names[decoder]);
        CHECK(codec);
        for (int i = 0; i < 5; i++) {
            AVCodecContext *ctx = avcodec_alloc_context3(codec);
            CHECK(ctx);
            if (decoder == 2) {
                create_test_cuda_device(&ctx->hw_device_ctx);
                ctx->get_format = select_cuda;
            }
            CHECK(avcodec_open2(ctx, codec, NULL) == 0);
            AVPacket *packet = make_packet(i != 0, i == 2 || i == 4, i >= 3);
            AVFrame *frame = decode_one(ctx, packet);
            if (decoder == 2)
                CHECK(frame->format == AV_PIX_FMT_CUDA && frame->hw_frames_ctx);
            AVRational actual = frame->sample_aspect_ratio;
            int ok = av_cmp_q(actual, expected[i]) == 0;
            printf("%s%s case %d: expected %d:%d, got %d:%d: %s\n", names[decoder],
                   decoder == 2 ? " CUDA" : "", i,
                   expected[i].num, expected[i].den, actual.num, actual.den,
                   ok ? "PASS" : "FAIL");
            failed |= !ok;
            av_frame_free(&frame);
            av_packet_free(&packet);
            avcodec_free_context(&ctx);
        }
    }
    return failed ? 1 : 0;
}
