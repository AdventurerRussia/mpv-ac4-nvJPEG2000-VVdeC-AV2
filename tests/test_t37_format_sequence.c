#include "jpeg2000_api_helpers.h"

int main(void)
{
    const char *paths[] = {
        SAMPLE_DIR "f_rgb24.j2k", SAMPLE_DIR "f_size_rgb24.j2k",
        SAMPLE_DIR "f_yuv420.j2k", SAMPLE_DIR "zc_10s/test_10s_gbrp12le.mkv",
        SAMPLE_DIR "zc_10s/test_10s_yuv444p16le.mkv", SAMPLE_DIR "f_rgb24.j2k"
    };
    AVCodecContext *ctx = open_decoder(0);
    for (size_t i = 0; i < sizeof(paths)/sizeof(paths[0]); i++) {
        AVPacket *packet = read_first_packet(paths[i]);
        AVCodecContext *fresh = open_decoder(0);
        AVFrame *expected = decode_one(fresh, packet);
        AVFrame *actual = decode_one(ctx, packet);
        unsigned char a[32], b[32];
        CHECK(actual->width == expected->width && actual->height == expected->height);
        CHECK(actual->format == expected->format);
        CHECK(actual->color_range == expected->color_range && actual->colorspace == expected->colorspace);
        CHECK(actual->color_trc == expected->color_trc && actual->color_primaries == expected->color_primaries);
        frame_hash(expected, a);
        frame_hash(actual, b);
        CHECK(memcmp(a, b, sizeof(a)) == 0);
        printf("T37 PASS: %s %dx%d %s\n", paths[i], actual->width, actual->height, av_get_pix_fmt_name(actual->format));
        av_frame_free(&actual);
        av_frame_free(&expected);
        avcodec_free_context(&fresh);
        av_packet_free(&packet);
    }
    avcodec_free_context(&ctx);
    return 0;
}
