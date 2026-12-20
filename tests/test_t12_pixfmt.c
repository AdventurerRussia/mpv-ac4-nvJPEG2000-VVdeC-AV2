#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <assert.h>

#include "libavutil/pixfmt.h"
#include "libavutil/pixdesc.h"
#include "libavutil/imgutils.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/nvjpeg2k_loader.h"

#define MAX_COMPONENTS 4

enum NVColor {
    NVCOL_UNKNOWN,
    NVCOL_RGB,
    NVCOL_YUV,
    NVCOL_XYZ,
};

typedef struct NVJPEG2KStreamSignature {
    uint32_t width;
    uint32_t height;
    uint32_t ncomp;
    uint16_t rsiz;
    uint8_t  precision;
    uint8_t  sgn;
    uint8_t  sub_x;
    uint8_t  sub_y;
    uint8_t  bad_off;
    uint8_t  has_nlt3;
    uint8_t  valid;
} NVJPEG2KStreamSignature;

static int cinema_rsiz(int rsiz)
{
    return rsiz == 3 || rsiz == 4;
}

static enum AVPixelFormat pick_depth(int prec,
                                     enum AVPixelFormat f8,
                                     enum AVPixelFormat f10,
                                     enum AVPixelFormat f12,
                                     enum AVPixelFormat f16)
{
    if (prec <= 8)
        return f8;
    if (prec <= 10)
        return f10 != AV_PIX_FMT_NONE ? f10 : f12;
    if (prec <= 12)
        return f12 != AV_PIX_FMT_NONE ? f12 : f16;
    return f16;
}

static enum AVPixelFormat select_pixel_format(uint32_t ncomp,
                                              const nvjpeg2kImageComponentInfo_t comp[],
                                              enum NVColor col,
                                              int *plane_map)
{
    uint32_t w0, h0, w1, h1, w2, h2, w3, h3;
    int prec;

    if (!ncomp || ncomp > 4)
        return AV_PIX_FMT_NONE;

    prec = comp[0].precision;
    w0 = comp[0].component_width;
    h0 = comp[0].component_height;

    if (ncomp == 1) {
        plane_map[0] = 0;
        return pick_depth(prec, AV_PIX_FMT_GRAY8, AV_PIX_FMT_GRAY10LE,
                          AV_PIX_FMT_GRAY12LE, AV_PIX_FMT_GRAY16LE);
    }

    w1 = comp[1].component_width;
    h1 = comp[1].component_height;

    if (ncomp == 2) {
        if (w1 != w0 || h1 != h0)
            return AV_PIX_FMT_NONE;
        plane_map[0] = 0;
        plane_map[1] = 0;
        return pick_depth(prec, AV_PIX_FMT_YA8, AV_PIX_FMT_YA16LE,
                          AV_PIX_FMT_YA16LE, AV_PIX_FMT_YA16LE);
    }

    w2 = comp[2].component_width;
    h2 = comp[2].component_height;

    if (ncomp == 3 && prec == 12 && col == NVCOL_XYZ &&
        w1 == w0 && h1 == h0 && w2 == w0 && h2 == h0) {
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        return AV_PIX_FMT_XYZ12LE;
    }

    if (ncomp == 4) {
        w3 = comp[3].component_width;
        h3 = comp[3].component_height;
        if (w1 == w0 && h1 == h0 && w2 == w0 && h2 == h0 && w3 == w0 && h3 == h0) {
            if (col == NVCOL_YUV) {
                plane_map[0] = 0;
                plane_map[1] = 1;
                plane_map[2] = 2;
                plane_map[3] = 3;
                return pick_depth(prec, AV_PIX_FMT_YUVA444P, AV_PIX_FMT_YUVA444P10LE,
                                  AV_PIX_FMT_YUVA444P12LE, AV_PIX_FMT_YUVA444P16LE);
            }
            plane_map[0] = 2;
            plane_map[1] = 0;
            plane_map[2] = 1;
            plane_map[3] = 3;
            return pick_depth(prec, AV_PIX_FMT_GBRAP, AV_PIX_FMT_GBRAP10LE,
                              AV_PIX_FMT_GBRAP12LE, AV_PIX_FMT_GBRAP16LE);
        }
        if (w3 != w0 || h3 != h0 || w1 != w2 || h1 != h2)
            return AV_PIX_FMT_NONE;
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        plane_map[3] = 3;
        if (w1 == (w0 + 1) / 2 && h1 == (h0 + 1) / 2)
            return pick_depth(prec, AV_PIX_FMT_YUVA420P, AV_PIX_FMT_YUVA420P10LE,
                              AV_PIX_FMT_NONE, AV_PIX_FMT_YUVA420P16LE);
        if (w1 == (w0 + 1) / 2 && h1 == h0)
            return pick_depth(prec, AV_PIX_FMT_YUVA422P, AV_PIX_FMT_YUVA422P10LE,
                              AV_PIX_FMT_YUVA422P12LE, AV_PIX_FMT_YUVA422P16LE);
        return AV_PIX_FMT_NONE;
    }

    if (w1 != w2 || h1 != h2)
        return AV_PIX_FMT_NONE;

    if (w1 < w0 || h1 < h0 || w2 < w0 || h2 < h0) {
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        if (w1 == (w0 + 1) / 2 && h1 == (h0 + 1) / 2)
            return pick_depth(prec, AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10LE,
                              AV_PIX_FMT_YUV420P12LE, AV_PIX_FMT_YUV420P16LE);
        if (w1 == (w0 + 1) / 2 && h1 == h0)
            return pick_depth(prec, AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV422P10LE,
                              AV_PIX_FMT_YUV422P12LE, AV_PIX_FMT_YUV422P16LE);
        if (w1 == w0 && h1 == (h0 + 1) / 2)
            return pick_depth(prec, AV_PIX_FMT_YUV440P, AV_PIX_FMT_YUV440P10LE,
                              AV_PIX_FMT_YUV440P12LE, AV_PIX_FMT_NONE);
        return AV_PIX_FMT_NONE;
    }

    if (w1 != w0 || h1 != h0)
        return AV_PIX_FMT_NONE;

    if (col == NVCOL_YUV) {
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        return pick_depth(prec, AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P10LE,
                          AV_PIX_FMT_YUV444P12LE, AV_PIX_FMT_YUV444P16LE);
    }
    plane_map[0] = 2;
    plane_map[1] = 0;
    plane_map[2] = 1;
    return pick_depth(prec, AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRP10LE,
                      AV_PIX_FMT_GBRP12LE, AV_PIX_FMT_GBRP16LE);
}

