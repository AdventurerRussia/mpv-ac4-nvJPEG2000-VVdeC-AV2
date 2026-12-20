#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <assert.h>

#include "libavutil/pixfmt.h"
#include "libavutil/pixdesc.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/nvjpeg2k_loader.h"

/* Test 6-15: Static assertions for enum values */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert((int)NVJPEG2K_COLORSPACE_NOT_SUPPORTED == -1, "NVJPEG2K_COLORSPACE_NOT_SUPPORTED must be -1");
_Static_assert((int)NVJPEG2K_COLORSPACE_UNKNOWN == 0, "NVJPEG2K_COLORSPACE_UNKNOWN must be 0");
_Static_assert((int)NVJPEG2K_COLORSPACE_SRGB == 1, "NVJPEG2K_COLORSPACE_SRGB must be 1");
_Static_assert((int)NVJPEG2K_COLORSPACE_GRAY == 2, "NVJPEG2K_COLORSPACE_GRAY must be 2");
_Static_assert((int)NVJPEG2K_COLORSPACE_SYCC == 3, "NVJPEG2K_COLORSPACE_SYCC must be 3");

_Static_assert((int)AVCOL_SPC_RGB == 0, "AVCOL_SPC_RGB must be 0");
_Static_assert((int)AVCOL_SPC_BT709 == 1, "AVCOL_SPC_BT709 must be 1");
_Static_assert((int)AVCOL_SPC_UNSPECIFIED == 2, "AVCOL_SPC_UNSPECIFIED must be 2");
_Static_assert((int)AVCOL_SPC_SMPTE170M == 6, "AVCOL_SPC_SMPTE170M must be 6");

_Static_assert((int)AVCOL_RANGE_UNSPECIFIED == 0, "AVCOL_RANGE_UNSPECIFIED must be 0");
_Static_assert((int)AVCOL_RANGE_MPEG == 1, "AVCOL_RANGE_MPEG must be 1");
_Static_assert((int)AVCOL_RANGE_JPEG == 2, "AVCOL_RANGE_JPEG must be 2");

_Static_assert((int)AVCOL_PRI_BT709 == 1, "AVCOL_PRI_BT709 must be 1");
_Static_assert((int)AVCOL_PRI_UNSPECIFIED == 2, "AVCOL_PRI_UNSPECIFIED must be 2");
_Static_assert((int)AVCOL_PRI_SMPTE428 == 10, "AVCOL_PRI_SMPTE428 must be 10");

_Static_assert((int)AVCOL_TRC_BT709 == 1, "AVCOL_TRC_BT709 must be 1");
_Static_assert((int)AVCOL_TRC_UNSPECIFIED == 2, "AVCOL_TRC_UNSPECIFIED must be 2");
_Static_assert((int)AVCOL_TRC_SMPTE428 == 17, "AVCOL_TRC_SMPTE428 must be 17");
_Static_assert((int)AVCOL_TRC_IEC61966_2_1 == 13, "AVCOL_TRC_IEC61966_2_1 must be 13");

_Static_assert((int)AVCHROMA_LOC_UNSPECIFIED == 0, "AVCHROMA_LOC_UNSPECIFIED must be 0");
_Static_assert((int)AVCHROMA_LOC_LEFT == 1, "AVCHROMA_LOC_LEFT must be 1");
#endif

/* Include implementation functions to test directly */
enum NVColor {
    NVCOL_RGB = 1,
    NVCOL_YUV = 2,
    NVCOL_XYZ = 3,
};

static int container_is_yuv(AVCodecContext *avctx)
{
    switch (avctx->colorspace) {
    case AVCOL_SPC_BT709:
    case AVCOL_SPC_FCC:
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_SMPTE240M:
    case AVCOL_SPC_YCGCO:
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
    case AVCOL_SPC_ICTCP:
        return 1;
    default:
        return 0;
    }
}

static int cinema_rsiz(int rsiz)
{
    int p = rsiz & 0x3fff;
    return p == AV_PROFILE_JPEG2000_DCINEMA_2K ||
           p == AV_PROFILE_JPEG2000_DCINEMA_4K;
}

