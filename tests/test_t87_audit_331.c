/*
 * T87: v3.3.1 JPEG 2000 decoder audit regression test (R31-R33).
 *
 * Tests:
 *   R31: Custom allocator eviction/free failures in nv_dev_free() and
 *        nv_pinned_free() retain unfreed pointers in overflow tracking
 *        arrays instead of dropping them permanently; free_device_cache(),
 *        free_pinned_cache(), and nvjpeg2k_decode_close() track them.
 *   R32: nvjpeg2k_decode_close() records AVERROR_EXTERNAL in close_ret and
 *        retains CUDA DLL ownership when cleanup_cuda == 0 leaves resources
 *        or the pinned frame pool unfreed.
 *   R33: Behavioral validation of nvjpeg2k_pack_plane_data_nofence() rejects
 *        invalid depth values (depth < 1, depth > 16, depth > dst_b * 8).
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
        fprintf(stderr, "T87 FAIL: unable to read %s\n", dec_path);
        return 1;
    }

#define CHECK(cond, label) do { \
        if (cond) { printf("[PASS] %s\n", label); passed++; } \
        else { printf("[FAIL] %s\n", label); failed++; } \
    } while (0)

    /* R31a: nv_dev_free retains failed-free pointer instead of dropping it */
    CHECK(section_contains_before(src, "static int nv_dev_free(",
                                  "static int nv_pinned_malloc(",
                                  "retain_failed_device_free(ctx, (CUdeviceptr)(uintptr_t)ptr"),
          "87-01 R31a nv_dev_free retains failed-free pointer");

    /* R31b: nv_pinned_free retains failed-free pointer instead of dropping it */
    CHECK(section_contains_before(src, "static int nv_pinned_free(",
                                  "static av_cold int nvjpeg2k_decode_init(",
                                  "retain_failed_host_free(ctx, ptr"),
          "87-02 R31b nv_pinned_free retains failed-free pointer");

    /* R31c: overflow arrays exist and are retried by free_device_cache / free_pinned_cache */
    CHECK(section_contains_before(src, "static int free_device_cache(",
                                  "static int free_pinned_cache(",
                                  "ctx->dev_failed_count") &&
          section_contains_before(src, "static int free_pinned_cache(",
                                  "static int retain_failed_device_free(",
                                  "ctx->pinned_failed_count"),
          "87-03 R31c cache cleanup retries failed-free overflow arrays");

    /* R31d: retain_failed_* spill into overflow arrays when cache is full */
    CHECK(section_contains_before(src, "static int retain_failed_device_free(",
                                  "static int retain_failed_host_free(",
                                  "ctx->dev_failed_count < NVJPEG2K_ALLOC_CACHE_SLOTS") &&
          section_contains_before(src, "static int retain_failed_host_free(",
                                  "/* NVJ2K_PARSER_BEGIN */",
                                  "ctx->pinned_failed_count < NVJPEG2K_ALLOC_CACHE_SLOTS"),
          "87-04 R31d retain_failed_* spill into overflow arrays when cache full");

    /* R32a: close() checks dev_failed_count, pinned_failed_count, and retained pool */
    CHECK(section_contains_before(src, "/* Do not destroy asynchronous CUDA state",
                                  "if (retain_cuda_dlls)",
                                  "ctx->dev_failed_count > 0 || ctx->pinned_failed_count > 0") &&
          section_contains_before(src, "/* Do not destroy asynchronous CUDA state",
                                  "if (retain_cuda_dlls)",
                                  "retained_pool"),
          "87-05 R32a close() checks failed-free overflow arrays and retained pool");

    /* R32b: close() records AVERROR_EXTERNAL when cleanup_cuda == 0 retains resources */
    CHECK(section_contains_before(src, "/* Do not destroy asynchronous CUDA state",
                                  "/* Restore prior context only",
                                  "close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;"),
          "87-06 R32b close() records AVERROR_EXTERNAL when cleanup_cuda == 0 retains resources");

    /* R33: Behavioral validation of depth bounds in nvjpeg2k_pack_plane_data_nofence() */
    {
        uint8_t src_buf[32];
        uint8_t dst_buf[64];
        memset(src_buf, 0x3F, sizeof(src_buf));
        memset(dst_buf, 0xAA, sizeof(dst_buf));

        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 8, src_buf, 8,
                                               1, 1, 8, 1, 0, 1, 0, NULL) < 0,
              "87-07 R33a pack_plane rejects depth < 1");
        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 8, src_buf, 8,
                                               1, 1, 8, 1, 12, 8, 0, NULL) < 0,
              "87-08 R33b pack_plane rejects depth > 8 for dst_b == 1");
        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 16, src_buf, 16,
                                               2, 2, 8, 1, 20, 12, 0, NULL) < 0,
              "87-09 R33c pack_plane rejects depth > 16 for dst_b == 2");
        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 16, src_buf, 16,
                                               2, 2, 8, 1, 16, 12, 0, NULL) == 0,
              "87-10 R33d pack_plane still accepts valid depth=16 prec=12 dst_b=2");
    }

    free(src);
    printf("T87 summary: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
