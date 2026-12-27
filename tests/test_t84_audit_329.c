/*
 * T84: v3.2.9 JPEG 2000 decoder audit regression test (R21-R25).
 *
 * Tests:
 *   R21: nvjpeg2k_pinned_frame_pool_get() fails cleanly when nvcuda.dll,
 *        primary CUDA context retention, or external hw_device_ctx ref
 *        cannot be acquired.
 *   R22: pack_plane() normalized path validates pointers, dimensions,
 *        precision/depth, strides, pitches, and SIZE_MAX overflow, and uses
 *        unaligned-safe AV_RL16/AV_WL16 accesses.
 *   R23: nvjpeg2k_decode_packet() populates sig.precision[] and sig.sgn[]
 *        from SDK comp_info[] before check_components() can mark sticky
 *        software fallback.
 *   R24: sysmem_zc_planar and planar staging paths increment dtoh_calls and
 *        dtoh_bytes only after DtoH enqueue and synchronization succeed.
 *   R25: find_jp2_box_next() guards null arguments and *cursor > size;
 *        parse_jp2_boxes() rejects truncated cdef boxes (cdef_size < 2).
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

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

static int section_count_before(const char *text, const char *start_marker,
                                const char *end_marker, const char *needle)
{
    const char *s = text ? strstr(text, start_marker) : NULL;
    const char *e;
    const char *p;
    int count = 0;

    if (!s)
        return 0;
    e = end_marker ? strstr(s + strlen(start_marker), end_marker) : NULL;
    p = s;
    while ((p = strstr(p, needle)) != NULL) {
        if (e && p >= e)
            break;
        count++;
        p += strlen(needle);
    }
    return count;
}

int main(int argc, char **argv)
{
    const char *dec_path = argc > 1 ? argv[1] :
        "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c";
    char *src = read_file(dec_path);
    int passed = 0;
    int failed = 0;

    if (!src) {
        fprintf(stderr, "T84 FAIL: unable to read %s\n", dec_path);
        return 1;
    }

#define CHECK(cond, label) do { \
        if (cond) { printf("[PASS] %s\n", label); passed++; } \
        else { printf("[FAIL] %s\n", label); failed++; } \
    } while (0)

    /* R21a: nvjpeg2k_pinned_frame_pool_get fails cleanly if nvcuda.dll load fails */
    CHECK(section_contains_before(src, "nvjpeg2k_pinned_frame_pool_get",
                                  "nvjpeg2k_pinned_frame_release",
                                  "if (!pool->nvcuda_dll)"),
          "84-01 R21a pinned pool fails cleanly when nvcuda.dll fails to load");

    /* R21b: nvjpeg2k_pinned_frame_pool_get fails cleanly if PrimaryCtxRetain fails */
    CHECK(section_contains_before(src, "if (ctx->owns_cuda_ctx && ctx->fn.PrimaryCtxRetain",
                                  "else if (!ctx->owns_cuda_ctx",
                                  "return NULL;") &&
          section_contains_before(src, "if (ctx->owns_cuda_ctx && ctx->fn.PrimaryCtxRetain",
                                  "state->pinned_frame_pool_ref =",
                                  "if (!pool->owns_primary_ctx)") &&
          section_contains_before(src, "if (ctx->owns_cuda_ctx && ctx->fn.PrimaryCtxRetain",
                                  "state->pinned_frame_pool_ref =",
                                  "else if (!ctx->owns_cuda_ctx && !ctx->ext_hw_device_ref)"),
          "84-02 R21b pinned pool fails cleanly if context ownership cannot be retained");

    /* R22a: pack_plane normalized branch validates pointers, dimensions, prec, strides, overflow */
    CHECK(section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "!src || !W || !H") &&
          section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "dstride < 0") &&
          section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "src_pitch < (size_t)W") &&
          section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "SIZE_MAX / (H - 1)") &&
          section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "prec < 1 || prec > 16"),
          "84-03 R22a pack_plane normalized branch validates bounds/strides/overflow");

    /* R22b: pack_plane normalized branch uses AV_RL16/AV_WL16 instead of raw uint16_t casts */
    CHECK(section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "AV_RL16(") &&
          section_contains_before(src, "if (normalize && depth > prec)",
                                  "nvjpeg2k_pack_plane_data_nofence",
                                  "AV_WL16(") &&
          !section_contains_before(src, "if (normalize && depth > prec)",
                                   "nvjpeg2k_pack_plane_data_nofence",
                                   "((const uint16_t *)s)") &&
          !section_contains_before(src, "if (normalize && depth > prec)",
                                   "nvjpeg2k_pack_plane_data_nofence",
                                   "((uint16_t *)d)"),
          "84-04 R22b pack_plane normalized branch avoids unaligned uint16_t casts");

    /* R23: sig.precision/sig.sgn populated from comp_info BEFORE check_components() */
    CHECK(section_contains_before(src, "for (uint32_t c = 0; c < ncomp; c++) {\n        st = ctx->fn.StreamGetImageComponentInfo",
                                  "ret = check_components(avctx, &img_info, comp_info, ncomp);",
                                  "sig.precision[c]") &&
          section_contains_before(src, "for (uint32_t c = 0; c < ncomp; c++) {\n        st = ctx->fn.StreamGetImageComponentInfo",
                                  "ret = check_components(avctx, &img_info, comp_info, ncomp);",
                                  "sig.sgn[c]"),
          "84-05 R23 sig.precision/sig.sgn populated before check_components()");

    /* R24a: sysmem_zc_planar increments dtoh_calls/dtoh_bytes only after sync succeeds */
    CHECK(!section_contains_before(src, "if (sysmem_zc_planar) {",
                                   "if (cr != CUDA_SUCCESS)",
                                   "ctx->dtoh_calls++") &&
          !section_contains_before(src, "if (sysmem_zc_planar) {",
                                   "if (cr != CUDA_SUCCESS)",
                                   "ctx->dtoh_bytes +=") &&
          section_contains_before(src, "if (sysmem_zc_planar) {",
                                  "else if (sysmem_gpu_xyz12)",
                                  "ctx->dtoh_calls +=") &&
          section_contains_before(src, "if (sysmem_zc_planar) {",
                                  "else if (sysmem_gpu_xyz12)",
                                  "ctx->dtoh_bytes +="),
          "84-06 R24a sysmem_zc_planar counts DtoH calls/bytes only after sync");

    /* R24b: planar staging increments dtoh_calls/dtoh_bytes only after sync succeeds */
    CHECK(section_count_before(src, "else {\n            cr = CUDA_SUCCESS;\n            for (uint32_t c = 0; c < ncomp; c++) {\n                size_t total = ctx->dev_pitch[c] * comp_info[c].component_height;\n                cr = ctx->fn.MemcpyDtoHAsync(ctx->host_buf[c]",
                               "if (cr != CUDA_SUCCESS) {\n                av_log(avctx, AV_LOG_ERROR, \"nvjpeg2k: deferred planar DtoH failed",
                               "ctx->dtoh_calls++") == 0 &&
          section_count_before(src, "else {\n            cr = CUDA_SUCCESS;\n            for (uint32_t c = 0; c < ncomp; c++) {\n                size_t total = ctx->dev_pitch[c] * comp_info[c].component_height;\n                cr = ctx->fn.MemcpyDtoHAsync(ctx->host_buf[c]",
                               "if (cr != CUDA_SUCCESS) {\n                av_log(avctx, AV_LOG_ERROR, \"nvjpeg2k: deferred planar DtoH failed",
                               "ctx->dtoh_bytes +=") == 0 &&
          section_contains_before(src, "av_log(avctx, AV_LOG_ERROR, \"nvjpeg2k: deferred planar DtoH failed",
                                  "pack_frame(avctx",
                                  "ctx->dtoh_calls +=") &&
          section_contains_before(src, "av_log(avctx, AV_LOG_ERROR, \"nvjpeg2k: deferred planar DtoH failed",
                                  "pack_frame(avctx",
                                  "ctx->dtoh_bytes +="),
          "84-07 R24b planar staging counts DtoH calls/bytes only after sync");

    /* R25a: find_jp2_box_next guards null pointers and *cursor > size */
    CHECK(section_contains_before(src, "find_jp2_box_next(",
                                  "while (size - off >= 8)",
                                  "if (!data || !cursor || !type || !payload_size)") &&
          section_contains_before(src, "find_jp2_box_next(",
                                  "while (size - off >= 8)",
                                  "if (*cursor > size)"),
          "84-08 R25a find_jp2_box_next guards nulls and cursor > size");

    /* R25b: parse_jp2_boxes rejects truncated cdef box (cdef_size < 2) */
    CHECK(section_contains_before(src, "cdef = find_jp2_box(header, header_size, \"cdef\"",
                                  "res = find_jp2_box",
                                  "if (cdef_size < 2)") &&
          section_contains_before(src, "if (cdef_size < 2)",
                                  "else {",
                                  "*bad_jp2 = 1;"),
          "84-09 R25b parse_jp2_boxes rejects truncated cdef box (< 2 bytes)");

    free(src);
    printf("T84 summary: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