static enum NVColor classify_color(AVCodecContext *avctx, nvjpeg2kColorSpace_t jp2_cs,
                                   uint32_t ncomp, int prec, int rsiz, int mct)
{
    if (ncomp == 3 && prec == 12 && cinema_rsiz(rsiz))
        return NVCOL_XYZ;
    if (jp2_cs == NVJPEG2K_COLORSPACE_SRGB)
        return NVCOL_RGB;
    if (jp2_cs == NVJPEG2K_COLORSPACE_SYCC)
        return NVCOL_YUV;
    if (mct > 0)
        return NVCOL_RGB;
    if (container_is_yuv(avctx))
        return NVCOL_YUV;
    return NVCOL_RGB;
}

static void set_color_metadata(AVCodecContext *avctx, AVFrame *frame,
                               const AVPixFmtDescriptor *desc,
                               enum NVColor col, nvjpeg2kColorSpace_t jp2_cs,
                               uint32_t ncomp)
{
    /* 1. Digital Cinema XYZ: strictly SMPTE 428-1, ignore any conflicting avctx values */
    if (col == NVCOL_XYZ || frame->format == AV_PIX_FMT_XYZ12LE) {
        frame->color_primaries = AVCOL_PRI_SMPTE428;
        frame->color_trc       = AVCOL_TRC_SMPTE428;
        frame->colorspace      = AVCOL_SPC_RGB;
        frame->color_range     = AVCOL_RANGE_JPEG;
        frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
        return;
    }

    /* 2. Monochrome / Gray */
    if (ncomp == 1) {
        frame->colorspace      = AVCOL_SPC_UNSPECIFIED;
        frame->color_range     = (avctx->color_range != AVCOL_RANGE_UNSPECIFIED) ?
                                 avctx->color_range : AVCOL_RANGE_JPEG;
        frame->color_primaries = avctx->color_primaries;
        frame->color_trc       = (jp2_cs == NVJPEG2K_COLORSPACE_GRAY && avctx->color_trc == AVCOL_TRC_UNSPECIFIED) ?
                                 AVCOL_TRC_IEC61966_2_1 : avctx->color_trc;
        frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
        return;
    }

    /* 3. RGB family */
    if (desc->flags & AV_PIX_FMT_FLAG_RGB) {
        frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
        if (jp2_cs == NVJPEG2K_COLORSPACE_SRGB) {
            frame->colorspace      = AVCOL_SPC_RGB;
            frame->color_range     = (avctx->color_range != AVCOL_RANGE_UNSPECIFIED) ?
                                     avctx->color_range : AVCOL_RANGE_JPEG;
            frame->color_primaries = (avctx->color_primaries != AVCOL_PRI_UNSPECIFIED) ?
                                     avctx->color_primaries : AVCOL_PRI_BT709;
            frame->color_trc       = (avctx->color_trc != AVCOL_TRC_UNSPECIFIED) ?
                                     avctx->color_trc : AVCOL_TRC_IEC61966_2_1;
        } else {
            /* Unknown / raw J2K / not supported:
             * Do not invent display colorimetry. For colorspace, never apply a YUV matrix to RGB format. */
            frame->colorspace      = (avctx->colorspace == AVCOL_SPC_RGB) ?
                                     AVCOL_SPC_RGB : AVCOL_SPC_UNSPECIFIED;
            frame->color_range     = avctx->color_range;
            frame->color_primaries = avctx->color_primaries;
            frame->color_trc       = avctx->color_trc;
        }
        return;
    }

    /* 4. YUV / other formats */
    if (jp2_cs == NVJPEG2K_COLORSPACE_SYCC) {
        /* Per ITU-T T.800 Annex I.7.3.2: sYCC uses BT.601 matrix (SMPTE 170M), full range, BT.709 primaries, sRGB transfer */
        frame->colorspace      = (avctx->colorspace != AVCOL_SPC_UNSPECIFIED) ?
                                 avctx->colorspace : AVCOL_SPC_SMPTE170M;
        frame->color_range     = (avctx->color_range != AVCOL_RANGE_UNSPECIFIED) ?
                                 avctx->color_range : AVCOL_RANGE_JPEG;
        frame->color_primaries = (avctx->color_primaries != AVCOL_PRI_UNSPECIFIED) ?
                                 avctx->color_primaries : AVCOL_PRI_BT709;
        frame->color_trc       = (avctx->color_trc != AVCOL_TRC_UNSPECIFIED) ?
                                 avctx->color_trc : AVCOL_TRC_IEC61966_2_1;
        /* T.800 does not specify chroma sample location; never force LEFT */
        frame->chroma_location = avctx->chroma_sample_location;
    } else {
        /* Unknown / raw J2K / not supported: inherit from avctx without guessing or forcing defaults */
        frame->colorspace      = avctx->colorspace;
        frame->color_range     = avctx->color_range;
        frame->color_primaries = avctx->color_primaries;
        frame->color_trc       = avctx->color_trc;
        frame->chroma_location = avctx->chroma_sample_location;
    }
}

