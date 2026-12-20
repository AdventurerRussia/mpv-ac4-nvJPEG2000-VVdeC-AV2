#include <stdio.h>
#include <assert.h>
#include "libavutil/pixfmt.h"

/* Selection model; T48 verifies the production decoder and CUDA pixels. */
static enum AVPixelFormat nvjpeg2k_hw_sw_format(enum AVPixelFormat pix_fmt, int prec)
{
    switch (pix_fmt) {
    case AV_PIX_FMT_GBRP:
    case AV_PIX_FMT_GBRAP:
    case AV_PIX_FMT_GRAY8:
    case AV_PIX_FMT_YUV420P:
    case AV_PIX_FMT_YUV422P:
    case AV_PIX_FMT_YUV444P:
    case AV_PIX_FMT_YUV440P:
    case AV_PIX_FMT_YUVA420P:
    case AV_PIX_FMT_YUVA422P:
    case AV_PIX_FMT_YUVA444P:
        return prec > 0 && prec <= 8 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_GBRP10LE:
    case AV_PIX_FMT_GBRAP10LE:
    case AV_PIX_FMT_GRAY10LE:
    case AV_PIX_FMT_YUV420P10LE:
    case AV_PIX_FMT_YUV422P10LE:
    case AV_PIX_FMT_YUV444P10LE:
    case AV_PIX_FMT_YUV440P10LE:
    case AV_PIX_FMT_YUVA420P10LE:
    case AV_PIX_FMT_YUVA422P10LE:
    case AV_PIX_FMT_YUVA444P10LE:
        return prec > 8 && prec <= 10 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_GBRP12LE:
    case AV_PIX_FMT_GBRAP12LE:
    case AV_PIX_FMT_GRAY12LE:
    case AV_PIX_FMT_YUV420P12LE:
    case AV_PIX_FMT_YUV422P12LE:
    case AV_PIX_FMT_YUV444P12LE:
    case AV_PIX_FMT_YUV440P12LE:
    case AV_PIX_FMT_YUVA422P12LE:
    case AV_PIX_FMT_YUVA444P12LE:
        return prec > 8 && prec <= 12 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_XYZ12LE:
        return prec == 12 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_YA8:
        return prec > 0 && prec <= 8 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_YA16LE:
        return prec > 8 && prec <= 16 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_GBRP16LE:
    case AV_PIX_FMT_GBRAP16LE:
    case AV_PIX_FMT_GRAY16LE:
    case AV_PIX_FMT_YUV420P16LE:
    case AV_PIX_FMT_YUV422P16LE:
    case AV_PIX_FMT_YUV444P16LE:
    case AV_PIX_FMT_YUVA420P16LE:
    case AV_PIX_FMT_YUVA422P16LE:
    case AV_PIX_FMT_YUVA444P16LE:
        return prec > 8 && prec <= 16 ? pix_fmt : AV_PIX_FMT_NONE;
    default:
        return AV_PIX_FMT_NONE;
    }
}

int main(void)
{
    static const struct { enum AVPixelFormat format; int depth; } formats[] = {
        { AV_PIX_FMT_GBRP, 8 },
        { AV_PIX_FMT_YA8, 8 },
        { AV_PIX_FMT_YA16LE, 16 },
        { AV_PIX_FMT_GBRAP, 8 },
        { AV_PIX_FMT_GRAY8, 8 },
        { AV_PIX_FMT_YUV420P, 8 },
        { AV_PIX_FMT_YUV422P, 8 },
        { AV_PIX_FMT_YUV444P, 8 },
        { AV_PIX_FMT_YUV440P, 8 },
        { AV_PIX_FMT_YUVA420P, 8 },
        { AV_PIX_FMT_YUVA422P, 8 },
        { AV_PIX_FMT_YUVA444P, 8 },
        { AV_PIX_FMT_GBRP10LE, 10 },
        { AV_PIX_FMT_GBRAP10LE, 10 },
        { AV_PIX_FMT_GRAY10LE, 10 },
        { AV_PIX_FMT_YUV420P10LE, 10 },
        { AV_PIX_FMT_YUV422P10LE, 10 },
        { AV_PIX_FMT_YUV444P10LE, 10 },
        { AV_PIX_FMT_YUV440P10LE, 10 },
        { AV_PIX_FMT_YUVA420P10LE, 10 },
        { AV_PIX_FMT_YUVA422P10LE, 10 },
        { AV_PIX_FMT_YUVA444P10LE, 10 },
        { AV_PIX_FMT_GBRP12LE, 12 },
        { AV_PIX_FMT_GBRAP12LE, 12 },
        { AV_PIX_FMT_GRAY12LE, 12 },
        { AV_PIX_FMT_YUV420P12LE, 12 },
        { AV_PIX_FMT_YUV422P12LE, 12 },
        { AV_PIX_FMT_YUV444P12LE, 12 },
        { AV_PIX_FMT_YUV440P12LE, 12 },
        { AV_PIX_FMT_YUVA422P12LE, 12 },
        { AV_PIX_FMT_YUVA444P12LE, 12 },
        { AV_PIX_FMT_GBRP16LE, 16 },
        { AV_PIX_FMT_GBRAP16LE, 16 },
        { AV_PIX_FMT_GRAY16LE, 16 },
        { AV_PIX_FMT_YUV420P16LE, 16 },
        { AV_PIX_FMT_YUV422P16LE, 16 },
        { AV_PIX_FMT_YUV444P16LE, 16 },
        { AV_PIX_FMT_YUVA420P16LE, 16 },
        { AV_PIX_FMT_YUVA422P16LE, 16 },
        { AV_PIX_FMT_YUVA444P16LE, 16 },
    };
    for (unsigned int i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        int depth = formats[i].depth;
        int minimum = depth == 8 ? 1 : 9;
        for (int precision = 0; precision <= 17; precision++) {
            enum AVPixelFormat expected = precision >= minimum && precision <= depth ? formats[i].format : AV_PIX_FMT_NONE;
            assert(nvjpeg2k_hw_sw_format(formats[i].format, precision) == expected);
        }
    }
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_XYZ12LE, 12) == AV_PIX_FMT_XYZ12LE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_XYZ12LE, 11) == AV_PIX_FMT_NONE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_XYZ12LE, 13) == AV_PIX_FMT_NONE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_YA8, 8) == AV_PIX_FMT_YA8);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_YA8, 9) == AV_PIX_FMT_NONE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_YA16LE, 8) == AV_PIX_FMT_NONE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_YA16LE, 9) == AV_PIX_FMT_YA16LE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_YA16LE, 16) == AV_PIX_FMT_YA16LE);
    assert(nvjpeg2k_hw_sw_format(AV_PIX_FMT_YA16LE, 17) == AV_PIX_FMT_NONE);
    puts("T21 PASS: format and intermediate-precision eligibility model");
    return 0;
}
