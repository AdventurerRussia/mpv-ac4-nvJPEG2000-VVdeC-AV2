/*
 * T83: v3.2.8 JPEG 2000 decoder audit regression test (R15-R20).
 *
 * Tests:
 *   R15: cuModuleUnload() failures checked, logged, propagated in close_ret,
 *        retain_cuda_dlls set, and module/kernel pointers cleared.
 *   R16: Pinned frame pool compacts failed slots on free failure instead of
 *        dropping pointers; !cleanup_cuda checks all remaining owned buffers
 *        for retain_cuda_dlls.
 *   R17: StreamGetComponentNLTInfo NVJPEG2K_NLT_TYPE3 fallback sets sig.has_nlt3
 *        and sig.nlt_type_mask so non-NLT3 streams do not falsely match.
 *   R18: sysmem_zc_planar_frames incremented only after DtoH + sync succeed;
 *        done: sticky-fallback cleanup preserves the first cleanup error.
 *   R19: NVJPEG2KPinnedFramePool retains external hw_device_ctx via AVBufferRef
 *        so outlived pinned frames do not free after external context teardown.
 *   R20: nvjpeg2k_pack.h validates bounds/strides/precision/pointers in
 *        nvjpeg2k_pack_plane_data_nofence() and nvjpeg2k_pack_xyz12le().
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

static int contains(const char *text, const char *needle)
{
    return text && needle && strstr(text, needle) != NULL;
}

static const char *find_section(const char *text, const char *start_marker)
{
    return text ? strstr(text, start_marker) : NULL;
}

static int section_contains_before(const char *text, const char *start_marker,
                                   const char *end_marker, const char *needle)
{
    const char *s = find_section(text, start_marker);
    const char *e;
    size_t len;
    if (!s)
        return 0;
    e = end_marker ? strstr(s + strlen(start_marker), end_marker) : NULL;
    if (!e)
        return strstr(s, needle) != NULL;
    len = (size_t)(e - s);
    {
        const char *hit = strstr(s, needle);
        return hit != NULL && (size_t)(hit - s) < len;
    }
}

int main(int argc, char **argv)
{
    const char *dec_path = argc > 1 ? argv[1] :
        "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c";
    char *src = read_file(dec_path);
    int passed = 0;
    int failed = 0;

    if (!src) {
        fprintf(stderr, "T83 FAIL: unable to read %s\n", dec_path);
        return 1;
    }

#define CHECK(cond, label) do { \
        if (cond) { printf("[PASS] %s\n", label); passed++; } \
        else { printf("[FAIL] %s\n", label); failed++; } \
    } while (0)

    /* R15: cuModuleUnload checked, close_ret & retain_cuda_dlls set, pointers cleared */
    CHECK(section_contains_before(src, "if (ctx->pack_module && ctx->fn.ModuleUnload)",
                                  "if (ctx->sync_event && ctx->fn.EventDestroy)",
                                  "!= CUDA_SUCCESS") &&
          section_contains_before(src, "if (ctx->pack_module && ctx->fn.ModuleUnload)",
                                  "if (ctx->sync_event && ctx->fn.EventDestroy)",
                                  "retain_cuda_dlls = 1") &&
          section_contains_before(src, "if (ctx->pack_module && ctx->fn.ModuleUnload)",
                                  "if (ctx->sync_event && ctx->fn.EventDestroy)",
                                  "ctx->pack_module = NULL;") &&
          section_contains_before(src, "if (ctx->pack_module && ctx->fn.ModuleUnload)",
                                  "if (ctx->sync_event && ctx->fn.EventDestroy)",
                                  "ctx->shift_kernel = NULL;") &&
          section_contains_before(src, "if (ctx->pack_module && ctx->fn.ModuleUnload)",
                                  "if (ctx->sync_event && ctx->fn.EventDestroy)",
                                  "ctx->xyz12_pack_module = NULL;") &&
          section_contains_before(src, "if (ctx->pack_module && ctx->fn.ModuleUnload)",
                                  "if (ctx->sync_event && ctx->fn.EventDestroy)",
                                  "ctx->ya_pack_module = NULL;"),
          "83-01 R15 cuModuleUnload checked, sets retain_cuda_dlls, clears pointers");

    /* R16a: pinned frame pool compacts failed slots instead of zeroing count */
    CHECK(section_contains_before(src, "nvjpeg2k_pinned_frame_pool_free",
                                  "nvjpeg2k_pinned_frame_pool_get",
                                  "pool->slots[out]") &&
          section_contains_before(src, "if (tstate && tstate->pinned_frame_pool_ref)",
                                  "/* Do not destroy asynchronous CUDA state",
                                  "pool->slots[out]"),
          "83-02 R16a pinned frame pool compacts unfreed slots on free failure");

    /* R16b: !cleanup_cuda retain_cuda_dlls covers host_buf, sysmem_packed, caches */
    CHECK(section_contains_before(src, "retain_cuda_dlls = ctx->handle ||",
                                  "if (retain_cuda_dlls)",
                                  "ctx->host_buf[i]") &&
          section_contains_before(src, "retain_cuda_dlls = ctx->handle ||",
                                  "if (retain_cuda_dlls)",
                                  "ctx->sysmem_packed_dev") &&
          section_contains_before(src, "retain_cuda_dlls = ctx->handle ||",
                                  "if (retain_cuda_dlls)",
                                  "ctx->sysmem_packed_host") &&
          section_contains_before(src, "retain_cuda_dlls = ctx->handle ||",
                                  "if (retain_cuda_dlls)",
                                  "ctx->dev_cache_count") &&
          section_contains_before(src, "retain_cuda_dlls = ctx->handle ||",
                                  "if (retain_cuda_dlls)",
                                  "ctx->pinned_cache_count"),
          "83-03 R16b !cleanup_cuda retain_cuda_dlls covers all owned buffers/caches");

    /* R17: SDK NLT type 3 fallback updates sig.has_nlt3 and sig.nlt_type_mask */
    CHECK(section_contains_before(src, "nlt_info.type == NVJPEG2K_NLT_TYPE3",
                                  "goto done;",
                                  "sig.has_nlt3 = 1;") &&
          section_contains_before(src, "nlt_info.type == NVJPEG2K_NLT_TYPE3",
                                  "goto done;",
                                  "sig.nlt_type_mask"),
          "83-04 R17 StreamGetComponentNLTInfo NLT type 3 updates sticky signature");

    /* R18a: sysmem_zc_planar_frames incremented after DtoH + sync succeed */
    CHECK(!section_contains_before(src, "if (!use_hw && !sysmem_zc_xyz12 && sysmem_zc_planar)",
                                   "if (!use_hw && !sysmem_zc_xyz12 && !sysmem_zc_planar)",
                                   "ctx->sysmem_zc_planar_frames++") &&
          section_contains_before(src, "if (sysmem_zc_planar)",
                                  "else if (sysmem_gpu_xyz12)",
                                  "ctx->sysmem_zc_planar_frames++"),
          "83-05 R18a sysmem_zc_planar_frames incremented only after DtoH+sync");

    /* R18b: done: sticky cleanup preserves first error */
    CHECK(!section_contains_before(src, "if (fallback && sticky && sig.valid)",
                                   "if (ret < 0 && !fallback)",
                                   "ret = cleanup_ret;") &&
          section_contains_before(src, "if (fallback && sticky && sig.valid)",
                                  "if (ret < 0 && !fallback)",
                                  "ret = ret < 0 ? ret : cleanup_ret;"),
          "83-06 R18b done: sticky cleanup preserves first cleanup error");

    /* R19: external hw_device_ctx retained by NVJPEG2KPinnedFramePool */
    CHECK(contains(src, "AVBufferRef      *hw_device_ref;") &&
          section_contains_before(src, "nvjpeg2k_pinned_frame_pool_get",
                                  "nvjpeg2k_pinned_frame_release",
                                  "pool->hw_device_ref = av_buffer_ref(") &&
          section_contains_before(src, "nvjpeg2k_pinned_frame_pool_free",
                                  "nvjpeg2k_pinned_frame_pool_get",
                                  "av_buffer_unref(&pool->hw_device_ref);"),
          "83-07 R19 pinned frame pool retains external hw_device_ctx ref");

    /* R20: behavioral validation of nvjpeg2k_pack.h bounds/stride/prec guards */
    {
        uint8_t src_buf[128];
        uint8_t dst_buf[128];
        memset(src_buf, 0x55, sizeof(src_buf));
        memset(dst_buf, 0xAA, sizeof(dst_buf));

        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 4, src_buf, 8,
                                               1, 1, 8, 1, 8, 8, 0, NULL) < 0,
              "83-08 R20a pack_plane rejects dst_stride < width*dst_b");
        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 8, src_buf, 4,
                                               1, 1, 8, 1, 8, 8, 0, NULL) < 0,
              "83-09 R20b pack_plane rejects src_pitch < width*bpp");
        CHECK(nvjpeg2k_pack_plane_data_nofence(dst_buf, 8, src_buf, 8,
                                               1, 1, 8, 1, 8, 17, 0, NULL) < 0,
              "83-10 R20c pack_plane rejects prec > 16");
        CHECK(nvjpeg2k_pack_xyz12le(dst_buf, 12,
                                    src_buf, 16, src_buf, 16, src_buf, 16,
                                    4, 1, 0) < 0,
              "83-11 R20d pack_xyz12le rejects dst_stride < width*6");
        CHECK(nvjpeg2k_pack_xyz12le(dst_buf, 24,
                                    src_buf, 4, src_buf, 16, src_buf, 16,
                                    4, 1, 0) < 0,
              "83-12 R20e pack_xyz12le rejects src pitch < width*2");
    }

    free(src);
    printf("T83 summary: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