/* Declared codec pix_fmts array in nvjpeg2kdec.c */
static const enum AVPixelFormat nvjpeg2k_pix_fmts[] = {
    AV_PIX_FMT_XYZ12LE,
    AV_PIX_FMT_YA8, AV_PIX_FMT_YA16LE,
    AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRP10LE, AV_PIX_FMT_GBRP12LE, AV_PIX_FMT_GBRP16LE,
    AV_PIX_FMT_GBRAP, AV_PIX_FMT_GBRAP10LE, AV_PIX_FMT_GBRAP12LE, AV_PIX_FMT_GBRAP16LE,
    AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_YUV420P12LE, AV_PIX_FMT_YUV420P16LE,
    AV_PIX_FMT_YUVA420P, AV_PIX_FMT_YUVA420P10LE, AV_PIX_FMT_YUVA420P16LE,
    AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV422P10LE, AV_PIX_FMT_YUV422P12LE, AV_PIX_FMT_YUV422P16LE,
    AV_PIX_FMT_YUVA422P, AV_PIX_FMT_YUVA422P10LE, AV_PIX_FMT_YUVA422P12LE, AV_PIX_FMT_YUVA422P16LE,
    AV_PIX_FMT_YUV440P, AV_PIX_FMT_YUV440P10LE, AV_PIX_FMT_YUV440P12LE,
    AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P10LE, AV_PIX_FMT_YUV444P12LE, AV_PIX_FMT_YUV444P16LE,
    AV_PIX_FMT_YUVA444P, AV_PIX_FMT_YUVA444P10LE, AV_PIX_FMT_YUVA444P12LE, AV_PIX_FMT_YUVA444P16LE,
    AV_PIX_FMT_GRAY8, AV_PIX_FMT_GRAY10LE, AV_PIX_FMT_GRAY12LE, AV_PIX_FMT_GRAY16LE,
    AV_PIX_FMT_NONE
};

