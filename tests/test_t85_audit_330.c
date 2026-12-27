/*
 * T85: v3.3.0 JPEG 2000 decoder audit regression test (R26-R30).
 *
 * Tests:
 *   R26: nvjpeg2k_decode_close() treats pre-existing pool->retain_on_error
 *        as a teardown retention error (sets close_ret & retain_cuda_dlls)
 *        and preserves the first cleanup error across free_device_mem().
 *   R27: nvjpeg2k_decode_packet() done: guards
 *        nvjpeg2k_thread_state_mark_unsupported() with if (sticky) so a
 *        failed cleanup does not poison shared thread state.
 *   R28: attach_jp2_icc_profile() avoids appending duplicate
 *        AV_FRAME_DATA_ICC_PROFILE side data when already present.
 *   R29: nvjpeg2k_pinned_frame_alloc() rejects size == 0 || size > INT_MAX;
 *        sysmem_zc_xyz12 calls av_frame_unref(frame) before assigning buf[0].
 *   R30: Behavioral test of nvjpeg2k_pack_plane_data_nofence() verifying
 *        shift == 0 with mismatched bpp/dst_b does NOT perform a raw memcpy.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "libavcodec/nvjpeg2k_pack.h"

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size;
    char *data;

    if (!f || fseek(f, 0, SEEK_END) != 0) {
        if (f)
            fclose(f);
        return NULL;
    }
    size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    data = malloc((size_t)size + 1);
    if (!data) {
        fclose(f);
        return NULL;
    }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) {
        free(data);
        fclose(f);
        return NULL;
    }
    data[size] = '\0';
    fclose(f);
    return data;
}

static int section_contains_before(const char *text, const char *start_marker,
                                   const char *end_marker, const char *needle)
{
    const char *s = text ? strstr(text, start_marker) : NULL;
    const char *e;
    size_t len;
    const char *hit;

    if (!s)
        return 0;
    e = end_marker ? strstr(s + strlen(start_marker), end_marker) : NULL;
    hit = strstr(s, needle);
    if (!hit)
        return 0;
    if (!e)
        return 1;
    len = (size_t)(e - s);
    return (size_t)(hit - s) < len;
}

int main(int argc, char **argv)
{
    const char *dec_path = argc > 1 ? argv[1] :
        "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c";
    char *src = read_file(dec_path);
    int passed = 0;
    int failed = 0;

    if (!src) {
        fprintf(stderr, "T85 FAIL: unable to read %s\n", dec_path);
        return 1;
    }

#define CHECK(cond, label) do { \
        if (cond) { printf("[PASS] %s\n", label); passed++; } \
        else { printf("[FAIL] %s\n", label); failed++; } \
    } while (0)

    /* R26a: close() marks pool_free_failed when retain_on_error was already set */
    CHECK(section_contains_before(src, "nvjpeg2k_decode_close(AVCodecContext",
                                  "/* Do not destroy asynchronous CUDA state",
                                  "} else if (pool->retain_on_error) {"),
          "85-01 R26a close() reports pre-existing pool->retain_on_error");

    /* R26b: close() preserves first error across free_device_mem() */
    CHECK(section_contains_before(src, "nvjpeg2k_decode_close(AVCodecContext",
                                  "cleanup_ret = free_device_cache(ctx);",
                                  "close_ret = close_ret < 0 ? close_ret : cleanup_ret;"),
          "85-02 R26b close() preserves first error across free_device_mem()");

    /* R27: done: guards nvjpeg2k_thread_state_mark_unsupported() with if (sticky) */
    CHECK(section_contains_before(src, "cleanup_ret = free_pinned_cache(ctx);",
                                  "if (ret < 0 && !fallback)",
                                  "if (sticky)\n            nvjpeg2k_thread_state_mark_unsupported(ctx, &sig);"),
          "85-03 R27 done: guards mark_unsupported() with if (sticky)");

    /* R28: attach_jp2_icc_profile skips duplicate ICC side data */
    CHECK(section_contains_before(src, "static int attach_jp2_icc_profile(",
                                  "while ((colr = find_jp2_box_next",
                                  "if (av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE))"),
          "85-04 R28 attach_jp2_icc_profile() avoids duplicate ICC side data");

    /* R29a: nvjpeg2k_pinned_frame_alloc validates size bounds before (int) cast */
    CHECK(section_contains_before(src, "static AVBufferRef *nvjpeg2k_pinned_frame_alloc(",
                                  "ff_mutex_lock(&pool->mutex);",
                                  "!size || size > (size_t)INT_MAX"),
          "85-05 R29a pinned_frame_alloc() rejects size == 0 or > INT_MAX");

    /* R29b: sysmem_zc_xyz12 calls av_frame_unref(frame) before assigning buf[0] */
    CHECK(section_contains_before(src, "} else if (!use_hw && sysmem_zc_xyz12) {",
                                  "frame->buf[0] = zc_buf_ref;",
                                  "av_frame_unref(frame);"),
          "85-06 R29b sysmem_zc_xyz12 unrefs frame before assigning buf[0]");

    /* R30: Behavioral proof — shift == 0 with bpp=2, dst_b=1 must pack elements,
     * not memcpy raw bytes. */
    {
        uint16_t src_u16[8] = {
            0x0111, 0x0222, 0x0333, 0x0444,
            0x0555, 0x0666, 0x0777, 0x0888
        };
        uint8_t dst_u8[8] = { 0 };
        const uint8_t expected[8] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88
        };
        int used_nt = 0;
        int rc = nvjpeg2k_pack_plane_data_nofence(
            dst_u8, 8, src_u16, sizeof(src_u16),
            2, 1, 8, 1, 8, 8, 0, &used_nt);
        CHECK(rc == 0 && memcmp(dst_u8, expected, sizeof(expected)) == 0,
              "85-07 R30 pack_plane_data_nofence handles shift==0 with bpp!=dst_b");
    }

    /* R30b: Same test for bpp=1, dst_b=2, shift==0 (expand byte elements to u16) */
    {
        uint8_t src_u8[4] = { 0x12, 0x34, 0x56, 0x78 };
        uint16_t dst_u16[4] = { 0 };
        const uint16_t expected[4] = { 0x0012, 0x0034, 0x0056, 0x0078 };
        int used_nt = 0;
        int rc = nvjpeg2k_pack_plane_data_nofence(
            (uint8_t *)dst_u16, sizeof(dst_u16), src_u8, sizeof(src_u8),
            1, 2, 4, 1, 8, 8, 0, &used_nt);
        CHECK(rc == 0 && memcmp(dst_u16, expected, sizeof(expected)) == 0,
              "85-08 R30b pack_plane_data_nofence handles shift==0 with bpp=1, dst_b=2");
    }

    free(src);
    printf("T85 summary: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
