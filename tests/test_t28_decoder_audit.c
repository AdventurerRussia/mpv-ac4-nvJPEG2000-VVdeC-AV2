/*
 * Focused regression tests for the decoder audit.
 *
 * This file intentionally models the small state/data-flow fragments in
 * nvjpeg2kdec.c.  The tests are intentionally small and GPU-free.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAX_COMPONENTS 4

static int failures;

static void check(int condition, const char *name, const char *detail)
{
    if (condition) {
        printf("[PASS] %s\n", name);
    } else {
        printf("[FAIL] %s: %s\n", name, detail);
        failures++;
    }
}

/* Fixed byte-position logic used by parse_hints() in nvjpeg2kdec.c. */
static int nlt3_detected_by_fixed_code(const uint8_t *segment)
{
    int len = (segment[0] << 8) | segment[1];

    /* LNLT includes two length bytes; each record is Cnlt(2), Tnlt(1), BDnlt(1). */
    for (int offset = 4; offset + 1 < len; offset += 4) {
        if (segment[offset] == 3)
            return 1;
    }
    return 0;
}

static void test_nlt_marker_position(void)
{
    /* LNLT=6, Cnlt=3, Tnlt=0, BDnlt=16.  This is not Type 3. */
    static const uint8_t c3_t0[] = { 0x00, 0x06, 0x00, 0x03, 0x00, 0x10 };
    check(nlt3_detected_by_fixed_code(c3_t0) == 0,
          "28-02 NLT parser only flags the Tnlt byte",
          "parse_hints() did not ignore Cnlt=3 when Tnlt=0");

    static const uint8_t c0_t3[] = { 0x00, 0x06, 0x00, 0x00, 0x03, 0x10 };
    check(nlt3_detected_by_fixed_code(c0_t3) == 1,
          "28-02b NLT parser still detects Tnlt=3",
          "parse_hints() missed a valid 16-bit-Cnlt Type 3 marker");

    /* Real multi-component NLT segments contain one 4-byte record per
     * component. Type 3 is valid even when it is not the first record. */
    static const uint8_t later_type3[] = {
        0x00, 0x0A,
        0x00, 0x00, 0x00, 0x10,
        0x00, 0x01, 0x03, 0x10
    };
    check(nlt3_detected_by_fixed_code(later_type3) == 1,
          "28-02c NLT parser scans every component record",
          "parse_hints() inspected only the first NLT record");

    /* A truncated segment must not inspect a byte beyond its declared length. */
    static const uint8_t truncated[] = { 0x00, 0x05, 0x00, 0x00, 0x03, 0x10 };
    check(nlt3_detected_by_fixed_code(truncated) == 0,
          "28-02d truncated NLT segment is ignored",
          "parse_hints() accepted an incomplete NLT segment");
}

typedef struct StreamSignature {
    uint32_t width;
    uint32_t height;
    uint32_t ncomp;
    uint16_t rsiz;
    uint8_t  precision[MAX_COMPONENTS];
    uint8_t  sgn[MAX_COMPONENTS];
    uint8_t  sub_x[MAX_COMPONENTS];
    uint8_t  sub_y[MAX_COMPONENTS];
    uint8_t  bad_off;
    uint8_t  has_nlt3;
    uint8_t  valid;
} StreamSignature;

static int signature_matches_fixed(const StreamSignature *a,
                                   const StreamSignature *b)
{
    if (!a->valid || !b->valid)
        return 0;
    return a->width == b->width &&
           a->height == b->height &&
           a->ncomp == b->ncomp &&
           a->rsiz == b->rsiz &&
           !memcmp(a->precision, b->precision, sizeof(a->precision)) &&
           !memcmp(a->sgn, b->sgn, sizeof(a->sgn)) &&
           !memcmp(a->sub_x, b->sub_x, sizeof(a->sub_x)) &&
           !memcmp(a->sub_y, b->sub_y, sizeof(a->sub_y)) &&
           a->bad_off == b->bad_off &&
           a->has_nlt3 == b->has_nlt3;
}

typedef struct ComponentLayout {
    uint8_t precision[MAX_COMPONENTS];
    uint8_t sgn[MAX_COMPONENTS];
    uint8_t sub_x[MAX_COMPONENTS];
    uint8_t sub_y[MAX_COMPONENTS];
} ComponentLayout;

/* Models parse_hints()/decode_frame(): precision/sign are stored per component. */
static StreamSignature signature_from_fixed_code(const ComponentLayout *layout)
{
    StreamSignature sig;
    memset(&sig, 0, sizeof(sig));
    sig.width = 1920;
    sig.height = 1080;
    sig.ncomp = 3;
    sig.rsiz = 0;
    memcpy(sig.precision, layout->precision, sizeof(sig.precision));
    memcpy(sig.sgn, layout->sgn, sizeof(sig.sgn));
    memcpy(sig.sub_x, layout->sub_x, sizeof(sig.sub_x));
    memcpy(sig.sub_y, layout->sub_y, sizeof(sig.sub_y));
    sig.valid = 1;
    return sig;
}

