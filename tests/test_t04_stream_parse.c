#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <assert.h>

#define AV_PROFILE_JPEG2000_DCINEMA_2K 3
#define AV_PROFILE_JPEG2000_DCINEMA_4K 4

#define MKTAG(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | \
                           ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

static inline uint32_t rb32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline uint64_t rb64(const uint8_t *p)
{
    return ((uint64_t)rb32(p) << 32) | (uint64_t)rb32(p + 4);
}

#define MKBETAG(a, b, c, d) ((uint32_t)(d) | ((uint32_t)(c) << 8) | \
                             ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

static int is_jp2(const uint8_t *data, int size)
{
    return data && size >= 12 &&
           rb32(data) == 12 &&
           (rb32(data + 4) == MKBETAG('j', 'P', ' ', ' ') ||
            rb32(data + 4) == MKTAG('j', 'P', ' ', ' '));
}

typedef enum {
    NVJPEG2K_STATUS_SUCCESS            = 0,
    NVJPEG2K_STATUS_NOT_INITIALIZED    = 1,
    NVJPEG2K_STATUS_INVALID_PARAMETER  = 2,
    NVJPEG2K_STATUS_BAD_JPEG           = 3,
    NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED = 4,
} nvjpeg2kStatus_t;

typedef enum {
    NVJPEG2K_COLORSPACE_UNKNOWN = 0,
    NVJPEG2K_COLORSPACE_SRGB    = 1,
    NVJPEG2K_COLORSPACE_GRAY    = 2,
    NVJPEG2K_COLORSPACE_SYCC    = 3,
} nvjpeg2kColorSpace_t;

enum NVColor {
    NVCOL_RGB = 0,
    NVCOL_YUV = 1,
    NVCOL_XYZ = 2,
};

typedef void *nvjpeg2kHandle_t;
typedef void *nvjpeg2kStream_t;

typedef struct {
    int mock_save_metadata;
    int mock_save_stream;
    int stream_parse_called;
    nvjpeg2kStatus_t stream_parse_return;

    int get_color_space_called;
    nvjpeg2kStream_t get_color_space_stream_arg;
    nvjpeg2kColorSpace_t mock_color_space;
    nvjpeg2kStatus_t get_color_space_return;
} MockTracker;

static MockTracker g_mock;

static nvjpeg2kStatus_t mock_StreamParse(nvjpeg2kHandle_t handle,
                                        const unsigned char *data, size_t length,
                                        int save_metadata, int save_stream,
                                        nvjpeg2kStream_t stream)
{
    (void)handle; (void)data; (void)length; (void)stream;
    g_mock.stream_parse_called++;
    g_mock.mock_save_metadata = save_metadata;
    g_mock.mock_save_stream = save_stream;
    return g_mock.stream_parse_return;
}

static nvjpeg2kStatus_t mock_StreamGetColorSpace(nvjpeg2kStream_t stream,
                                                nvjpeg2kColorSpace_t *colorspace)
{
    g_mock.get_color_space_called++;
    g_mock.get_color_space_stream_arg = stream;
    if (colorspace)
        *colorspace = g_mock.mock_color_space;
    return g_mock.get_color_space_return;
}

typedef struct {
    struct {
        nvjpeg2kStatus_t (*StreamGetColorSpace)(nvjpeg2kStream_t, nvjpeg2kColorSpace_t *);
        nvjpeg2kStatus_t (*StreamParse)(nvjpeg2kHandle_t, const unsigned char *, size_t, int, int, nvjpeg2kStream_t);
    } fn;
} MockNVJPEG2KContext;

static inline int cinema_rsiz(int rsiz)
{
    int p = rsiz & 0x3fff;
    return p == AV_PROFILE_JPEG2000_DCINEMA_2K ||
           p == AV_PROFILE_JPEG2000_DCINEMA_4K;
}

static int mock_container_is_yuv(int force_yuv)
{
    return force_yuv;
}

static enum NVColor classify_color_test(MockNVJPEG2KContext *ctx,
                                        nvjpeg2kStream_t stream, int have_meta,
                                        uint32_t ncomp, int prec, int rsiz, int mct,
                                        int container_yuv)
{
    if (ncomp == 3 && prec == 12 && cinema_rsiz(rsiz))
        return NVCOL_XYZ;
    if (have_meta && ctx->fn.StreamGetColorSpace) {
        nvjpeg2kColorSpace_t cs = NVJPEG2K_COLORSPACE_UNKNOWN;
        if (ctx->fn.StreamGetColorSpace(stream, &cs) == NVJPEG2K_STATUS_SUCCESS) {
            if (cs == NVJPEG2K_COLORSPACE_SRGB)
                return NVCOL_RGB;
            if (cs == NVJPEG2K_COLORSPACE_SYCC)
                return NVCOL_YUV;
        }
    }
    if (mct > 0)
        return NVCOL_RGB;
    if (mock_container_is_yuv(container_yuv))
        return NVCOL_YUV;
    return NVCOL_RGB;
}

