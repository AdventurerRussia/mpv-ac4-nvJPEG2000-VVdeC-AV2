/*
 * T23: nvJPEG2000 system-memory sample packing.
 *
 * This test exercises the production packing helpers directly.  Every SIMD
 * mode is compared with an independent scalar reference over deliberately
 * awkward widths, non-tight source pitches, padded destination strides,
 * bit-depth masks, container alignment shifts, and XYZ12LE interleaving.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libavutil/cpu.h"
#include "libavcodec/nvjpeg2k_pack.h"

#define PAD_BYTE 0xA5

static uint32_t test_mask(int prec)
{
    return prec >= 16 ? 0xFFFFu : ((1u << prec) - 1u);
}

static uint16_t reference_sample(uint16_t value, int depth, int prec)
{
    int shift = depth - prec;
    uint32_t v = value & test_mask(prec);

    if (shift > 0)
        v <<= shift;
    else if (shift < 0)
        v >>= -shift;
    return (uint16_t)v;
}

static void reference_plane(uint8_t *dst, int dst_stride, const void *src,
                            size_t src_pitch, int bpp, int dst_b,
                            uint32_t width, uint32_t height, int depth, int prec)
{
    for (uint32_t y = 0; y < height; y++) {
        uint8_t *d = dst + (size_t)y * dst_stride;
        const uint8_t *s = (const uint8_t *)src + (size_t)y * src_pitch;
        for (uint32_t x = 0; x < width; x++) {
            uint16_t value = bpp == 1 ? s[x] : ((const uint16_t *)s)[x];
            uint16_t packed = reference_sample(value, depth, prec);
            if (dst_b == 1)
                d[x] = (uint8_t)packed;
            else
                ((uint16_t *)d)[x] = packed;
        }
    }
}

static void reference_xyz(uint8_t *dst, int dst_stride,
                          const uint16_t *r, size_t r_pitch,
                          const uint16_t *g, size_t g_pitch,
                          const uint16_t *b, size_t b_pitch,
                          uint32_t width, uint32_t height)
{
    for (uint32_t y = 0; y < height; y++) {
        uint16_t *d = (uint16_t *)(dst + (size_t)y * dst_stride);
        const uint16_t *ry = (const uint16_t *)((const uint8_t *)r +
                                                (size_t)y * r_pitch);
        const uint16_t *gy = (const uint16_t *)((const uint8_t *)g +
                                                (size_t)y * g_pitch);
        const uint16_t *by = (const uint16_t *)((const uint8_t *)b +
                                                (size_t)y * b_pitch);
        for (uint32_t x = 0; x < width; x++) {
            d[3 * x + 0] = (uint16_t)((ry[x] & 0x0FFF) << 4);
            d[3 * x + 1] = (uint16_t)((gy[x] & 0x0FFF) << 4);
            d[3 * x + 2] = (uint16_t)((by[x] & 0x0FFF) << 4);
        }
    }
}

static void reference_ya(uint8_t *dst, int dst_stride,
                         const void *src_y, size_t pitch_y,
                         const void *src_a, size_t pitch_a,
                         int bpp, uint32_t width, uint32_t height,
                         int depth, int prec)
{
    const int dst_b = depth > 8 ? 2 : 1;
    for (uint32_t y = 0; y < height; y++) {
        const uint8_t *sy = (const uint8_t *)src_y + (size_t)y * pitch_y;
        const uint8_t *sa = (const uint8_t *)src_a + (size_t)y * pitch_a;
        uint8_t *d = dst + (size_t)y * dst_stride;
        for (uint32_t x = 0; x < width; x++) {
            uint16_t yv, av;
            if (bpp == 1) {
                yv = sy[x];
                av = sa[x];
            } else {
                memcpy(&yv, sy + (size_t)x * 2, sizeof(yv));
                memcpy(&av, sa + (size_t)x * 2, sizeof(av));
            }
            yv = reference_sample(yv, depth, prec);
            av = reference_sample(av, depth, prec);
            size_t offset = (size_t)x * 2u * dst_b;
            d[offset] = (uint8_t)yv;
            if (dst_b == 2)
                d[offset + 1] = (uint8_t)(yv >> 8);
            d[offset + dst_b] = (uint8_t)av;
            if (dst_b == 2)
                d[offset + dst_b + 1] = (uint8_t)(av >> 8);
        }
    }
}

static void fill_bytes(uint8_t *data, size_t size, uint32_t seed)
{
    uint32_t state = seed;
    for (size_t i = 0; i < size; i++) {
        state = state * 1664525u + 1013904223u;
        data[i] = (uint8_t)(state >> 24);
    }
}

static void check_padding(const uint8_t *data, int stride, size_t active,
                          uint32_t height)
{
    assert(active <= (size_t)stride);
    for (uint32_t y = 0; y < height; y++) {
        const uint8_t *row = data + (size_t)y * stride;
        for (size_t x = active; x < (size_t)stride; x++)
            assert(row[x] == PAD_BYTE);
    }
}

static void test_plane_mode(int mode_flags, const char *mode_name)
{
    static const uint32_t widths[] = {
        1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33
    };
    static const struct {
        int bpp;
        int dst_b;
        int depth;
        int prec;
    } cases[] = {
        { 1, 1, 8, 5 },
        { 1, 1, 8, 7 },
        { 2, 2, 10, 9 },
        { 2, 2, 12, 10 },
        { 2, 2, 16, 12 },
        { 2, 2, 16, 16 },
    };
    const uint32_t height = 3;

    for (unsigned ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        for (unsigned wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
            const uint32_t width = widths[wi];
            const int bpp = cases[ci].bpp;
            const int dst_b = cases[ci].dst_b;
            const int src_stride = (int)width * bpp + 7;
            const int dst_stride = (int)width * dst_b + 13;
            const size_t src_size = (size_t)src_stride * height;
            const size_t dst_size = (size_t)dst_stride * height;
            uint8_t *src = malloc(src_size);
            uint8_t *got = malloc(dst_size);
            uint8_t *want = malloc(dst_size);

            assert(src && got && want);
            fill_bytes(src, src_size, 0x23000000u + ci * 1000u + width);
            memset(got, PAD_BYTE, dst_size);
            memset(want, PAD_BYTE, dst_size);
            reference_plane(want, dst_stride, src, src_stride, bpp, dst_b,
                            width, height, cases[ci].depth, cases[ci].prec);
            assert(nvjpeg2k_pack_plane_data(
                       got, dst_stride, src, src_stride, bpp, dst_b, width,
                       height, cases[ci].depth, cases[ci].prec, mode_flags) == 0);
            if (memcmp(got, want, dst_size)) {
                fprintf(stderr, "plane mismatch: mode=%s case=%u width=%u\\n",
                        mode_name, ci, width);
                for (size_t i = 0; i < dst_size; i++) {
                    if (got[i] != want[i]) {
                        fprintf(stderr, "  byte=%zu got=%02x want=%02x\\n",
                                i, got[i], want[i]);
                        break;
                    }
                }
                abort();
            }
            check_padding(got, dst_stride, (size_t)width * dst_b, height);

            free(want);
            free(got);
            free(src);
        }
    }
    printf("  [PASS] plane packing (%s)\n", mode_name);
}

static void test_xyz_mode(int mode_flags, const char *mode_name)
{
    static const uint32_t widths[] = { 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17 };
    const uint32_t height = 3;

    for (unsigned wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
        const uint32_t width = widths[wi];
        const int src_stride = (int)width * 2 + 9;
        const int dst_stride = (int)width * 6 + 15;
        const size_t src_size = (size_t)src_stride * height;
        const size_t dst_size = (size_t)dst_stride * height;
        uint8_t *r = malloc(src_size);
        uint8_t *g = malloc(src_size);
        uint8_t *b = malloc(src_size);
        uint8_t *got = malloc(dst_size);
        uint8_t *want = malloc(dst_size);

        assert(r && g && b && got && want);
        fill_bytes(r, src_size, 0x52000000u + width);
        fill_bytes(g, src_size, 0x53000000u + width);
        fill_bytes(b, src_size, 0x54000000u + width);
        memset(got, PAD_BYTE, dst_size);
        memset(want, PAD_BYTE, dst_size);
        reference_xyz(want, dst_stride, (const uint16_t *)r, src_stride,
                      (const uint16_t *)g, src_stride, (const uint16_t *)b,
                      src_stride, width, height);
        assert(nvjpeg2k_pack_xyz12le(
                   got, dst_stride, r, src_stride, g, src_stride, b, src_stride,
                   width, height, mode_flags) == 0);
        if (memcmp(got, want, dst_size)) {
            fprintf(stderr, "XYZ mismatch: mode=%s width=%u\\n",
                    mode_name, width);
            for (size_t i = 0; i < dst_size; i++) {
                if (got[i] != want[i]) {
                    fprintf(stderr, "  byte=%zu got=%02x want=%02x\\n",
                            i, got[i], want[i]);
                    break;
                }
            }
            abort();
        }
        check_padding(got, dst_stride, (size_t)width * 6, height);

        free(want);
        free(got);
        free(b);
        free(g);
        free(r);
    }
    printf("  [PASS] XYZ12LE packing (%s)\n", mode_name);
}

static void test_ya_packing(void)
{
    static const uint32_t widths[] = { 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33 };
    static const struct { int bpp, depth, prec; } cases[] = {
        { 1, 8, 7 }, { 1, 8, 8 },
        { 2, 16, 9 }, { 2, 16, 12 }, { 2, 16, 16 },
    };
    const uint32_t height = 3;

    for (unsigned ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        for (unsigned wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
            const uint32_t width = widths[wi];
            const int bpp = cases[ci].bpp;
            const int dst_b = cases[ci].depth > 8 ? 2 : 1;
            const int src_pitch = (int)width * bpp + 7;
            const int dst_pitch = (int)width * 2 * dst_b + 13;
            size_t src_size = (size_t)src_pitch * height;
            size_t dst_size = (size_t)dst_pitch * height;
            uint8_t *src_y = malloc(src_size);
            uint8_t *src_a = malloc(src_size);
            uint8_t *got = malloc(dst_size);
            uint8_t *want = malloc(dst_size);

            assert(src_y && src_a && got && want);
            fill_bytes(src_y, src_size, 0x61000000u + ci * 1000u + width);
            fill_bytes(src_a, src_size, 0x62000000u + ci * 1000u + width);
            memset(got, PAD_BYTE, dst_size);
            memset(want, PAD_BYTE, dst_size);
            reference_ya(want, dst_pitch, src_y, src_pitch, src_a, src_pitch,
                         bpp, width, height, cases[ci].depth, cases[ci].prec);
            assert(nvjpeg2k_pack_ya_data(got, dst_pitch, src_y, src_pitch,
                                         src_a, src_pitch, bpp, width, height,
                                         cases[ci].depth, cases[ci].prec, 0) == 0);
            assert(memcmp(got, want, dst_size) == 0);
            check_padding(got, dst_pitch, (size_t)width * 2 * dst_b, height);

            free(want);
            free(got);
            free(src_a);
            free(src_y);
        }
    }
    puts("  [PASS] packed YA interleave, alignment, odd widths, and row padding");
}

int main(void)
{
    const int host_flags = av_get_cpu_flags();
    int tested = 1;

    printf("=== T23 SIMD sample-packing correctness test ===\n");
    printf("Detected CPU flags: 0x%x\n", host_flags);

    test_ya_packing();
    test_plane_mode(0, "scalar");
    test_xyz_mode(0, "scalar");

#if defined(__x86_64__) || defined(__i386__)
    if (host_flags & AV_CPU_FLAG_SSE2) {
        assert(nvjpeg2k_pack_simd_mode(AV_CPU_FLAG_SSE2) == 1);
        test_plane_mode(AV_CPU_FLAG_SSE2, "SSE2");
        test_xyz_mode(AV_CPU_FLAG_SSE2, "SSE2");
        tested++;
    } else {
        printf("  [SKIP] SSE2 unavailable at runtime\n");
    }
    if (host_flags & AV_CPU_FLAG_AVX2) {
        assert(nvjpeg2k_pack_simd_mode(AV_CPU_FLAG_AVX2) == 2);
        test_plane_mode(AV_CPU_FLAG_AVX2, "AVX2");
        test_xyz_mode(AV_CPU_FLAG_AVX2, "AVX2");
        tested++;
    } else {
        printf("  [SKIP] AVX2 unavailable at runtime\n");
    }
    if (host_flags & AV_CPU_FLAG_AVX512) {
        assert(nvjpeg2k_pack_simd_mode(AV_CPU_FLAG_AVX512) == 3);
        test_plane_mode(AV_CPU_FLAG_AVX512, "AVX512");
        test_xyz_mode(AV_CPU_FLAG_AVX512, "AVX512 (XYZ uses AVX2-compatible path)");
        tested++;
    } else {
        printf("  [SKIP] AVX512 unavailable at runtime\n");
    }
#endif

    printf("\n=== Summary: scalar plus %d SIMD mode(s) passed, 0 failed ===\n",
           tested - 1);
    return 0;
}
