#include "jpeg2000_api_helpers.h"

int main(void)
{
    const char *paths[] = {
        SAMPLE_DIR "sample_colr_srgb.jp2", SAMPLE_DIR "sample_colr_sycc.jp2",
        SAMPLE_DIR "sample_colr_icc_rgb.jp2", SAMPLE_DIR "sample_colr_icc_display_p3.jp2"
    };
    AVCodecContext *ctx = open_decoder(0);
    for (int i = 0; i < 4; i++) {
        AVPacket *packet = read_first_packet(paths[i]);
        AVFrame *frame = decode_one(ctx, packet);
        if (i == 0) {
            CHECK(frame->colorspace == AVCOL_SPC_RGB);
            CHECK(frame->color_primaries == AVCOL_PRI_BT709);
            CHECK(frame->color_trc == AVCOL_TRC_IEC61966_2_1);
            CHECK(frame->color_range == AVCOL_RANGE_JPEG);
        } else if (i == 1) {
            CHECK(frame->colorspace == AVCOL_SPC_SMPTE170M);
            CHECK(frame->color_primaries == AVCOL_PRI_BT709);
            CHECK(frame->color_trc == AVCOL_TRC_IEC61966_2_1);
            CHECK(frame->color_range == AVCOL_RANGE_JPEG);
        } else {
            /* The corpus contains ICC header-only test fixtures. Check that an
             * unsupported profile does not acquire invented sRGB metadata. */
            CHECK(frame->color_primaries == AVCOL_PRI_UNSPECIFIED);
            CHECK(frame->color_trc == AVCOL_TRC_UNSPECIFIED);
            printf("T40 ICC side data: %s (%s)\n", paths[i],
                   av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE) ? "present" : "absent");
        }
        av_frame_free(&frame);
        av_packet_free(&packet);
    }
    avcodec_free_context(&ctx);
    puts("T40 PASS: JP2 enumerated colors, ICC fixture metadata isolation");
    return 0;
}
