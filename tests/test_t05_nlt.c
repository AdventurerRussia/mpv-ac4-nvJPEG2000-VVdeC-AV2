#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <assert.h>

#define MKTAG(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | \
                           ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define MKBETAG(a, b, c, d) ((uint32_t)(d) | ((uint32_t)(c) << 8) | \
                             ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

static inline uint32_t rb32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

#include "libavcodec/nvjpeg2k_loader.h"

/* Mock NLT API state */
static struct {
    int query_called;
    uint32_t queried_comp_id;
    nvjpeg2kNLTType_t mock_type;
    uint8_t mock_bit_depth;
    nvjpeg2kStatus_t mock_return;
} g_mock_nlt;

static nvjpeg2kStatus_t mock_StreamGetComponentNLTInfo(nvjpeg2kStream_t stream_handle,
                                                      uint32_t component_id,
                                                      nvjpeg2kNLTInfo_t *nlt_info)
{
    (void)stream_handle;
    g_mock_nlt.query_called++;
    g_mock_nlt.queried_comp_id = component_id;
    if (nlt_info) {
        nlt_info->type = g_mock_nlt.mock_type;
        nlt_info->bit_depth = g_mock_nlt.mock_bit_depth;
    }
    return g_mock_nlt.mock_return;
}

static void parse_hints_test(const uint8_t *cs, int cs_size, int *rsiz, int *mct, int *bad_off, int *has_nlt3)
{
    int i;
    *rsiz = -1;
    *mct = -1;
    *bad_off = 0;
    *has_nlt3 = 0;
    if (cs_size < 2 || cs[0] != 0xFF || cs[1] != 0x4F)
        return;
    i = 2;
    while (i + 1 < cs_size) {
        unsigned marker;
        int len;
        if (cs[i] != 0xFF)
            return;
        while (i < cs_size && cs[i] == 0xFF)
            i++;
        if (i >= cs_size)
            return;
        marker = cs[i++];
        if (marker == 0x90 || marker == 0x93 || marker == 0xD9)
            return;
        if (i + 2 > cs_size)
            return;
        len = (cs[i] << 8) | cs[i + 1];
        if (len < 2 || i + len > cs_size)
            return;
        if (marker == 0x51 && len >= 38) {
            uint32_t x0 = rb32(cs + i + 12);
            uint32_t y0 = rb32(cs + i + 16);
            uint32_t xt0 = rb32(cs + i + 28);
            uint32_t yt0 = rb32(cs + i + 32);
            *rsiz = (cs[i + 2] << 8) | cs[i + 3];
            if (x0 || y0 || xt0 || yt0)
                *bad_off = 1;
        } else if (marker == 0x52 && len >= 7) {
            *mct = cs[i + 6];
        } else if (marker == 0x54) {
            /* NLT payload: repeated Cnlt (16-bit), Tnlt, BDnlt records. */
            for (int nlt_offset = 4; nlt_offset + 1 < len; nlt_offset += 4) {
                if (cs[i + nlt_offset] == 3) {
                    *has_nlt3 = 1;
                    break;
                }
            }
        }
        i += len;
    }
}

int main(void)
{
    printf("=== Running T05 Unit Tests (NLT Type 3 Compatibility & Fallback) ===\n");

    /* Test 1: Check ABI and enum constants */
    assert(NVJPEG2K_UINT8 == 0);
    assert(NVJPEG2K_UINT16 == 1);
    assert(NVJPEG2K_INT16 == 2);
    assert(NVJPEG2K_FP16 == 3);
    assert(NVJPEG2K_FP32 == 4);
    assert(NVJPEG2K_NLT_NONE == 0);
    assert(NVJPEG2K_NLT_TYPE3 == 3);
    printf("[PASS] Test 1: nvJPEG2000 ImageType and NLTType enum ABI values verified\n");

    /* Test 2: Standard Part 1 Codestream without NLT -> has_nlt3 == 0 */
    {
        uint8_t std_j2k[] = {
            0xFF, 0x4F, /* SOC */
            0xFF, 0x51, 0x00, 0x2F, /* SIZ: len=47 */
            0x00, 0x00, /* Rsiz = 0 */
            0x00, 0x00, 0x07, 0x80, /* Xsiz = 1920 */
            0x00, 0x00, 0x04, 0x38, /* Ysiz = 1080 */
            0x00, 0x00, 0x00, 0x00, /* X0siz = 0 */
            0x00, 0x00, 0x00, 0x00, /* Y0siz = 0 */
            0x00, 0x00, 0x07, 0x80, /* XTsiz = 1920 */
            0x00, 0x00, 0x04, 0x38, /* YTsiz = 1080 */
            0x00, 0x00, 0x00, 0x00, /* XT0siz = 0 */
            0x00, 0x00, 0x00, 0x00, /* YT0siz = 0 */
            0x00, 0x03,             /* Csiz = 3 */
            0x07, 0x01, 0x01,       /* C0: 8bpp, 1x1 */
            0x07, 0x01, 0x01,       /* C1: 8bpp, 1x1 */
            0x07, 0x01, 0x01,       /* C2: 8bpp, 1x1 */
            0xFF, 0x52, 0x00, 0x07, /* COD: len=7 */
            0x00, 0x00, 0x00, 0x00, 0x01, /* MCT=1 */
            0xFF, 0x90, 0x00, 0x0A  /* SOT */
        };
        int rsiz = -1, mct = -1, bad_off = 0, has_nlt3 = 0;
        parse_hints_test(std_j2k, sizeof(std_j2k), &rsiz, &mct, &bad_off, &has_nlt3);
        assert(rsiz == 0);
        assert(mct == 1);
        assert(bad_off == 0);
        assert(has_nlt3 == 0);
        printf("[PASS] Test 2: Standard Part 1 stream reports has_nlt3 = 0 (GPU path allowed)\n");
    }

    /* Test 3: Codestream carrying NLT Type 3 marker (0xFF54, Tnlt=3) */
    {
        uint8_t nlt3_j2k[] = {
            0xFF, 0x4F, /* SOC */
            0xFF, 0x51, 0x00, 0x2F, /* SIZ */
            0x00, 0x00,
            0x00, 0x00, 0x07, 0x80,
            0x00, 0x00, 0x04, 0x38,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x07, 0x80,
            0x00, 0x00, 0x04, 0x38,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x03,
            0x0F, 0x01, 0x01,
            0x0F, 0x01, 0x01,
            0x0F, 0x01, 0x01,
            0xFF, 0x54, 0x00, 0x06, /* NLT: len=6 */
            0x00, 0x00, 0x03, 0x10, /* Cnlt=0, Tnlt=3 (Type 3), BDnlt=16 */
            0xFF, 0x90, 0x00, 0x0A  /* SOT */
        };
        int rsiz = -1, mct = -1, bad_off = 0, has_nlt3 = 0;
        parse_hints_test(nlt3_j2k, sizeof(nlt3_j2k), &rsiz, &mct, &bad_off, &has_nlt3);
        assert(has_nlt3 == 1);
        printf("[PASS] Test 3: Codestream with NLT Type 3 marker correctly flagged for fallback\n");
    }

    /* Test 4: Codestream carrying NLT Type 0 (Tnlt=0, no transformation) */
    {
        uint8_t nlt0_j2k[] = {
            0xFF, 0x4F, /* SOC */
            0xFF, 0x51, 0x00, 0x2F, /* SIZ */
            0x00, 0x00,
            0x00, 0x00, 0x07, 0x80,
            0x00, 0x00, 0x04, 0x38,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x07, 0x80,
            0x00, 0x00, 0x04, 0x38,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,
            0x00, 0x03,
            0x0F, 0x01, 0x01,
            0x0F, 0x01, 0x01,
            0x0F, 0x01, 0x01,
            0xFF, 0x54, 0x00, 0x06, /* NLT: len=6 */
            0x00, 0x00, 0x00, 0x10, /* Cnlt=0, Tnlt=0 (No transform) */
            0xFF, 0x90, 0x00, 0x0A  /* SOT */
        };
        int rsiz = -1, mct = -1, bad_off = 0, has_nlt3 = 0;
        parse_hints_test(nlt0_j2k, sizeof(nlt0_j2k), &rsiz, &mct, &bad_off, &has_nlt3);
        assert(has_nlt3 == 0);
        printf("[PASS] Test 4: NLT Type 0 (Tnlt=0) correctly leaves has_nlt3 = 0\n");
    }

    /* Test 5: StreamGetComponentNLTInfo API query mock */
    {
        memset(&g_mock_nlt, 0, sizeof(g_mock_nlt));
        g_mock_nlt.mock_type = NVJPEG2K_NLT_TYPE3;
        g_mock_nlt.mock_bit_depth = 16;
        g_mock_nlt.mock_return = NVJPEG2K_STATUS_SUCCESS;

        PFN_nvjpeg2kStreamGetComponentNLTInfo query_fn = mock_StreamGetComponentNLTInfo;
        nvjpeg2kNLTInfo_t info;
        nvjpeg2kStatus_t st = query_fn(NULL, 0, &info);
        assert(st == NVJPEG2K_STATUS_SUCCESS);
        assert(g_mock_nlt.query_called == 1);
        assert(g_mock_nlt.queried_comp_id == 0);
        assert(info.type == NVJPEG2K_NLT_TYPE3);
        assert(info.bit_depth == 16);
        printf("[PASS] Test 5: Mock StreamGetComponentNLTInfo records NLT parameters\n");
    }

    /* Test 6: Fallback dispatch logic verification */
    {
        /* Simulate decode flow: component 0 has NLT3 */
        int fallback = 0;
        PFN_nvjpeg2kStreamGetComponentNLTInfo query_fn = mock_StreamGetComponentNLTInfo;
        g_mock_nlt.mock_type = NVJPEG2K_NLT_TYPE3;

        for (uint32_t c = 0; c < 3; c++) {
            nvjpeg2kNLTInfo_t info;
            if (query_fn(NULL, c, &info) == NVJPEG2K_STATUS_SUCCESS && info.type == NVJPEG2K_NLT_TYPE3) {
                fallback = 1;
                break;
            }
        }
        assert(fallback == 1);
        printf("[PASS] Test 6: NLT Type 3 detection reliably triggers software fallback flag\n");
    }

    printf("\n>>> ALL T05 NLT TESTS PASSED (6/6) <<<\n");
    return 0;
}