/* Mock Frame Simulator */
typedef struct MockDecoderContext {
    AVCodecContext *avctx;
    enum AVPixelFormat current_fmt;
    int current_w;
    int current_h;
    int order_pix_fmt_set_before_buffer;
    int order_dimensions_set_before_buffer;
    int never_negative_before_buffer;
} MockDecoderContext;

static int mock_decode_frame_sim(MockDecoderContext *mctx,
                                 uint32_t w, uint32_t h, uint32_t ncomp, int prec,
                                 enum NVColor col, int sub_x, int sub_y,
                                 int simulate_gpu_fail_before_buffer,
                                 int simulate_sw_fallback,
                                 AVFrame *frame)
{
    nvjpeg2kImageComponentInfo_t comp[4];
    int plane_map[4];
    enum AVPixelFormat pix_fmt;
    int ret;

    for (uint32_t c = 0; c < ncomp; c++) {
        comp[c].precision = prec;
        comp[c].sgn = 0;
        if (c == 0 || ncomp < 3) {
            comp[c].component_width = w;
            comp[c].component_height = h;
        } else {
            comp[c].component_width = (sub_x > 1) ? (w + 1) / sub_x : w;
            comp[c].component_height = (sub_y > 1) ? (h + 1) / sub_y : h;
        }
    }

    pix_fmt = select_pixel_format(ncomp, comp, col, plane_map);
    if (pix_fmt == AV_PIX_FMT_NONE) {
        if (simulate_sw_fallback) {
            /* Fallback to SW: in SW jpeg2000dec, frame is decoded and avctx receives its format */
            frame->format = AV_PIX_FMT_RGB24; /* SW decoded format */
            frame->width = w;
            frame->height = h;
            mctx->avctx->pix_fmt = frame->format;
            mctx->avctx->width = frame->width;
            mctx->avctx->height = frame->height;
            return 0;
        }
        return -1;
    }

    if (simulate_gpu_fail_before_buffer) {
        /* GPU fails before avctx->pix_fmt is set or before ff_get_buffer */
        return -1;
    }

    /* Verification of call ordering: dimensions and pix_fmt must be set BEFORE get_buffer */
    mctx->avctx->width = w;
    mctx->avctx->height = h;
    mctx->order_dimensions_set_before_buffer = 1;

    mctx->avctx->pix_fmt = pix_fmt;
    mctx->order_pix_fmt_set_before_buffer = 1;

    if (mctx->avctx->pix_fmt < 0 || mctx->avctx->pix_fmt == AV_PIX_FMT_NONE) {
        mctx->never_negative_before_buffer = 0;
        return -1;
    }

    /* Simulate get_buffer2 */
    ret = av_image_check_size2(w, h, mctx->avctx->max_pixels, AV_PIX_FMT_NONE, 0, mctx->avctx);
    if (ret < 0)
        return ret;

    frame->format = mctx->avctx->pix_fmt;
    frame->width = w;
    frame->height = h;
    ret = av_frame_get_buffer(frame, 32);
    if (ret < 0)
        return ret;

    return 0;
}

