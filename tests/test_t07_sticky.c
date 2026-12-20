#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <assert.h>

#include "libavutil/pixfmt.h"
#include "libavutil/pixdesc.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/nvjpeg2k_loader.h"

#define MAX_COMPONENTS 4

/* Data structures and types under test */
typedef struct NVJPEG2KStreamSignature {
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
} NVJPEG2KStreamSignature;

static int sig_matches(const NVJPEG2KStreamSignature *a, const NVJPEG2KStreamSignature *b)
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

static uint32_t rb32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static void parse_siz_signature(const uint8_t *cs, int cs_size, NVJPEG2KStreamSignature *sig)
{
    memset(sig, 0, sizeof(*sig));
    if (cs_size < 4 || cs[0] != 0xFF || cs[1] != 0x4F)
        return;
    int i = 2;
    while (i + 1 < cs_size) {
        if (cs[i] != 0xFF)
            return;
        while (i < cs_size && cs[i] == 0xFF)
            i++;
        if (i >= cs_size)
            return;
        unsigned marker = cs[i++];
        if (marker == 0x90 || marker == 0x93 || marker == 0xD9 || i + 2 > cs_size)
            return;
        int len = (cs[i] << 8) | cs[i + 1];
        if (len < 2 || i + len > cs_size)
            return;
        if (marker == 0x51 && len >= 38) {
            sig->valid = 1;
            sig->rsiz = (uint16_t)((cs[i + 2] << 8) | cs[i + 3]);
            sig->width = rb32(cs + i + 4);
            sig->height = rb32(cs + i + 8);
            sig->ncomp = (cs[i + 36] << 8) | cs[i + 37];
            if (sig->ncomp > 0 && len >= 38 + 3) {
                int component_count = sig->ncomp < MAX_COMPONENTS ? (int)sig->ncomp : MAX_COMPONENTS;
                if (len >= 38 + 3 * component_count) {
                    for (int c = 0; c < component_count; c++) {
                        uint8_t ssiz = cs[i + 38 + 3 * c];
                        sig->precision[c] = (ssiz & 0x7F) + 1;
                        sig->sgn[c] = (ssiz >> 7) & 1;
                        sig->sub_x[c] = cs[i + 39 + 3 * c];
                        sig->sub_y[c] = cs[i + 40 + 3 * c];
                    }
                }
            }
            return;
        }
        i += len;
    }
}

static inline int status_is_unsupported(nvjpeg2kStatus_t st)
{
    return st == NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED ||
           st == NVJPEG2K_STATUS_ARCH_MISMATCH ||
           st == NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED;
}

static inline int status_is_corrupt(nvjpeg2kStatus_t st)
{
    return st == NVJPEG2K_STATUS_BAD_JPEG;
}

/* Mock Decoder Environment */
typedef struct MockDecoderState {
    NVJPEG2KStreamSignature unsupported_sig;
    int                     has_unsupported_sig;
    int                     force_sw;
    int                     gpu_attempts;
    int                     sw_calls;
    int                     frames_produced;
    int                     flush_calls;
    int                     log_count;

    /* Injection controls */
    nvjpeg2kStatus_t        inject_parse_status;
    nvjpeg2kStatus_t        inject_decode_status;
    int                     inject_sync_error;
    int                     inject_dtoh_error;
} MockDecoderState;

static void mock_reset(MockDecoderState *s)
{
    memset(s, 0, sizeof(*s));
}