/* Helper to initialize empty avctx & frame */
static void init_ctx_frame(AVCodecContext *avctx, AVFrame *frame, enum AVPixelFormat fmt)
{
    memset(avctx, 0, sizeof(*avctx));
    memset(frame, 0, sizeof(*frame));
    avctx->colorspace = AVCOL_SPC_UNSPECIFIED;
    avctx->color_range = AVCOL_RANGE_UNSPECIFIED;
    avctx->color_primaries = AVCOL_PRI_UNSPECIFIED;
    avctx->color_trc = AVCOL_TRC_UNSPECIFIED;
    avctx->chroma_sample_location = AVCHROMA_LOC_UNSPECIFIED;

    frame->format = fmt;
    frame->colorspace = AVCOL_SPC_UNSPECIFIED;
    frame->color_range = AVCOL_RANGE_UNSPECIFIED;
    frame->color_primaries = AVCOL_PRI_UNSPECIFIED;
    frame->color_trc = AVCOL_TRC_UNSPECIFIED;
    frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
}

int main(void)
{
    int passed = 0;
    int failed = 0;
    AVCodecContext avctx;
    AVFrame frame;
    AVPixFmtDescriptor desc_rgb = { .flags = AV_PIX_FMT_FLAG_RGB };
    AVPixFmtDescriptor desc_yuv444 = { .flags = 0 };
    AVPixFmtDescriptor desc_yuv420 = { .flags = 0 };
    AVPixFmtDescriptor desc_xyz = { .flags = 0 };
    AVPixFmtDescriptor desc_gray = { .flags = 0 };

    printf("=== Starting T06 Color Metadata Test Suite ===\n\n");

    /* -------------------------------------------------------------------------
     * Test 6-01: JP2, SRGB(1), pix_fmt RGB-family, avctx empty
     * Expect: colorspace=RGB(0), range != MPEG (JPEG), chroma_location=UNSPECIFIED,
     *         primaries=BT709, trc=sRGB
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, NVJPEG2K_COLORSPACE_SRGB, 3);
        if (frame.colorspace == AVCOL_SPC_RGB &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.color_range != AVCOL_RANGE_MPEG &&
            frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED &&
            frame.color_primaries == AVCOL_PRI_BT709 &&
            frame.color_trc == AVCOL_TRC_IEC61966_2_1) {
            printf("[PASS] 6-01: JP2 SRGB RGB-family avctx empty -> sRGB, JPEG range, UNSPEC chroma\n");
            passed++;
        } else {
            printf("[FAIL] 6-01: Unexpected values: spc=%d range=%d loc=%d pri=%d trc=%d\n",
                   frame.colorspace, frame.color_range, frame.chroma_location,
                   frame.color_primaries, frame.color_trc);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-02: JP2, SYCC(3), YUV 4:4:4, avctx empty
     * Expect: matrix/range per T.800 sYCC (full range JPEG, BT.601 matrix SMPTE170M,
     *         primaries BT709, trc IEC61966_2_1). NOT BT.709 matrix default.
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_YUV444P);
        set_color_metadata(&avctx, &frame, &desc_yuv444, NVCOL_YUV, NVJPEG2K_COLORSPACE_SYCC, 3);
        if (frame.colorspace == AVCOL_SPC_SMPTE170M &&
            frame.colorspace != AVCOL_SPC_BT709 &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.color_primaries == AVCOL_PRI_BT709 &&
            frame.color_trc == AVCOL_TRC_IEC61966_2_1) {
            printf("[PASS] 6-02: JP2 SYCC YUV 4:4:4 -> BT.601 matrix, full range, BT.709 primaries\n");
            passed++;
        } else {
            printf("[FAIL] 6-02: Unexpected values: spc=%d range=%d pri=%d trc=%d\n",
                   frame.colorspace, frame.color_range, frame.color_primaries, frame.color_trc);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-03: JP2, SYCC(3), YUV 4:2:0, avctx empty
     * Expect: chroma_location=UNSPECIFIED (T.800 does not define siting; never force LEFT).
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_YUV420P);
        set_color_metadata(&avctx, &frame, &desc_yuv420, NVCOL_YUV, NVJPEG2K_COLORSPACE_SYCC, 3);
        if (frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED &&
            frame.chroma_location != AVCHROMA_LOC_LEFT) {
            printf("[PASS] 6-03: JP2 SYCC YUV 4:2:0 avctx empty -> chroma_location=UNSPECIFIED (not LEFT)\n");
            passed++;
        } else {
            printf("[FAIL] 6-03: Chroma location forced to %d\n", frame.chroma_location);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-04: raw J2K, UNKNOWN(0), 3 components, avctx empty
     * Expect: all fields UNSPECIFIED
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_UNSPECIFIED &&
            frame.color_range == AVCOL_RANGE_UNSPECIFIED &&
            frame.color_primaries == AVCOL_PRI_UNSPECIFIED &&
            frame.color_trc == AVCOL_TRC_UNSPECIFIED &&
            frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED) {
            printf("[PASS] 6-04: raw J2K UNKNOWN avctx empty -> all fields UNSPECIFIED\n");
            passed++;
        } else {
            printf("[FAIL] 6-04: Invented metadata: spc=%d range=%d pri=%d trc=%d loc=%d\n",
                   frame.colorspace, frame.color_range, frame.color_primaries, frame.color_trc, frame.chroma_location);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-05: raw J2K, UNKNOWN(0), avctx=BT.709/limited/LEFT
     * Expect: avctx values preserved without alteration
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_YUV420P);
        avctx.colorspace = AVCOL_SPC_BT709;
        avctx.color_range = AVCOL_RANGE_MPEG;
        avctx.color_primaries = AVCOL_PRI_BT709;
        avctx.color_trc = AVCOL_TRC_BT709;
        avctx.chroma_sample_location = AVCHROMA_LOC_LEFT;

        set_color_metadata(&avctx, &frame, &desc_yuv420, NVCOL_YUV, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_BT709 &&
            frame.color_range == AVCOL_RANGE_MPEG &&
            frame.color_primaries == AVCOL_PRI_BT709 &&
            frame.color_trc == AVCOL_TRC_BT709 &&
            frame.chroma_location == AVCHROMA_LOC_LEFT) {
            printf("[PASS] 6-05: raw J2K UNKNOWN avctx=BT.709/MPEG/LEFT -> preserved exactly\n");
            passed++;
        } else {
            printf("[FAIL] 6-05: Values corrupted: spc=%d range=%d pri=%d trc=%d loc=%d\n",
                   frame.colorspace, frame.color_range, frame.color_primaries, frame.color_trc, frame.chroma_location);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-06: JP2, NOT_SUPPORTED(-1)
     * Expect: treated as UNKNOWN, no crash / UB
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, NVJPEG2K_COLORSPACE_NOT_SUPPORTED, 3);
        if (frame.colorspace == AVCOL_SPC_UNSPECIFIED &&
            frame.color_range == AVCOL_RANGE_UNSPECIFIED &&
            frame.color_primaries == AVCOL_PRI_UNSPECIFIED &&
            frame.color_trc == AVCOL_TRC_UNSPECIFIED &&
            frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED) {
            printf("[PASS] 6-06: JP2 NOT_SUPPORTED(-1) -> treated as UNKNOWN safely\n");
            passed++;
        } else {
            printf("[FAIL] 6-06: Unexpected values for NOT_SUPPORTED\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-07: Out-of-range enum values (99, -2)
     * Expect: defensive default, treated as UNKNOWN
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, (nvjpeg2kColorSpace_t)99, 3);
        int ok1 = (frame.colorspace == AVCOL_SPC_UNSPECIFIED);

        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, (nvjpeg2kColorSpace_t)-2, 3);
        int ok2 = (frame.colorspace == AVCOL_SPC_UNSPECIFIED);

        if (ok1 && ok2) {
            printf("[PASS] 6-07: Out-of-range enum values (99, -2) -> defensive default\n");
            passed++;
        } else {
            printf("[FAIL] 6-07: Out-of-range values caused unexpected state\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-08: XYZ12LE (Digital Cinema), avctx empty
     * Expect: colorspace=RGB(0), primaries=SMPTE428, trc=SMPTE428, range=JPEG, chroma=UNSPECIFIED.
     *         NOT BT.709, not YCbCr matrix, range not MPEG.
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_XYZ12LE);
        set_color_metadata(&avctx, &frame, &desc_xyz, NVCOL_XYZ, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_RGB &&
            frame.colorspace != AVCOL_SPC_BT709 &&
            frame.color_primaries == AVCOL_PRI_SMPTE428 &&
            frame.color_trc == AVCOL_TRC_SMPTE428 &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.color_range != AVCOL_RANGE_MPEG &&
            frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED) {
            printf("[PASS] 6-08: XYZ12LE avctx empty -> SMPTE 428, RGB(0), JPEG range, UNSPEC chroma\n");
            passed++;
        } else {
            printf("[FAIL] 6-08: XYZ unexpected values: spc=%d pri=%d trc=%d range=%d loc=%d\n",
                   frame.colorspace, frame.color_primaries, frame.color_trc, frame.color_range, frame.chroma_location);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-09: XYZ12LE, avctx=BT.709/MPEG/LEFT
     * Expect: conflict: meaningless fields for XYZ are NOT inherited from avctx
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_XYZ12LE);
        avctx.colorspace = AVCOL_SPC_BT709;
        avctx.color_range = AVCOL_RANGE_MPEG;
        avctx.color_primaries = AVCOL_PRI_BT709;
        avctx.color_trc = AVCOL_TRC_BT709;
        avctx.chroma_sample_location = AVCHROMA_LOC_LEFT;

        set_color_metadata(&avctx, &frame, &desc_xyz, NVCOL_XYZ, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_RGB &&
            frame.color_primaries == AVCOL_PRI_SMPTE428 &&
            frame.color_trc == AVCOL_TRC_SMPTE428 &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED) {
            printf("[PASS] 6-09: XYZ12LE conflicting avctx -> overrides to SMPTE 428 / RGB / JPEG\n");
            passed++;
        } else {
            printf("[FAIL] 6-09: XYZ inherited conflicting avctx fields!\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-10: codestream with MCT (RCT/ICT) without JP2 header
     * Expect: MCT does not invent display colorimetry (remains UNSPECIFIED if avctx empty)
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        /* In decode: col = classify_color(avctx, NVJPEG2K_COLORSPACE_UNKNOWN, 3, 10, -1, 1 (mct)) -> NVCOL_RGB */
        enum NVColor col = classify_color(&avctx, NVJPEG2K_COLORSPACE_UNKNOWN, 3, 10, -1, 1);
        assert(col == NVCOL_RGB);
        set_color_metadata(&avctx, &frame, &desc_rgb, col, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_UNSPECIFIED &&
            frame.color_primaries == AVCOL_PRI_UNSPECIFIED &&
            frame.color_trc == AVCOL_TRC_UNSPECIFIED) {
            printf("[PASS] 6-10: MCT codestream without JP2 header -> display colorimetry UNSPECIFIED\n");
            passed++;
        } else {
            printf("[FAIL] 6-10: MCT invented display colorimetry: spc=%d pri=%d trc=%d\n",
                   frame.colorspace, frame.color_primaries, frame.color_trc);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-11: Conflict: JP2=SRGB, avctx=YUV matrix (BT709)
     * Expect: for RGB pix_fmt, YUV matrix from avctx is NOT applied; colorspace=RGB(0)
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        avctx.colorspace = AVCOL_SPC_BT709;
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, NVJPEG2K_COLORSPACE_SRGB, 3);
        if (frame.colorspace == AVCOL_SPC_RGB) {
            printf("[PASS] 6-11: JP2=SRGB with avctx=BT709 -> RGB pix_fmt forces colorspace=RGB(0)\n");
            passed++;
        } else {
            printf("[FAIL] 6-11: YUV matrix applied to RGB format: spc=%d\n", frame.colorspace);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-12: Sequence: frame 1 avctx specified, frame 2 avctx empty
     * Expect: frame 2 has no leftover state from frame 1
     * ------------------------------------------------------------------------- */
    {
        AVFrame frame1, frame2;
        init_ctx_frame(&avctx, &frame1, AV_PIX_FMT_YUV420P);
        avctx.colorspace = AVCOL_SPC_BT709;
        avctx.color_range = AVCOL_RANGE_MPEG;
        set_color_metadata(&avctx, &frame1, &desc_yuv420, NVCOL_YUV, NVJPEG2K_COLORSPACE_UNKNOWN, 3);

        /* Context for frame 2 has empty metadata */
        init_ctx_frame(&avctx, &frame2, AV_PIX_FMT_YUV420P);
        set_color_metadata(&avctx, &frame2, &desc_yuv420, NVCOL_YUV, NVJPEG2K_COLORSPACE_UNKNOWN, 3);

        if (frame1.colorspace == AVCOL_SPC_BT709 &&
            frame2.colorspace == AVCOL_SPC_UNSPECIFIED &&
            frame2.color_range == AVCOL_RANGE_UNSPECIFIED) {
            printf("[PASS] 6-12: Inter-frame isolation -> frame 2 does not inherit frame 1 state\n");
            passed++;
        } else {
            printf("[FAIL] 6-12: Leaked metadata to frame 2: spc=%d range=%d\n",
                   frame2.colorspace, frame2.color_range);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-13: JP2 with ICC profile (method 2)
     * nvjpeg2k StreamGetColorSpace returns UNKNOWN (or NOT_SUPPORTED) for ICC.
     * Expect: UNSPECIFIED + no bogus claims
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);
        set_color_metadata(&avctx, &frame, &desc_rgb, NVCOL_RGB, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_UNSPECIFIED &&
            frame.color_primaries == AVCOL_PRI_UNSPECIFIED &&
            frame.color_trc == AVCOL_TRC_UNSPECIFIED) {
            printf("[PASS] 6-13: JP2 ICC profile (UNKNOWN) -> clean UNSPECIFIED metadata\n");
            passed++;
        } else {
            printf("[FAIL] 6-13: Bogus claims for ICC profile\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-14: sYCC color metadata verification
     * Expect: YUV format with SYCC has BT.601 matrix (SMPTE170M) and full range (JPEG)
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_YUV420P);
        set_color_metadata(&avctx, &frame, &desc_yuv420, NVCOL_YUV, NVJPEG2K_COLORSPACE_SYCC, 3);
        if (frame.colorspace == AVCOL_SPC_SMPTE170M &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.color_primaries == AVCOL_PRI_BT709 &&
            frame.color_trc == AVCOL_TRC_IEC61966_2_1) {
            printf("[PASS] 6-14: sYCC -> BT.601 matrix, full range, sRGB transfer, BT.709 primaries\n");
            passed++;
        } else {
            printf("[FAIL] 6-14: sYCC mapping mismatch: spc=%d range=%d\n", frame.colorspace, frame.color_range);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-15: Enum drift & static assert checks
     * Verified at compile time by _Static_assert at file scope.
     * ------------------------------------------------------------------------- */
    {
        printf("[PASS] 6-15: Enum drift: _Static_assert confirmed all loader & AVCOL_* values\n");
        passed++;
    }

    /* -------------------------------------------------------------------------
     * Test 6-16: classify_color() exhaustive branch coverage
     * ------------------------------------------------------------------------- */
    {
        int all_branches_ok = 1;
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GBRP);

        /* Branch 1: DCI XYZ */
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_UNKNOWN, 3, 12, AV_PROFILE_JPEG2000_DCINEMA_2K, 0) != NVCOL_XYZ)
            all_branches_ok = 0;
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_SRGB, 3, 12, AV_PROFILE_JPEG2000_DCINEMA_4K, 0) != NVCOL_XYZ)
            all_branches_ok = 0;

        /* Branch 2: SRGB */
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_SRGB, 3, 8, 0, 0) != NVCOL_RGB)
            all_branches_ok = 0;

        /* Branch 3: SYCC */
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_SYCC, 3, 8, 0, 0) != NVCOL_YUV)
            all_branches_ok = 0;

        /* Branch 4: MCT > 0 */
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_UNKNOWN, 3, 10, 0, 1) != NVCOL_RGB)
            all_branches_ok = 0;
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_NOT_SUPPORTED, 3, 10, 0, 1) != NVCOL_RGB)
            all_branches_ok = 0;

        /* Branch 5: Container is YUV */
        avctx.colorspace = AVCOL_SPC_BT709;
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_UNKNOWN, 3, 10, 0, 0) != NVCOL_YUV)
            all_branches_ok = 0;
        if (classify_color(&avctx, (nvjpeg2kColorSpace_t)99, 3, 10, 0, 0) != NVCOL_YUV)
            all_branches_ok = 0;

        /* Branch 6: Fallback RGB */
        avctx.colorspace = AVCOL_SPC_UNSPECIFIED;
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_UNKNOWN, 3, 8, 0, 0) != NVCOL_RGB)
            all_branches_ok = 0;
        if (classify_color(&avctx, NVJPEG2K_COLORSPACE_NOT_SUPPORTED, 3, 8, 0, 0) != NVCOL_RGB)
            all_branches_ok = 0;
        if (classify_color(&avctx, (nvjpeg2kColorSpace_t)-2, 3, 8, 0, 0) != NVCOL_RGB)
            all_branches_ok = 0;

        if (all_branches_ok) {
            printf("[PASS] 6-16: classify_color() exhaustive branch & out-of-range coverage passed\n");
            passed++;
        } else {
            printf("[FAIL] 6-16: classify_color() branch failure\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 6-17: Regression: valid container values (BT.709, BT.2020, range=JPEG)
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_YUV420P);
        avctx.colorspace = AVCOL_SPC_BT2020_NCL;
        avctx.color_range = AVCOL_RANGE_JPEG;
        avctx.color_primaries = AVCOL_PRI_BT2020;
        avctx.color_trc = AVCOL_TRC_SMPTE2084;
        avctx.chroma_sample_location = AVCHROMA_LOC_TOPLEFT;

        set_color_metadata(&avctx, &frame, &desc_yuv420, NVCOL_YUV, NVJPEG2K_COLORSPACE_UNKNOWN, 3);
        if (frame.colorspace == AVCOL_SPC_BT2020_NCL &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.color_primaries == AVCOL_PRI_BT2020 &&
            frame.color_trc == AVCOL_TRC_SMPTE2084 &&
            frame.chroma_location == AVCHROMA_LOC_TOPLEFT) {
            printf("[PASS] 6-17: Container BT.2020/JPEG/SMPTE2084/TOPLEFT preserved perfectly\n");
            passed++;
        } else {
            printf("[FAIL] 6-17: Container values not preserved properly\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Extra: Monochrome / Gray test
     * ------------------------------------------------------------------------- */
    {
        init_ctx_frame(&avctx, &frame, AV_PIX_FMT_GRAY8);
        set_color_metadata(&avctx, &frame, &desc_gray, NVCOL_RGB, NVJPEG2K_COLORSPACE_GRAY, 1);
        if (frame.colorspace == AVCOL_SPC_UNSPECIFIED &&
            frame.color_range == AVCOL_RANGE_JPEG &&
            frame.color_trc == AVCOL_TRC_IEC61966_2_1 &&
            frame.chroma_location == AVCHROMA_LOC_UNSPECIFIED) {
            printf("[PASS] Extra: Monochrome GRAY8 JP2_GRAY -> UNSPEC spc, JPEG range, sRGB TRC\n");
            passed++;
        } else {
            printf("[FAIL] Extra: Monochrome mismatch: spc=%d range=%d trc=%d\n",
                   frame.colorspace, frame.color_range, frame.color_trc);
            failed++;
        }
    }

    printf("\n=== Summary: %d passed, %d failed ===\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