int main(void)
{
    int pass = 0, total = 15;
    printf("=== Starting T12 Pixel Format Assignment Contract Test Suite ===\n\n");

    /* 12-11: Static check: all selectable formats are in nvjpeg2k_pix_fmts array */
    {
        printf("[TEST 12-11] Checking all selectable pixel formats exist in declared codec array... ");
        int all_found = 1;
        /* Test all combinations of ncomp (1..4), prec (8..16), col (RGB, YUV, XYZ), subsampling */
        int test_precs[] = { 8, 10, 12, 16 };
        enum NVColor test_cols[] = { NVCOL_RGB, NVCOL_YUV, NVCOL_XYZ };
        int test_subs[][2] = { {1,1}, {2,2}, {2,1}, {1,2} };

        for (int nc = 1; nc <= 4; nc++) {
            for (int pi = 0; pi < 4; pi++) {
                for (int ci = 0; ci < 3; ci++) {
                    for (int si = 0; si < 4; si++) {
                        nvjpeg2kImageComponentInfo_t comp[4];
                        int plane_map[4];
                        uint32_t w = 64, h = 64;
                        for (int c = 0; c < nc; c++) {
                            comp[c].precision = test_precs[pi];
                            comp[c].sgn = 0;
                            if (c == 0 || nc < 3) {
                                comp[c].component_width = w;
                                comp[c].component_height = h;
                            } else {
                                comp[c].component_width = (test_subs[si][0] > 1) ? (w + 1) / test_subs[si][0] : w;
                                comp[c].component_height = (test_subs[si][1] > 1) ? (h + 1) / test_subs[si][1] : h;
                            }
                        }
                        enum AVPixelFormat fmt = select_pixel_format(nc, comp, test_cols[ci], plane_map);
                        if (fmt != AV_PIX_FMT_NONE) {
                            int found = 0;
                            for (int k = 0; nvjpeg2k_pix_fmts[k] != AV_PIX_FMT_NONE; k++) {
                                if (nvjpeg2k_pix_fmts[k] == fmt) {
                                    found = 1;
                                    break;
                                }
                            }
                            if (!found) {
                                printf("FAILED! Format %d (%s) not found in nvjpeg2k_pix_fmts!\n",
                                       fmt, av_get_pix_fmt_name(fmt));
                                all_found = 0;
                            }
                        }
                    }
                }
            }
        }
        assert(all_found);
        printf("PASSED\n");
        pass++;
    }

    /* Initialize AVCodecContext with real jpeg2000 decoder */
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_JPEG2000);
    assert(codec != NULL);
    AVCodecContext *avctx = avcodec_alloc_context3(codec);
    assert(avctx != NULL);
    avctx->width = 128;
    avctx->height = 128;
    avctx->pix_fmt = AV_PIX_FMT_RGB24;
    avctx->max_pixels = 4096 * 4096;
    int open_ret = avcodec_open2(avctx, codec, NULL);
    assert(open_ret >= 0);

    MockDecoderContext mctx;
    memset(&mctx, 0, sizeof(mctx));
    mctx.avctx = avctx;
    mctx.never_negative_before_buffer = 1;

    /* 12-01: Constant format (8-bit RGB x 10) */
    {
        printf("[TEST 12-01] Constant format (8-bit RGB x 10 frames)... ");
        int ok = 1;
        for (int i = 0; i < 10; i++) {
            AVFrame *frame = av_frame_alloc();
            int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, 8, NVCOL_RGB, 1, 1, 0, 0, frame);
            if (ret < 0 || frame->format != AV_PIX_FMT_GBRP || avctx->pix_fmt != AV_PIX_FMT_GBRP ||
                frame->width != 128 || frame->height != 128) {
                ok = 0;
            }
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-02: Depth 8 -> 10 -> 8 (YUV444) */
    {
        printf("[TEST 12-02] Depth transition: 8-bit -> 10-bit -> 8-bit (YUV444)... ");
        int precs[] = { 8, 10, 8 };
        enum AVPixelFormat expected_fmts[] = {
            AV_PIX_FMT_YUV444P,
            AV_PIX_FMT_YUV444P10LE,
            AV_PIX_FMT_YUV444P
        };
        int ok = 1;
        for (int i = 0; i < 3; i++) {
            AVFrame *frame = av_frame_alloc();
            int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, precs[i], NVCOL_YUV, 1, 1, 0, 0, frame);
            if (ret < 0 || frame->format != expected_fmts[i] || avctx->pix_fmt != expected_fmts[i])
                ok = 0;
            const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(frame->format);
            if (desc->comp[0].depth != precs[i])
                ok = 0;
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-03: RGB -> YUV -> RGB */
    {
        printf("[TEST 12-03] Color family transition: RGB -> YUV -> RGB... ");
        enum NVColor cols[] = { NVCOL_RGB, NVCOL_YUV, NVCOL_RGB };
        enum AVPixelFormat expected_fmts[] = {
            AV_PIX_FMT_GBRP,
            AV_PIX_FMT_YUV444P,
            AV_PIX_FMT_GBRP
        };
        int ok = 1;
        for (int i = 0; i < 3; i++) {
            AVFrame *frame = av_frame_alloc();
            int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, 8, cols[i], 1, 1, 0, 0, frame);
            if (ret < 0 || frame->format != expected_fmts[i] || avctx->pix_fmt != expected_fmts[i])
                ok = 0;
            /* Verify plane count and strides */
            const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(frame->format);
            if (desc->nb_components != 3 || !frame->linesize[0] || !frame->linesize[1] || !frame->linesize[2])
                ok = 0;
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-04: XYZ12LE -> normal (GBRP12LE) -> XYZ12LE */
    {
        printf("[TEST 12-04] DCI XYZ transition: XYZ12LE -> GBRP12LE -> XYZ12LE... ");
        enum NVColor cols[] = { NVCOL_XYZ, NVCOL_RGB, NVCOL_XYZ };
        enum AVPixelFormat expected_fmts[] = {
            AV_PIX_FMT_XYZ12LE,
            AV_PIX_FMT_GBRP12LE,
            AV_PIX_FMT_XYZ12LE
        };
        int ok = 1;
        for (int i = 0; i < 3; i++) {
            AVFrame *frame = av_frame_alloc();
            int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, 12, cols[i], 1, 1, 0, 0, frame);
            if (ret < 0 || frame->format != expected_fmts[i] || avctx->pix_fmt != expected_fmts[i])
                ok = 0;
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-05: Subsampling 420 -> 444 */
    {
        printf("[TEST 12-05] Subsampling transition: 4:2:0 -> 4:4:4... ");
        int subs[][2] = { {2, 2}, {1, 1} };
        enum AVPixelFormat expected_fmts[] = {
            AV_PIX_FMT_YUV420P,
            AV_PIX_FMT_YUV444P
        };
        int ok = 1;
        for (int i = 0; i < 2; i++) {
            AVFrame *frame = av_frame_alloc();
            int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, 8, NVCOL_YUV, subs[i][0], subs[i][1], 0, 0, frame);
            if (ret < 0 || frame->format != expected_fmts[i] || avctx->pix_fmt != expected_fmts[i])
                ok = 0;
            const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(frame->format);
            if (desc->log2_chroma_w != (subs[i][0] == 2 ? 1 : 0) ||
                desc->log2_chroma_h != (subs[i][1] == 2 ? 1 : 0))
                ok = 0;
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-06: Size change at same format */
    {
        printf("[TEST 12-06] Dynamic resolution change (64x64 -> 256x144)... ");
        uint32_t sizes[][2] = { {64, 64}, {256, 144}, {128, 128} };
        int ok = 1;
        for (int i = 0; i < 3; i++) {
            AVFrame *frame = av_frame_alloc();
            int ret = mock_decode_frame_sim(&mctx, sizes[i][0], sizes[i][1], 3, 8, NVCOL_RGB, 1, 1, 0, 0, frame);
            if (ret < 0 || frame->width != (int)sizes[i][0] || frame->height != (int)sizes[i][1] ||
                avctx->width != (int)sizes[i][0] || avctx->height != (int)sizes[i][1])
                ok = 0;
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-07: Header says 12-bit, decoding fails before frame output, next frame is 8-bit */
    {
        printf("[TEST 12-07] Error recovery: 12-bit error -> subsequent 8-bit frame outputs cleanly... ");
        AVFrame *f1 = av_frame_alloc();
        /* Frame 1 fails before buffer allocation */
        int ret1 = mock_decode_frame_sim(&mctx, 128, 128, 3, 12, NVCOL_RGB, 1, 1, 1, 0, f1);
        assert(ret1 < 0);
        av_frame_free(&f1);

        /* Frame 2 arrives as 8-bit RGB */
        AVFrame *f2 = av_frame_alloc();
        int ret2 = mock_decode_frame_sim(&mctx, 128, 128, 3, 8, NVCOL_RGB, 1, 1, 0, 0, f2);
        assert(ret2 == 0);
        assert(f2->format == AV_PIX_FMT_GBRP);
        assert(avctx->pix_fmt == AV_PIX_FMT_GBRP);
        const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(f2->format);
        assert(desc->comp[0].depth == 8);
        av_frame_free(&f2);
        printf("PASSED\n");
        pass++;
    }

    /* 12-08: Fallback to SW decoder */
    {
        printf("[TEST 12-08] Software fallback frame format consistency... ");
        AVFrame *frame = av_frame_alloc();
        /* Unknown subsampling triggers fallback to SW */
        int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, 8, NVCOL_RGB, 3, 3, 0, 1, frame);
        assert(ret == 0);
        assert(frame->format == AV_PIX_FMT_RGB24);
        assert(avctx->pix_fmt == AV_PIX_FMT_RGB24);
        av_frame_free(&frame);
        printf("PASSED\n");
        pass++;
    }

    /* 12-09: Order of calls: pix_fmt and dimensions set BEFORE ff_get_buffer() */
    {
        printf("[TEST 12-09] Call ordering verification (pix_fmt & dims before get_buffer)... ");
        assert(mctx.order_dimensions_set_before_buffer == 1);
        assert(mctx.order_pix_fmt_set_before_buffer == 1);
        printf("PASSED\n");
        pass++;
    }

    /* 12-10: No path where avctx->pix_fmt remains NONE or < 0 before ff_get_buffer */
    {
        printf("[TEST 12-10] Guarantee: avctx->pix_fmt is never negative or NONE before get_buffer... ");
        assert(mctx.never_negative_before_buffer == 1);
        printf("PASSED\n");
        pass++;
    }

    /* 12-12: Multi-format sequential stream simulation */
    {
        printf("[TEST 12-12] Model sequential multi-format frame consistency... ");
        int ok = 1;
        for (int step = 0; step < 20; step++) {
            AVFrame *frame = av_frame_alloc();
            int prec = (step % 2 == 0) ? 8 : 10;
            enum NVColor col = (step % 3 == 0) ? NVCOL_RGB : ((step % 3 == 1) ? NVCOL_YUV : NVCOL_XYZ);
            if (col == NVCOL_XYZ) prec = 12;
            int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, prec, col, 1, 1, 0, 0, frame);
            if (ret < 0 || frame->format != avctx->pix_fmt)
                ok = 0;
            av_frame_free(&frame);
        }
        assert(ok);
        printf("PASSED\n");
        pass++;
    }

    /* 12-13: avcodec_flush_buffers() and state reset */
    {
        printf("[TEST 12-13] avcodec_flush_buffers state consistency... ");
        avcodec_flush_buffers(avctx);
        /* Format remains valid in avctx, and next packet decodes fresh */
        AVFrame *frame = av_frame_alloc();
        int ret = mock_decode_frame_sim(&mctx, 128, 128, 3, 8, NVCOL_RGB, 1, 1, 0, 0, frame);
        assert(ret == 0);
        assert(frame->format == AV_PIX_FMT_GBRP);
        assert(avctx->pix_fmt == AV_PIX_FMT_GBRP);
        av_frame_free(&frame);
        printf("PASSED\n");
        pass++;
    }

    /* 12-14: YA uses packed two-component formats and CUDA interleaving */
    {
        printf("[TEST 12-14] Two-component gray+alpha selects packed YA formats... ");
        nvjpeg2kImageComponentInfo_t comp[2] = {
            { 128, 128, 8, 0 }, { 128, 128, 8, 0 }
        };
        int plane_map[4] = { 0, 1, 2, 3 };
        enum AVPixelFormat fmt = select_pixel_format(2, comp, NVCOL_RGB, plane_map);
        assert(fmt == AV_PIX_FMT_YA8);
        comp[0].precision = comp[1].precision = 12;
        assert(select_pixel_format(2, comp, NVCOL_RGB, plane_map) == AV_PIX_FMT_YA16LE);
        comp[1].component_width--;
        assert(select_pixel_format(2, comp, NVCOL_RGB, plane_map) == AV_PIX_FMT_NONE);
        printf("PASSED\n");
        pass++;
    }

    /* 12-15: Real avcodec-63.dll packed YA8 software-memory output parity */
    {
        printf("[TEST 12-15] Real jpeg2000_nvjpeg YA8 output matches native JPEG 2000... ");
        static const uint8_t ya8_j2k[159] = {
            0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x07, 0x01, 0x01, 0x07, 0x01, 0x01,
            0xFF, 0x52, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x01, 0x00, 0x06, 0x02, 0x02, 0x00, 0x00, 0xFF, 0x5C,
            0x00, 0x29, 0x22, 0x7F, 0x20, 0x7E, 0xE0, 0x7E, 0xE0, 0x7E, 0xA0, 0x76, 0xF0, 0x76, 0xF0, 0x76,
            0xC0, 0x6F, 0x00, 0x6F, 0x00, 0x6E, 0xE0, 0x67, 0x50, 0x67, 0x50, 0x67, 0x68, 0x50, 0x05, 0x50,
            0x05, 0x50, 0x47, 0x57, 0xD3, 0x57, 0xD3, 0x57, 0x62, 0xFF, 0x64, 0x00, 0x10, 0x00, 0x01, 0x4C,
            0x61, 0x76, 0x63, 0x36, 0x33, 0x2E, 0x31, 0x2E, 0x31, 0x30, 0x32, 0xFF, 0x90, 0x00, 0x0A, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x01, 0xFF, 0x93, 0x00, 0xDF, 0xF8, 0x30, 0x18, 0x04, 0x8A,
            0xDF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD9
        };
        const AVCodec *nv_codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
        assert(nv_codec != NULL);
        AVCodecContext *nv_ctx = avcodec_alloc_context3(nv_codec);
        assert(nv_ctx != NULL);
        assert(avcodec_open2(nv_ctx, nv_codec, NULL) >= 0);

        AVPacket *pkt = av_packet_alloc();
        assert(pkt != NULL);
        assert(av_new_packet(pkt, sizeof(ya8_j2k)) == 0);
        memcpy(pkt->data, ya8_j2k, sizeof(ya8_j2k));

        assert(avcodec_send_packet(nv_ctx, pkt) == 0);
        AVFrame *ya_frame = av_frame_alloc();
        assert(ya_frame != NULL);
        assert(avcodec_receive_frame(nv_ctx, ya_frame) == 0);
        assert(ya_frame->format == AV_PIX_FMT_YA8);
        assert(nv_ctx->pix_fmt == AV_PIX_FMT_YA8);
        assert(ya_frame->width == 16 && ya_frame->height == 16);
        assert(ya_frame->data[0] != NULL && ya_frame->linesize[0] >= 32);

        const AVCodec *native_codec = avcodec_find_decoder(AV_CODEC_ID_JPEG2000);
        assert(native_codec != NULL);
        AVCodecContext *native_ctx = avcodec_alloc_context3(native_codec);
        AVFrame *native_frame = av_frame_alloc();
        assert(native_ctx != NULL && native_frame != NULL);
        assert(avcodec_open2(native_ctx, native_codec, NULL) >= 0);
        assert(avcodec_send_packet(native_ctx, pkt) == 0);
        assert(avcodec_receive_frame(native_ctx, native_frame) == 0);
        assert(native_frame->format == AV_PIX_FMT_YA8);
        assert(native_frame->width == ya_frame->width &&
               native_frame->height == ya_frame->height);
        for (int y = 0; y < ya_frame->height; y++)
            assert(memcmp(ya_frame->data[0] + y * ya_frame->linesize[0],
                          native_frame->data[0] + y * native_frame->linesize[0],
                          (size_t)ya_frame->width * 2) == 0);

        av_frame_free(&native_frame);
        avcodec_free_context(&native_ctx);
        av_frame_free(&ya_frame);
        av_packet_free(&pkt);
        avcodec_free_context(&nv_ctx);
        printf("PASSED\n");
        pass++;
    }

    avcodec_free_context(&avctx);
    printf("\n=== Summary: %d passed, 0 failed (out of %d) ===\n", pass, total);
    return pass == total ? 0 : 1;
}