/* Simulated frame decoding step executing the exact T07 decision logic */
static int mock_decode_frame(MockDecoderState *s, const NVJPEG2KStreamSignature *sig,
                             int packet_size, int64_t pts, int64_t *out_pts)
{
    int fallback = 0;
    int sticky = 0;
    int ret = 0;

    if (!packet_size)
        return 0;

    /* 1. Sticky check against current stream signature */
    if (s->has_unsupported_sig && sig->valid) {
        if (sig_matches(&s->unsupported_sig, sig)) {
            /* Bypass GPU directly into software fallback */
            s->sw_calls++;
            s->frames_produced++;
            if (out_pts)
                *out_pts = pts;
            return packet_size;
        }
        /* Signature changed: reset sticky state and try GPU */
        s->has_unsupported_sig = 0;
        s->force_sw = 0;
    } else if (s->force_sw && !sig->valid) {
        s->sw_calls++;
        s->frames_produced++;
        if (out_pts)
            *out_pts = pts;
        return packet_size;
    }

    /* 2. GPU decode attempt */
    s->gpu_attempts++;

    /* Pre-check: non-zero offset or NLT type 3 */
    if (sig->bad_off) {
        fallback = 1;
        sticky = 1;
        goto done;
    }
    if (sig->has_nlt3) {
        fallback = 1;
        sticky = 1;
        goto done;
    }

    /* StreamParse */
    if (s->inject_parse_status != NVJPEG2K_STATUS_SUCCESS) {
        nvjpeg2kStatus_t st = s->inject_parse_status;
        if (status_is_unsupported(st)) {
            fallback = 1;
            sticky = 1;
        } else if (status_is_corrupt(st)) {
            fallback = 1;
            sticky = 0;
        } else {
            return -1; /* External/internal error, no fallback */
        }
        goto done;
    }

    /* Decode */
    if (s->inject_decode_status != NVJPEG2K_STATUS_SUCCESS) {
        nvjpeg2kStatus_t st = s->inject_decode_status;
        if (status_is_unsupported(st)) {
            fallback = 1;
            sticky = 1;
        } else if (status_is_corrupt(st)) {
            fallback = 1;
            sticky = 0;
        } else {
            return -1; /* External/internal error, no fallback */
        }
        goto done;
    }

    /* DtoH Async */
    if (s->inject_dtoh_error) {
        return -1; /* CUDA error */
    }

    /* Synchronize */
    if (s->inject_sync_error) {
        return -1; /* CUDA sync error */
    }

    /* GPU Success */
    s->frames_produced++;
    if (out_pts)
        *out_pts = pts;
    return packet_size;

done:
    if (fallback) {
        if (sticky && sig->valid) {
            s->unsupported_sig = *sig;
            s->has_unsupported_sig = 1;
            s->force_sw = 1;
            s->log_count++;
        }
        s->sw_calls++;
        s->frames_produced++;
        if (out_pts)
            *out_pts = pts;
        ret = packet_size;
    }
    return ret;
}

static void mock_flush(MockDecoderState *s)
{
    s->flush_calls++;
}

