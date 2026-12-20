/*
 * T24: DCP XYZ12LE color metadata on the GPU and software-fallback paths.
 *
 * The embedded codestream is a small 16x16 JPEG 2000 frame encoded as three
 * 12-bit components and marked with the DCI 2K profile (Rsiz=3).  The second
 * case changes the image origin so nvjpeg2k must use its software fallback.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libavcodec/avcodec.h"
#include "libavutil/base64.h"
#include "libavutil/error.h"
#include "libavutil/log.h"
#include "libavutil/pixdesc.h"
#include "libavutil/pixfmt.h"

static const char dcp_xyz12_base64[] =
    "/0//UQAvAAMAAAAQAAAAEAAAAAAAAAAAAAABAAAAAQAAAAAAAAAAAAADCwEBCwEBCwEB/1IADAAA"
    "AAEABgICAAH/XAAWIGBoaHBoaHBoaHBoaHBoaHBoaHD/ZAAQAAFMYXZjNjMuMS4xMDL/kAAKAAAA"
    "AAUQAAH/k8fmBAgh38gQCCLA+oCABy8AAAAAAADP5A5/IHB+YEAFgn8Efr8Aa8PzAo/YCj+QIACf"
    "A08E78/kDv8AOH7AQAbJfwh5DwLXz+QafyDz/AQAD6qO+Ok8BliWIFEf4QYBZG5JDBjfx+wPH7A0"
    "fyDgCx6d1RDDPw5gIqCsJw4lAbJOfC/P5B7/AIn+AgAJS+Z0CqJHDn4y7WSy8rcH97pTdMo1P9/g"
    "dv8By/8ADoAGSvpvzmzm6FJ+LD/d43Cp/g6zvCh7J1J+NdKMnxo40yy35r1WK/wC5QZT6v2hCRTd"
    "4ldI0Pg3TAcgyHLNjtWZxPbENmwwKyRnBogxDqVnoA309nUNd9/gav8Bmf4HACI/gn9VCHCk1bVN"
    "WmuXI8egPAJ7DTTPp/O/G83SzsYEtz3oaAPleGXE3Rit4/Gr7LcyRyDH7LkD2XWRuLQYsoSnahPK"
    "YZR8xqgf+lSYxV/P5F7/AZj+RkAMvqYlOw9KKe3iuB2fra5sxe7cKjCHIw9iZOW6E8BozYnZCKB5"
    "8ZpuJmrV8OmZet8dYnWXOzdAQXC+s0AwDBb7f1w3qixhu+Kf3+GG/wXZ/hcATmymWAW5CHa32wT9"
    "owxvXYn0OEVkzKCw11L67qpPOuO1uviCuo/0GXGll51wNWVtXJqk7jYGLA+QW8qhSf9ckQ9euDvu"
    "abJtPnHt20jWd293x0x5qoe/dFPVYCq39+6BzVIJTF1KYrNZDMeLzZ5t3d/KSJSvqPR39kFZ13bd"
    "PnHEARviT1CJBCKYYglDd4MXtOU0RlHgujkA8QV85kmpCbGiRCTfy057Yk5yRRgnf8iqnWo+Kuw0"
    "UaJ+/Orh/F1GCXj57TRV60j0cYHHXhR2z3MMa33EbthlvFAKeD+DBPDAa48Vpdk1krlxIUEBzVeA"
    "CczOvurI+Pe3HXOU5R4zoafr09h4Y02aoEWCdEzW+21NxY5LQxP/IOR/3+F2/wV4/lZATmymZUSM"
    "h85SD+NzgYy1iPhga2Bg365BpkKutQT5n15V/2C5ZzsQjQIR9+NxRuyNie3tigC98ztcjxJKwDMM"
    "WZhirI3oHIjrNumh6P0ViCY+z3r9H7qubgmWQL10Uk09p9ULDd6QC3ZwuV9wFIHw7tdjGmE6n1yk"
    "0YjY9X7mymSwR9QL+8TOa5GpywXw38pzEsDNejpuUHHKQrV6HU8MuzEPkU/O6uzB3C75CwfrFaqb"
    "CRE/Hsoz/KXCMKPCSUzTb2IcSVuG6VHBclSYBhIRoJ4ItRyYq36pWLsSwkh6uTQRxgS5P12s6+ro"
    "k+dUMND4ZXYrzsH9Bs9z7k4tMO6tjq28SdcgrLeGkLgPoj/P5XJ/K7H8rYBOYvmCWmhChbinBmXL"
    "+FiIg8okNMgQnnywX9MDekTfhZJLrVIn6WPXXXrKFUj9tVZhcBd4n45iUTEAseqJF5zAWqmQajTu"
    "zdedyFYp6mRthQ+SLZUwTZkf8TnH3y5F1h+0liizWF15pOTjTESs8Qewi3+nGRaQQazzcqf1jImt"
    "twxeDDGSSiWxx5g+M8uQLlwx07FqKmoodIACoUJnmQV3aBi6N4Jh2AqYs9AgOwjCBFShi+5wOGG+"
    "zR7r20v977KzXR48nGb0MCoaKDpYTihE0bw4rtwqRaJywCOWmNFhpvQGSI6vETPjLXEmgMzR9p4x"
    "yd/W8fObavqwqOG/4K9vRhgVlwljllAj0e7DcV5SzgM+4z//2Q==";

static int check_dcp_metadata(const AVFrame *frame, const char *label)
{
    if (frame->format != AV_PIX_FMT_XYZ12LE ||
        frame->color_primaries != AVCOL_PRI_SMPTEST428_1 ||
        frame->color_trc != AVCOL_TRC_SMPTEST428_1 ||
        frame->colorspace != AVCOL_SPC_RGB ||
        frame->color_range != AVCOL_RANGE_JPEG) {
        fprintf(stderr,
                "%s: format=%s primaries=%s trc=%s colorspace=%s range=%s\n",
                label, av_get_pix_fmt_name(frame->format),
                av_color_primaries_name(frame->color_primaries),
                av_color_transfer_name(frame->color_trc),
                av_color_space_name(frame->colorspace),
                av_color_range_name(frame->color_range));
        return -1;
    }
    printf("  [PASS] %s: XYZ12LE, SMPTE 428-1 metadata, full-range XYZ\n", label);
    return 0;
}

static int decode_and_check(const uint8_t *data, int size, const char *label)
{
    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    AVCodecContext *avctx = NULL;
    AVPacket *pkt = NULL;
    AVFrame *frame = NULL;
    int ret = AVERROR(ENOMEM);

    if (!codec)
        return -1;
    avctx = avcodec_alloc_context3(codec);
    pkt = av_packet_alloc();
    frame = av_frame_alloc();
    if (!avctx || !pkt || !frame)
        goto fail;
    ret = avcodec_open2(avctx, codec, NULL);
    if (ret < 0)
        goto fail;
    ret = av_new_packet(pkt, size);
    if (ret < 0)
        goto fail;
    memcpy(pkt->data, data, size);
    ret = avcodec_send_packet(avctx, pkt);
    if (ret < 0)
        goto fail;
    ret = avcodec_receive_frame(avctx, frame);
    if (ret < 0 || check_dcp_metadata(frame, label) < 0)
        goto fail;

    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&avctx);
    return 0;

fail:
    fprintf(stderr, "%s: decoder failure (%d)\n", label, ret);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&avctx);
    return -1;
}

static int decode_packet(AVCodecContext *ctx, AVFrame *frame,
                         const uint8_t *data, int size)
{
    AVPacket *pkt = av_packet_alloc();
    int ret = pkt ? av_new_packet(pkt, size) : AVERROR(ENOMEM);

    if (ret >= 0) {
        memcpy(pkt->data, data, size);
        av_frame_unref(frame);
        ret = avcodec_send_packet(ctx, pkt);
        if (ret >= 0)
            ret = avcodec_receive_frame(ctx, frame);
    }
    av_packet_free(&pkt);
    return ret;
}

static int check_dcp_to_rgb(const uint8_t *dcp, int dcp_size)
{
    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    AVFrame *frame = av_frame_alloc();
    FILE *file = fopen("R:/samples/jpeg2000/f_rgb24.j2k", "rb");
    uint8_t rgb[65536];
    int size = file ? (int)fread(rgb, 1, sizeof(rgb), file) : 0;
    int ret = -1;

    if (file)
        fclose(file);
    if (!ctx || !frame || size <= 0 || size == sizeof(rgb))
        goto done;
    if (avcodec_open2(ctx, codec, NULL) < 0 ||
        decode_packet(ctx, frame, dcp, dcp_size) < 0 ||
        check_dcp_metadata(frame, "DCP before RGB transition") < 0 ||
        decode_packet(ctx, frame, rgb, size) < 0)
        goto done;
    if (frame->color_primaries == AVCOL_PRI_SMPTE428 ||
        frame->color_trc == AVCOL_TRC_SMPTE428) {
        fprintf(stderr, "RGB after DCP inherited XYZ colorimetry\n");
        goto done;
    }
    printf("  [PASS] RGB after DCP has independent colorimetry\n");
    ret = 0;

done:
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    return ret;
}

int main(void)
{
    uint8_t codestream[2048];
    uint8_t fallback_stream[2048];
    int size;

    av_log_set_level(AV_LOG_ERROR);
    size = av_base64_decode(codestream, dcp_xyz12_base64, sizeof(codestream));
    assert(size > 0 && size < (int)sizeof(codestream));
    assert(codestream[0] == 0xFF && codestream[1] == 0x4F);
    assert(codestream[3] == 0x51 && codestream[6] == 0x00 && codestream[7] == 0x03);
    memcpy(fallback_stream, codestream, size);

    /* SIZ: Xsiz=17 and XOsiz=1.  nvjpeg2k rejects the non-zero origin and
     * must route this otherwise valid DCI XYZ stream through jpeg2000. */
    fallback_stream[8] = 0;
    fallback_stream[9] = 0;
    fallback_stream[10] = 0;
    fallback_stream[11] = 17;
    fallback_stream[16] = 0;
    fallback_stream[17] = 0;
    fallback_stream[18] = 0;
    fallback_stream[19] = 1;

    printf("=== T24 XYZ12LE DCP colorimetry test ===\n");
    assert(decode_and_check(codestream, size, "normal system-memory path") == 0);
    assert(decode_and_check(fallback_stream, size, "software fallback path") == 0);
    assert(check_dcp_to_rgb(codestream, size) == 0);
    assert(check_dcp_to_rgb(fallback_stream, size) == 0);
    printf("=== Summary: 4 passed, 0 failed ===\n");
    return 0;
}