static void test_sticky_component_precision(void)
{
    ComponentLayout first = {
        { 8, 10, 10, 0 }, { 0, 0, 0, 0 },
        { 1, 1, 1, 0 }, { 1, 1, 1, 0 }
    };
    ComponentLayout next = {
        { 8, 8, 8, 0 }, { 0, 0, 0, 0 },
        { 1, 1, 1, 0 }, { 1, 1, 1, 0 }
    };
    StreamSignature first_sig = signature_from_fixed_code(&first);
    StreamSignature next_sig = signature_from_fixed_code(&next);

    /* check_components() rejects the first stream because components differ. */
    int first_stream_is_gpu_unsupported =
        first.precision[1] != first.precision[0] ||
        first.precision[2] != first.precision[0] ||
        first.sgn[1] != first.sgn[0] ||
        first.sgn[2] != first.sgn[0];

    check(first_stream_is_gpu_unsupported,
          "28-03 mixed component precision is GPU-unsupported",
          "fixture construction error");
    check(!signature_matches_fixed(&first_sig, &next_sig),
          "28-04 sticky signature distinguishes component precision/sign",
          "sticky signature collapsed per-component precision/sign");

    ComponentLayout signed_first = {
        { 8, 8, 8, 0 }, { 0, 1, 0, 0 },
        { 1, 1, 1, 0 }, { 1, 1, 1, 0 }
    };
    ComponentLayout unsigned_next = {
        { 8, 8, 8, 0 }, { 0, 0, 0, 0 },
        { 1, 1, 1, 0 }, { 1, 1, 1, 0 }
    };
    StreamSignature signed_sig = signature_from_fixed_code(&signed_first);
    StreamSignature unsigned_sig = signature_from_fixed_code(&unsigned_next);

    check(!signature_matches_fixed(&signed_sig, &unsigned_sig),
          "28-04b sticky signature distinguishes component sign",
          "sticky signature collapsed per-component sign");
}

typedef enum Format {
    FORMAT_NONE = -1,
    FORMAT_CUDA = 1,
    FORMAT_SYSTEM = 2,
} Format;

/* Fixed post-negotiation behavior used by decode_frame(). */
static int decode_result_after_fixed_negotiation(Format selected,
                                                 int *got_frame)
{
    *got_frame = 0;
    if (selected == FORMAT_NONE)
        return -1;
    if (selected == FORMAT_CUDA) {
        /* The real branch allocates an AVHWFramesContext here. */
        *got_frame = 1;
        return 0;
    }

    /* A selected software format continues to ensure_buffers()/Decode(). */
    *got_frame = 1;
    return 0;
}

static void test_format_none_aborts_decode(void)
{
    int got_frame;
    int ret = decode_result_after_fixed_negotiation(FORMAT_NONE, &got_frame);

    check(ret < 0 && !got_frame,
          "28-05 AV_PIX_FMT_NONE aborts decode negotiation",
          "decode continued after explicit format rejection");
}

typedef enum NvStatusRoute {
    NV_STATUS_CONTINUE,
    NV_STATUS_SOFTWARE_FALLBACK,
    NV_STATUS_FATAL_ERROR,
} NvStatusRoute;

static int nvjpeg2k_status_known(int status)
{
    return status >= 0 && status <= 10;
}

static NvStatusRoute nvjpeg2k_status_route(int status)
{
    if (status == 0)
        return NV_STATUS_CONTINUE;
    if (!nvjpeg2k_status_known(status) || status == 3 || status == 4 ||
        status == 7 || status == 9 || status == 10)
        return NV_STATUS_SOFTWARE_FALLBACK;
    return NV_STATUS_FATAL_ERROR;
}

static void test_unknown_nvjpeg2k_status_falls_back(void)
{
    check(nvjpeg2k_status_route(11) == NV_STATUS_SOFTWARE_FALLBACK,
          "28-06 unknown nvJPEG2000 status falls back to software",
          "an unrecognized numeric status was treated as a fatal frame error");
    check(nvjpeg2k_status_route(10) == NV_STATUS_SOFTWARE_FALLBACK,
          "28-07 TILE_TOO_LARGE falls back to software",
          "known unsupported tile status was not routed to software");
    check(nvjpeg2k_status_route(8) == NV_STATUS_FATAL_ERROR,
          "28-08 known internal error keeps fatal error policy",
          "a known internal failure was incorrectly classified as an unknown status");
}

int main(void)
{
    printf("=== T28 JPEG 2000 decoder audit regression tests ===\n");
    test_nlt_marker_position();
    test_sticky_component_precision();
    test_format_none_aborts_decode();
    test_unknown_nvjpeg2k_status_falls_back();
    printf("=== T28 summary: %d failure(s) ===\n", failures);
    return failures ? 1 : 0;
}