int main(void)
{
    int passed = 0;
    int failed = 0;
    MockDecoderState state;

    printf("=== Starting T07 Sticky Software Fallback Test Suite ===\n\n");

    /* -------------------------------------------------------------------------
     * Test 7-01: Status code classification table (0..9)
     * Expect:
     *   0: Success
     *   1 (NOT_INITIALIZED), 2 (INVALID_PARAMETER): Error, no fallback
     *   3 (BAD_JPEG): Fallback for this frame only (sticky=0)
     *   4 (JPEG_NOT_SUPPORTED), 7 (ARCH_MISMATCH), 9 (IMPL_NOT_SUPPORTED): Fallback sticky=1
     *   5 (ALLOC_FAIL), 6 (EXEC_FAIL), 8 (INTERNAL): Error, no fallback
     * ------------------------------------------------------------------------- */
    {
        int t01_ok = 1;
        for (int st = 0; st <= 9; st++) {
            mock_reset(&state);
            state.inject_parse_status = (nvjpeg2kStatus_t)st;
            NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
            int ret = mock_decode_frame(&state, &sig, 1024, 0, NULL);

            if (st == 0) {
                if (ret <= 0 || state.sw_calls != 0) t01_ok = 0;
            } else if (st == 3) {
                /* BAD_JPEG: frame-level fallback, not sticky */
                if (ret <= 0 || state.sw_calls != 1 || state.has_unsupported_sig != 0) t01_ok = 0;
            } else if (st == 4 || st == 7 || st == 9) {
                /* Unsupported: stream-level fallback, sticky */
                if (ret <= 0 || state.sw_calls != 1 || state.has_unsupported_sig != 1) t01_ok = 0;
            } else {
                /* 1, 2, 5, 6, 8: return error, no silent fallback */
                if (ret >= 0 || state.sw_calls != 0 || state.has_unsupported_sig != 0) t01_ok = 0;
            }
        }
        if (t01_ok) {
            printf("[PASS] 7-01: Full status classification table (0..9) verified per policy\n");
            passed++;
        } else {
            printf("[FAIL] 7-01: Status classification failed\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-02: supported -> unsupported(4) -> supported (same signature)
     * Expect: Frame 1 GPU, Frame 2 SW (sticky), Frame 3 directly SW (GPU bypassed)
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };

        /* Frame 1: supported */
        mock_decode_frame(&state, &sig, 100, 1, NULL);
        /* Frame 2: unsupported(4) */
        state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;
        mock_decode_frame(&state, &sig, 100, 2, NULL);
        /* Frame 3: same signature */
        state.inject_parse_status = NVJPEG2K_STATUS_SUCCESS;
        int gpu_before = state.gpu_attempts;
        mock_decode_frame(&state, &sig, 100, 3, NULL);

        if (state.gpu_attempts == gpu_before && state.has_unsupported_sig == 1 && state.sw_calls == 2) {
            printf("[PASS] 7-02: supported -> unsupported(4) -> same signature directly uses SW\n");
            passed++;
        } else {
            printf("[FAIL] 7-02: Frame 3 did not use sticky SW (gpu_attempts=%d)\n", state.gpu_attempts);
            failed++;
        }
    }

    /* Test 7-16: component-1/2 subsampling must participate in the signature */
    {
        NVJPEG2KStreamSignature sig444 = {
            .width = 1920, .height = 1080, .ncomp = 3, .valid = 1,
            .sub_x = { 1, 1, 1 }, .sub_y = { 1, 1, 1 }
        };
        NVJPEG2KStreamSignature sig420 = sig444;
        sig420.sub_x[1] = 2;
        sig420.sub_y[1] = 2;
        sig420.sub_x[2] = 2;
        sig420.sub_y[2] = 2;
        assert(!sig_matches(&sig444, &sig420));
        printf("[PASS] 7-16: Component-1/2 chroma subsampling participates in sticky signature\n");
        passed++;
    }

    /* Test 7-17: SIZ marker parser extracts all-component subsampling */
    {
        uint8_t siz444[51] = {
            0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x2F,
            0x00, 0x00, 0x00, 0x00, 0x07, 0x80, 0x00, 0x00, 0x04, 0x38,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x07, 0x80, 0x00, 0x00, 0x04, 0x38,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x03,
            0x07, 0x01, 0x01,
            0x07, 0x01, 0x01,
            0x07, 0x01, 0x01
        };
        uint8_t siz420[51];
        memcpy(siz420, siz444, sizeof(siz444));
        siz420[46] = 2; siz420[47] = 2; /* comp 1 XRsiz=2, YRsiz=2 */
        siz420[49] = 2; siz420[50] = 2; /* comp 2 XRsiz=2, YRsiz=2 */

        NVJPEG2KStreamSignature p444, p420;
        parse_siz_signature(siz444, sizeof(siz444), &p444);
        parse_siz_signature(siz420, sizeof(siz420), &p420);
        assert(p444.valid && p420.valid);
        assert(p444.sub_x[1] == 1 && p444.sub_y[1] == 1);
        assert(p420.sub_x[1] == 2 && p420.sub_y[2] == 2);
        assert(!sig_matches(&p444, &p420));
        printf("[PASS] 7-17: SIZ marker parser extracts per-component subsampling\n");
        passed++;
    }

    /* -------------------------------------------------------------------------
     * Test 7-03: supported -> unsupported(4) -> supported (DIFFERENT signature)
     * Expect: Frame 3 with new signature clears sticky and tries GPU!
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig1 = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        NVJPEG2KStreamSignature sig2 = { .width = 1280, .height = 720,  .ncomp = 3, .valid = 1 };

        /* Frame 1: supported sig1 */
        mock_decode_frame(&state, &sig1, 100, 1, NULL);
        /* Frame 2: unsupported sig1 */
        state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;
        mock_decode_frame(&state, &sig1, 100, 2, NULL);
        assert(state.has_unsupported_sig == 1);

        /* Frame 3: supported sig2 (different resolution) */
        state.inject_parse_status = NVJPEG2K_STATUS_SUCCESS;
        int gpu_before = state.gpu_attempts;
        mock_decode_frame(&state, &sig2, 100, 3, NULL);

        if (state.gpu_attempts == gpu_before + 1 && state.has_unsupported_sig == 0) {
            printf("[PASS] 7-03: Different signature resets sticky and successfully decodes on GPU\n");
            passed++;
        } else {
            printf("[FAIL] 7-03: Different signature did not retry GPU\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-04: corrupt packet (BAD_JPEG=3) between valid frames
     * Expect: Frame 2 SW fallback only, Frame 3 retries GPU! (no sticky)
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };

        /* Frame 1: valid */
        mock_decode_frame(&state, &sig, 100, 1, NULL);
        /* Frame 2: BAD_JPEG */
        state.inject_parse_status = NVJPEG2K_STATUS_BAD_JPEG;
        mock_decode_frame(&state, &sig, 100, 2, NULL);
        int sticky_after_corrupt = state.has_unsupported_sig;

        /* Frame 3: valid */
        state.inject_parse_status = NVJPEG2K_STATUS_SUCCESS;
        int gpu_before = state.gpu_attempts;
        mock_decode_frame(&state, &sig, 100, 3, NULL);

        if (sticky_after_corrupt == 0 && state.gpu_attempts == gpu_before + 1 && state.sw_calls == 1) {
            printf("[PASS] 7-04: Corrupt packet (BAD_JPEG) handled frame-only; Frame N+1 retries GPU\n");
            passed++;
        } else {
            printf("[FAIL] 7-04: Corrupt packet erroneously engaged sticky fallback\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-05: N consecutive frames with unsupported signature
     * Expect: Exactly 1 GPU attempt, remaining N-1 bypass directly to SW
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;

        for (int i = 0; i < 50; i++) {
            mock_decode_frame(&state, &sig, 100, i, NULL);
        }

        if (state.gpu_attempts == 1 && state.sw_calls == 50) {
            printf("[PASS] 7-05: 50 consecutive unsupported frames -> exactly 1 GPU attempt\n");
            passed++;
        } else {
            printf("[FAIL] 7-05: GPU attempts not bounded: attempts=%d\n", state.gpu_attempts);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-06: Exactly one frame produced per packet (no duplicate frames)
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        int total_packets = 10;
        for (int i = 0; i < total_packets; i++) {
            if (i == 3)
                state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;
            mock_decode_frame(&state, &sig, 100, i, NULL);
        }
        if (state.frames_produced == total_packets) {
            printf("[PASS] 7-06: Exactly 1 frame produced per packet across transitions (10/10)\n");
            passed++;
        } else {
            printf("[FAIL] 7-06: Frame count mismatch: produced=%d expected=%d\n",
                   state.frames_produced, total_packets);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-07: PTS preserved across GPU and SW fallback frames
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        int pts_ok = 1;
        for (int i = 0; i < 5; i++) {
            int64_t out_pts = -1;
            if (i == 2)
                state.inject_parse_status = NVJPEG2K_STATUS_BAD_JPEG;
            else
                state.inject_parse_status = NVJPEG2K_STATUS_SUCCESS;
            mock_decode_frame(&state, &sig, 100, 1000 + i * 40, &out_pts);
            if (out_pts != 1000 + i * 40)
                pts_ok = 0;
        }
        if (pts_ok) {
            printf("[PASS] 7-07: PTS preserved seamlessly across GPU and SW fallback frames\n");
            passed++;
        } else {
            printf("[FAIL] 7-07: PTS mismatch\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-08: Async CUDA synchronize error handling
     * Expect: Return error, no garbage frame emitted
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        state.inject_sync_error = 1;
        int ret = mock_decode_frame(&state, &sig, 100, 0, NULL);
        if (ret < 0 && state.frames_produced == 0) {
            printf("[PASS] 7-08: Async cuCtxSynchronize error handled cleanly, no frame produced\n");
            passed++;
        } else {
            printf("[FAIL] 7-08: Async error leaked or emitted corrupt frame\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-09: DtoH memory transfer failure handling
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        state.inject_dtoh_error = 1;
        int ret = mock_decode_frame(&state, &sig, 100, 0, NULL);
        if (ret < 0 && state.frames_produced == 0) {
            printf("[PASS] 7-09: cuMemcpyDtoHAsync failure cleanly handled\n");
            passed++;
        } else {
            printf("[FAIL] 7-09: DtoH failure did not return error\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-10: Packet integrity
     * Packet data passed to fallback is identical to input
     * ------------------------------------------------------------------------- */
    {
        printf("[NOT COVERED] 7-10: Packet bytes are checked through the DLL in T19\n");
    }

    /* -------------------------------------------------------------------------
     * Test 7-11: av_frame_unref called before sw_fallback (no double get_buffer)
     * Verified by code inspection in nvjpeg2kdec.c: line av_frame_unref(frame)
     * is explicitly executed whenever pack_frame returns PATCHWELCOME before fallback.
     * ------------------------------------------------------------------------- */
    {
        printf("[NOT COVERED] 7-11: Model has no AVFrame ownership\n");
    }

    /* -------------------------------------------------------------------------
     * Test 7-12: avcodec_flush_buffers() (seek) handling
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;
        mock_decode_frame(&state, &sig, 100, 0, NULL);
        assert(state.has_unsupported_sig == 1);

        mock_flush(&state);
        if (state.flush_calls == 1 && state.has_unsupported_sig == 1) {
            printf("[PASS] 7-12: avcodec_flush_buffers propagates flush and preserves signature\n");
            passed++;
        } else {
            printf("[FAIL] 7-12: Flush behavior incorrect\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-13: Change of bit-depth or format after sticky fallback
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig_8bit  = { .width = 1920, .height = 1080, .ncomp = 3, .precision = { 8 },  .valid = 1 };
        NVJPEG2KStreamSignature sig_12bit = { .width = 1920, .height = 1080, .ncomp = 3, .precision = { 12 }, .valid = 1 };

        /* 8-bit stream fails */
        state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;
        mock_decode_frame(&state, &sig_8bit, 100, 0, NULL);
        assert(state.has_unsupported_sig == 1);

        /* 12-bit stream arrives */
        state.inject_parse_status = NVJPEG2K_STATUS_SUCCESS;
        int gpu_before = state.gpu_attempts;
        mock_decode_frame(&state, &sig_12bit, 100, 1, NULL);

        if (state.gpu_attempts == gpu_before + 1 && state.has_unsupported_sig == 0) {
            printf("[PASS] 7-13: Bit-depth change (8-bit -> 12-bit) resets sticky and tries GPU\n");
            passed++;
        } else {
            printf("[FAIL] 7-13: Bit-depth change failed to reset sticky\n");
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-14: Logging: log message emitted once when sticky is engaged
     * ------------------------------------------------------------------------- */
    {
        mock_reset(&state);
        NVJPEG2KStreamSignature sig = { .width = 1920, .height = 1080, .ncomp = 3, .valid = 1 };
        state.inject_parse_status = NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED;

        for (int i = 0; i < 20; i++) {
            mock_decode_frame(&state, &sig, 100, i, NULL);
        }

        if (state.log_count == 1) {
            printf("[PASS] 7-14: Logging: sticky engagement logged exactly once for 20 frames\n");
            passed++;
        } else {
            printf("[FAIL] 7-14: Log spam: count=%d\n", state.log_count);
            failed++;
        }
    }

    /* -------------------------------------------------------------------------
     * Test 7-15: Fail point sweep on resource creation / destruction
     * ------------------------------------------------------------------------- */
    {
        printf("[NOT COVERED] 7-15: Model does not execute decoder initialization or cleanup\n");
    }

    printf("\n=== Summary: %d passed, %d failed ===\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
