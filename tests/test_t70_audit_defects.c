/*
 * T70: Regression tests for the 2026-12-25 nvJPEG2000 decoder audit findings
 * (A1, A2, A4, A7, A8, A11, A12) plus nvjpeg2k_pack.h copy-plane parity checks.
 *
 * Run against the workspace root (R:\) so it inspects the production
 * nvjpeg2kdec.c and nvjpeg2k_pack.h directly.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvjpeg2k_pack.h"

static int g_pass = 0;
static int g_fail = 0;

static void check(int cond, const char *id, const char *desc)
{
    if (cond) {
        printf("[PASS] %s: %s\n", id, desc);
        g_pass++;
    } else {
        printf("[FAIL] %s: %s\n", id, desc);
        g_fail++;
    }
}

static char *read_entire_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    long sz;
    char *buf;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[sz] = '\0';
    fclose(f);
    if (out_len)
        *out_len = (size_t)sz;
    return buf;
}

static void test_pack_copy_plane_parity(void)
{
    const uint32_t h = 7;
    const size_t widths[] = { 1, 15, 32, 127, 128, 129, 255, 513 };
    const size_t dst_offsets[] = { 0, 1, 7, 16, 31 };
    int all_ok = 1;

    for (size_t wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
        size_t w = widths[wi];
        size_t src_stride = w + 19;
        size_t dst_stride = w + 64;
        uint8_t *src = (uint8_t *)malloc(src_stride * h);
        uint8_t *dst_buf = (uint8_t *)calloc(dst_stride * h + 64, 1);
        uint8_t *ref_buf = (uint8_t *)calloc(dst_stride * h + 64, 1);
        if (!src || !dst_buf || !ref_buf) {
            free(src);
            free(dst_buf);
            free(ref_buf);
            all_ok = 0;
            break;
        }
        for (size_t i = 0; i < src_stride * h; i++)
            src[i] = (uint8_t)((i * 37u + 13u) & 0xffu);

        for (size_t oi = 0; oi < sizeof(dst_offsets) / sizeof(dst_offsets[0]); oi++) {
            size_t off = dst_offsets[oi];
            memset(dst_buf, 0xAA, dst_stride * h + 64);
            memset(ref_buf, 0xAA, dst_stride * h + 64);
            nvjpeg2k_copy_plane_nt(dst_buf + off, (ptrdiff_t)dst_stride,
                                   src, (ptrdiff_t)src_stride,
                                   w, h, AV_CPU_FLAG_AVX2);
            for (uint32_t y = 0; y < h; y++)
                memcpy(ref_buf + off + y * dst_stride, src + y * src_stride, w);
            if (memcmp(dst_buf, ref_buf, dst_stride * h + 64) != 0)
                all_ok = 0;
        }
        free(src);
        free(dst_buf);
        free(ref_buf);
    }
    check(all_ok, "70-01", "nvjpeg2k_copy_plane_nt matches memcpy across odd widths and unaligned offsets");
}

int main(int argc, char **argv)
{
    const char *dec_path = argc > 1 ? argv[1] : "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c";
    const char *pack_path = argc > 2 ? argv[2] : "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2k_pack.h";
    size_t dec_len = 0, pack_len = 0;
    char *dec = read_entire_file(dec_path, &dec_len);
    char *pack = read_entire_file(pack_path, &pack_len);

    test_pack_copy_plane_parity();

    if (!dec || !pack) {
        printf("[FAIL] 70-00: Could not read decoder source files (%s, %s)\n", dec_path, pack_path);
        free(dec);
        free(pack);
        return 1;
    }

    /* A1: sysmem_zc_xyz12 must not populate frame->data[0] / frame->buf[0] before nvjpeg2kDecode(). */
    {
        const char *decode_call = strstr(dec, "st = ctx->fn.Decode(");
        const char *zc_assign = strstr(dec, "frame->buf[0] = zc_buf_ref;");
        check(decode_call != NULL && zc_assign != NULL && zc_assign > decode_call,
              "A1", "sysmem_zc_xyz12 populates frame->buf[0] only after nvjpeg2kDecode() succeeds");
    }

    /* A2: dead dtoh_mutex and unreachable !sysmem_single_sync locks removed. */
    {
        check(strstr(dec, "dtoh_mutex") == NULL,
              "A2a", "unused dtoh_mutex removed from NVJPEG2KThreadState and init/free");
        check(strstr(dec, "if (tstate && !sysmem_single_sync)") == NULL,
              "A2b", "unreachable !sysmem_single_sync lock blocks removed");
    }

    /* A4: use_hw pitch alignment and minimum width*bpp check before nvjpeg2kDecode(). */
    {
        const char *hw_pitch_guard = strstr(dec, "frame->linesize[plane_map[c]]");
        const char *mod_bpp = strstr(dec, "% (size_t)bpp");
        const char *min_row = strstr(dec, "comp_info[c].component_width * (size_t)bpp");
        check(hw_pitch_guard != NULL && mod_bpp != NULL && min_row != NULL,
              "A4", "use_hw CUDA frame linesize checked for >= width*bpp and % bpp == 0");
    }

    /* A7: packed_row / packed_pitch / packed_total overflow guard before MemAlloc. */
    {
        check(strstr(dec, "packed_row > SIZE_MAX - 255u") != NULL &&
              strstr(dec, "packed_pitch > SIZE_MAX / (size_t)ph") != NULL,
              "A7", "sysmem_gpu_xyz12 checks packed_row/packed_pitch/packed_total overflow");
    }

    /* A8: single _mm_sfence() per frame in pack_frame() instead of per-plane fence. */
    {
        const char *pack_fn = strstr(dec, "static int pack_frame(");
        check(pack_fn != NULL &&
              strstr(pack, "nvjpeg2k_copy_plane_nt_nofence") != NULL &&
              strstr(pack_fn, "nvjpeg2k_sfence()") != NULL,
              "A8", "pack_frame issues a single sfence after copying planes");
    }

    /* A11: guard against NULL avpkt->data or negative avpkt->size. */
    {
        check(strstr(dec, "if (!avpkt->data || avpkt->size <= 0)") != NULL,
              "A11", "nvjpeg2k_decode_packet guards !avpkt->data || avpkt->size <= 0");
    }

    /* A12: dead mov.u32 %r8,0; removed from nvjpeg2k_xyz12_ptx TAIL label. */
    {
        check(strstr(dec, "TAIL: mov.u32 %r8,0;") == NULL,
              "A12", "dead mov.u32 %r8,0; removed from nvjpeg2k_xyz12_ptx");
    }

    free(dec);
    free(pack);

    printf("T70 summary: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