static void reset_mock(void)
{
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.stream_parse_return = NVJPEG2K_STATUS_SUCCESS;
    g_mock.get_color_space_return = NVJPEG2K_STATUS_SUCCESS;
    g_mock.mock_color_space = NVJPEG2K_COLORSPACE_UNKNOWN;
}

static nvjpeg2kStatus_t parse_for_color(MockNVJPEG2KContext *ctx, const uint8_t *data,
                                       size_t size, nvjpeg2kStream_t stream)
{
    nvjpeg2kStatus_t status = ctx->fn.StreamParse(NULL, data, size, 0, 0, stream);
    int metadata = status == NVJPEG2K_STATUS_SUCCESS && is_jp2(data, size);
    if (status == NVJPEG2K_STATUS_SUCCESS)
        classify_color_test(ctx, stream, metadata, 3, 8, 0, 0, 0);
    return status;
}

int main(void)
{
    printf("=== Running T04 Unit Tests (StreamParse API Contract & Color Space) ===\n");

    MockNVJPEG2KContext ctx;
    ctx.fn.StreamParse = mock_StreamParse;
    ctx.fn.StreamGetColorSpace = mock_StreamGetColorSpace;
    void *dummy_stream = (void *)0x12345678;

    /* Test 1: is_jp2 detection */
    {
        uint8_t raw_j2k[] = { 0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x2F };
        uint8_t valid_jp2[] = {
            0x00, 0x00, 0x00, 0x0C,
            'j',  'P',  ' ',  ' ',
            0x0D, 0x0A, 0x87, 0x0A,
            0x00, 0x00, 0x00, 0x14, 'f', 't', 'y', 'p'
        };
        uint8_t invalid_box[] = {
            0x00, 0x00, 0x00, 0x08,
            'j',  'P',  ' ',  ' ',
            0x0D, 0x0A, 0x87, 0x0A
        };

        assert(is_jp2(NULL, 0) == 0);
        assert(is_jp2(raw_j2k, sizeof(raw_j2k)) == 0);
        assert(is_jp2(valid_jp2, sizeof(valid_jp2)) == 1);
        assert(is_jp2(invalid_box, sizeof(invalid_box)) == 0);
        assert(is_jp2(valid_jp2, 11) == 0);
        printf("[PASS] Test 1: is_jp2 container detection\n");
    }

    /* Test 2: StreamParse API Contract (save_metadata=0, save_stream=0) */
    {
        reset_mock();
        const uint8_t test_data[] = { 0xFF, 0x4F, 0xFF, 0x51 };
        nvjpeg2kStatus_t st = parse_for_color(&ctx, test_data, sizeof(test_data), dummy_stream);
        assert(st == NVJPEG2K_STATUS_SUCCESS);
        assert(g_mock.stream_parse_called == 1);
        assert(g_mock.mock_save_metadata == 0);
        assert(g_mock.mock_save_stream == 0);
        printf("[PASS] Test 2: StreamParse passed save_metadata=0 and save_stream=0\n");
    }

    /* Test 3: Parse Failure -> StreamGetColorSpace is NEVER queried */
    {
        reset_mock();
        g_mock.stream_parse_return = NVJPEG2K_STATUS_BAD_JPEG;
        uint8_t test_data[] = { 0x00, 0x00, 0x00, 0x0C, 'j', 'P', ' ', ' ', 0x0D, 0x0A, 0x87, 0x0A };
        nvjpeg2kStatus_t st = parse_for_color(&ctx, test_data, sizeof(test_data), dummy_stream);
        assert(st == NVJPEG2K_STATUS_BAD_JPEG);
        assert(g_mock.stream_parse_called == 1);
        assert(g_mock.mock_save_metadata == 0);
        assert(g_mock.mock_save_stream == 0);
        /* In case of parse failure, caller terminates before classify_color */
        assert(g_mock.get_color_space_called == 0);
        printf("[PASS] Test 3: StreamParse failure stops flow, no color space query\n");
    }

    /* Test 4: JP2 with sRGB colorspace -> returns NVCOL_RGB */
    {
        reset_mock();
        g_mock.mock_color_space = NVJPEG2K_COLORSPACE_SRGB;
        enum NVColor col = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                               /*ncomp=*/3, /*prec=*/8, /*rsiz=*/0, /*mct=*/0,
                                               /*container_yuv=*/0);
        assert(col == NVCOL_RGB);
        assert(g_mock.get_color_space_called == 1);
        assert(g_mock.get_color_space_stream_arg == dummy_stream);
        printf("[PASS] Test 4: JP2 + sRGB colorspace -> NVCOL_RGB\n");
    }

    /* Test 5: JP2 with sYCC colorspace -> returns NVCOL_YUV */
    {
        reset_mock();
        g_mock.mock_color_space = NVJPEG2K_COLORSPACE_SYCC;
        enum NVColor col = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                               /*ncomp=*/3, /*prec=*/8, /*rsiz=*/0, /*mct=*/0,
                                               /*container_yuv=*/0);
        assert(col == NVCOL_YUV);
        assert(g_mock.get_color_space_called == 1);
        assert(g_mock.get_color_space_stream_arg == dummy_stream);
        printf("[PASS] Test 5: JP2 + sYCC colorspace -> NVCOL_YUV\n");
    }

    /* Test 6: JP2 with UNKNOWN colorspace -> falls through to MCT / container heuristics */
    {
        reset_mock();
        g_mock.mock_color_space = NVJPEG2K_COLORSPACE_UNKNOWN;

        /* Subcase 6a: UNKNOWN + mct=1 -> NVCOL_RGB */
        enum NVColor col_mct = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                                   /*ncomp=*/3, /*prec=*/10, /*rsiz=*/0, /*mct=*/1,
                                                   /*container_yuv=*/0);
        assert(col_mct == NVCOL_RGB);

        /* Subcase 6b: UNKNOWN + mct=0 + container_yuv=1 -> NVCOL_YUV */
        enum NVColor col_yuv = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                                   /*ncomp=*/3, /*prec=*/10, /*rsiz=*/0, /*mct=*/0,
                                                   /*container_yuv=*/1);
        assert(col_yuv == NVCOL_YUV);

        /* Subcase 6c: UNKNOWN + mct=0 + container_yuv=0 -> NVCOL_RGB */
        enum NVColor col_def = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                                   /*ncomp=*/3, /*prec=*/10, /*rsiz=*/0, /*mct=*/0,
                                                   /*container_yuv=*/0);
        assert(col_def == NVCOL_RGB);
        assert(g_mock.get_color_space_called == 3);
        printf("[PASS] Test 6: JP2 + UNKNOWN colorspace falls through safely to MCT/container heuristics\n");
    }

    /* Test 7: Raw J2K codestream (have_meta=0) -> handled safely without JP2 metadata */
    {
        reset_mock();
        /* Raw J2K has have_meta=0 */
        enum NVColor col_j2k_mct = classify_color_test(&ctx, dummy_stream, /*have_meta=*/0,
                                                       /*ncomp=*/3, /*prec=*/10, /*rsiz=*/0, /*mct=*/1,
                                                       /*container_yuv=*/0);
        assert(col_j2k_mct == NVCOL_RGB);
        assert(g_mock.get_color_space_called == 0); /* skipped as have_meta=0 */

        enum NVColor col_j2k_yuv = classify_color_test(&ctx, dummy_stream, /*have_meta=*/0,
                                                       /*ncomp=*/3, /*prec=*/10, /*rsiz=*/0, /*mct=*/0,
                                                       /*container_yuv=*/1);
        assert(col_j2k_yuv == NVCOL_YUV);
        assert(g_mock.get_color_space_called == 0);
        printf("[PASS] Test 7: Raw J2K codestream (have_meta=0) skips JP2 colr box & uses MCT/heuristics\n");
    }

    /* Test 8: Cinema 2K/4K XYZ -> always NVCOL_XYZ regardless of have_meta */
    {
        reset_mock();
        enum NVColor col_xyz2k = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                                     /*ncomp=*/3, /*prec=*/12,
                                                     /*rsiz=*/AV_PROFILE_JPEG2000_DCINEMA_2K,
                                                     /*mct=*/0, /*container_yuv=*/0);
        assert(col_xyz2k == NVCOL_XYZ);

        enum NVColor col_xyz4k = classify_color_test(&ctx, dummy_stream, /*have_meta=*/0,
                                                     /*ncomp=*/3, /*prec=*/12,
                                                     /*rsiz=*/AV_PROFILE_JPEG2000_DCINEMA_4K,
                                                     /*mct=*/0, /*container_yuv=*/0);
        assert(col_xyz4k == NVCOL_XYZ);
        /* In cinema profile, XYZ is returned before checking colr box */
        assert(g_mock.get_color_space_called == 0);
        printf("[PASS] Test 8: Cinema 2K/4K XYZ prioritizes NVCOL_XYZ before colr check\n");
    }

    /* Test 9: StreamGetColorSpace returns error status -> falls through to heuristics */
    {
        reset_mock();
        g_mock.get_color_space_return = NVJPEG2K_STATUS_BAD_JPEG;
        enum NVColor col = classify_color_test(&ctx, dummy_stream, /*have_meta=*/1,
                                               /*ncomp=*/3, /*prec=*/10, /*rsiz=*/0, /*mct=*/0,
                                               /*container_yuv=*/1);
        assert(col == NVCOL_YUV); /* successfully fell through to container_yuv */
        assert(g_mock.get_color_space_called == 1);
        printf("[PASS] Test 9: StreamGetColorSpace non-success status falls through gracefully\n");
    }

    printf("\n>>> ALL T04 TESTS PASSED (9/9) <<<\n");
    return 0;
}
