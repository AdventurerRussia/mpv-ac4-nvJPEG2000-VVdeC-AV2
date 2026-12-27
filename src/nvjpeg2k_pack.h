/*
 * Internal sample packing helpers for the nvJPEG2000 decoder.
 *
 * The decoder receives one tightly packed component per CUDA buffer.  The
 * helpers below convert that representation to an FFmpeg plane, preserving
 * the existing masking and container-alignment rules while using runtime
 * CPU dispatch for the common system-memory fallback path.
 */

#ifndef AVCODEC_NVJPEG2K_PACK_H
#define AVCODEC_NVJPEG2K_PACK_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "libavutil/cpu.h"

#if defined(__x86_64__) || defined(__i386__)
#include <emmintrin.h>
#include <immintrin.h>
#define NVJPEG2K_PACK_X86_SIMD 1
#if defined(__GNUC__) || defined(__clang__)
#define NVJPEG2K_PACK_TARGET_SSE2 __attribute__((target("sse2")))
#define NVJPEG2K_PACK_TARGET_AVX2 __attribute__((target("avx2")))
#define NVJPEG2K_PACK_TARGET_AVX512 __attribute__((target("avx512f,avx512bw,avx512vl")))
#else
#define NVJPEG2K_PACK_TARGET_SSE2
#define NVJPEG2K_PACK_TARGET_AVX2
#define NVJPEG2K_PACK_TARGET_AVX512
#endif
#endif

static inline uint32_t nvjpeg2k_pack_mask(int prec)
{
    if (prec <= 0)
        return 0;
    return prec >= 16 ? 0xFFFFu : ((1u << prec) - 1u);
}

static inline uint16_t nvjpeg2k_pack_shift_sample(uint16_t value,
                                                  uint32_t mask, int shift)
{
    uint32_t v = value & mask;

    if (shift > 0)
        v <<= shift;
    else if (shift < 0)
        v >>= -shift;
    return (uint16_t)v;
}

static inline uint16_t nvjpeg2k_pack_expand_sample(uint16_t value,
                                                   uint32_t mask, int shift,
                                                   int normalize)
{
    uint32_t v = value & mask;
    if (normalize && shift > 0) {
        uint32_t full_max = (mask << shift) | ((1u << shift) - 1);
        return (uint16_t)((v * full_max + mask / 2) / mask);
    }
    return nvjpeg2k_pack_shift_sample(value, mask, shift);
}

#if defined(NVJPEG2K_PACK_X86_SIMD)

static inline __m128i nvjpeg2k_pack_shift_sse2(__m128i value,
                                               __m128i mask, int shift)
{
    value = _mm_and_si128(value, mask);
    if (shift > 0)
        value = _mm_slli_epi16(value, shift);
    else if (shift < 0)
        value = _mm_srli_epi16(value, -shift);
    return value;
}

static NVJPEG2K_PACK_TARGET_SSE2 void
nvjpeg2k_pack_u8_sse2(uint8_t *dst, const uint8_t *src, uint32_t width,
                     uint32_t mask, int shift)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i maskv = _mm_set1_epi16((short)mask);
    uint32_t x = 0;

    for (; x + 16 <= width; x += 16) {
        __m128i bytes = _mm_loadu_si128((const __m128i *)(src + x));
        __m128i lo = _mm_unpacklo_epi8(bytes, zero);
        __m128i hi = _mm_unpackhi_epi8(bytes, zero);
        lo = nvjpeg2k_pack_shift_sse2(lo, maskv, shift);
        hi = nvjpeg2k_pack_shift_sse2(hi, maskv, shift);
        _mm_storeu_si128((__m128i *)(dst + x), _mm_packus_epi16(lo, hi));
    }

    for (; x < width; x++)
        dst[x] = (uint8_t)nvjpeg2k_pack_shift_sample(src[x], mask, shift);
}

static NVJPEG2K_PACK_TARGET_SSE2 void
nvjpeg2k_pack_u16_sse2(uint16_t *dst, const uint16_t *src, uint32_t width,
                      uint32_t mask, int shift)
{
    const __m128i maskv = _mm_set1_epi16((short)mask);
    uint32_t x = 0;

    for (; x + 8 <= width; x += 8) {
        __m128i value = _mm_loadu_si128((const __m128i *)(src + x));
        value = nvjpeg2k_pack_shift_sse2(value, maskv, shift);
        _mm_storeu_si128((__m128i *)(dst + x), value);
    }

    for (; x < width; x++)
        dst[x] = nvjpeg2k_pack_shift_sample(src[x], mask, shift);
}

static NVJPEG2K_PACK_TARGET_AVX2 void
nvjpeg2k_pack_u8_avx2(uint8_t *dst, const uint8_t *src, uint32_t width,
                     uint32_t mask, int shift)
{
    const __m256i zero = _mm256_setzero_si256();
    const __m256i maskv = _mm256_set1_epi16((short)mask);
    uint32_t x = 0;

    for (; x + 32 <= width; x += 32) {
        __m256i bytes = _mm256_loadu_si256((const __m256i *)(src + x));
        __m256i lo = _mm256_unpacklo_epi8(bytes, zero);
        __m256i hi = _mm256_unpackhi_epi8(bytes, zero);
        lo = _mm256_and_si256(lo, maskv);
        hi = _mm256_and_si256(hi, maskv);
        if (shift > 0) {
            lo = _mm256_slli_epi16(lo, shift);
            hi = _mm256_slli_epi16(hi, shift);
        } else if (shift < 0) {
            lo = _mm256_srli_epi16(lo, -shift);
            hi = _mm256_srli_epi16(hi, -shift);
        }
        _mm256_storeu_si256((__m256i *)(dst + x), _mm256_packus_epi16(lo, hi));
    }

    for (; x < width; x++)
        dst[x] = (uint8_t)nvjpeg2k_pack_shift_sample(src[x], mask, shift);
}

static NVJPEG2K_PACK_TARGET_AVX2 void
nvjpeg2k_pack_u16_avx2(uint16_t *dst, const uint16_t *src, uint32_t width,
                      uint32_t mask, int shift)
{
    const __m256i maskv = _mm256_set1_epi16((short)mask);
    uint32_t x = 0;

    for (; x + 16 <= width; x += 16) {
        __m256i value = _mm256_loadu_si256((const __m256i *)(src + x));
        value = _mm256_and_si256(value, maskv);
        if (shift > 0)
            value = _mm256_slli_epi16(value, shift);
        else if (shift < 0)
            value = _mm256_srli_epi16(value, -shift);
        _mm256_storeu_si256((__m256i *)(dst + x), value);
    }

    for (; x < width; x++)
        dst[x] = nvjpeg2k_pack_shift_sample(src[x], mask, shift);
}

static NVJPEG2K_PACK_TARGET_AVX512 void
nvjpeg2k_pack_u8_avx512(uint8_t *dst, const uint8_t *src, uint32_t width,
                       uint32_t mask, int shift)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i maskv = _mm512_set1_epi16((short)mask);
    uint32_t x = 0;

    for (; x + 64 <= width; x += 64) {
        __m512i bytes = _mm512_loadu_si512((const void *)(src + x));
        __m512i lo = _mm512_unpacklo_epi8(bytes, zero);
        __m512i hi = _mm512_unpackhi_epi8(bytes, zero);
        lo = _mm512_and_si512(lo, maskv);
        hi = _mm512_and_si512(hi, maskv);
        if (shift > 0) {
            lo = _mm512_slli_epi16(lo, shift);
            hi = _mm512_slli_epi16(hi, shift);
        } else if (shift < 0) {
            lo = _mm512_srli_epi16(lo, -shift);
            hi = _mm512_srli_epi16(hi, -shift);
        }
        _mm512_storeu_si512((void *)(dst + x), _mm512_packus_epi16(lo, hi));
    }

    for (; x < width; x++)
        dst[x] = (uint8_t)nvjpeg2k_pack_shift_sample(src[x], mask, shift);
}

static NVJPEG2K_PACK_TARGET_AVX512 void
nvjpeg2k_pack_u16_avx512(uint16_t *dst, const uint16_t *src, uint32_t width,
                        uint32_t mask, int shift)
{
    const __m512i maskv = _mm512_set1_epi16((short)mask);
    uint32_t x = 0;

    for (; x + 32 <= width; x += 32) {
        __m512i value = _mm512_loadu_si512((const void *)(src + x));
        value = _mm512_and_si512(value, maskv);
        if (shift > 0)
            value = _mm512_slli_epi16(value, shift);
        else if (shift < 0)
            value = _mm512_srli_epi16(value, -shift);
        _mm512_storeu_si512((void *)(dst + x), value);
    }

    for (; x < width; x++)
        dst[x] = nvjpeg2k_pack_shift_sample(src[x], mask, shift);
}

/*
 * SSE2 has no byte shuffle.  It still vectorizes the mask/shift stage and
 * leaves only the RGB interleave scalar.  AVX2 uses pshufb for the complete
 * four-pixel interleave below.
 */
static NVJPEG2K_PACK_TARGET_SSE2 void
nvjpeg2k_pack_xyz4_sse2(uint16_t *dst, const uint16_t *rx,
                       const uint16_t *ry, const uint16_t *rz)
{
    const __m128i mask = _mm_set1_epi16(0x0FFF);
    uint16_t r[4], g[4], b[4];
    __m128i rv = nvjpeg2k_pack_shift_sse2(
        _mm_loadl_epi64((const __m128i *)rx), mask, 4);
    __m128i gv = nvjpeg2k_pack_shift_sse2(
        _mm_loadl_epi64((const __m128i *)ry), mask, 4);
    __m128i bv = nvjpeg2k_pack_shift_sse2(
        _mm_loadl_epi64((const __m128i *)rz), mask, 4);

    _mm_storel_epi64((__m128i *)r, rv);
    _mm_storel_epi64((__m128i *)g, gv);
    _mm_storel_epi64((__m128i *)b, bv);
    for (int i = 0; i < 4; i++) {
        dst[3 * i + 0] = r[i];
        dst[3 * i + 1] = g[i];
        dst[3 * i + 2] = b[i];
    }
}

static NVJPEG2K_PACK_TARGET_AVX2 void
nvjpeg2k_pack_xyz4_avx2(uint16_t *dst, const uint16_t *rx,
                       const uint16_t *ry, const uint16_t *rz)
{
    const __m128i mask = _mm_set1_epi16(0x0FFF);
    const __m128i r = nvjpeg2k_pack_shift_sse2(
        _mm_loadl_epi64((const __m128i *)rx), mask, 4);
    const __m128i g = nvjpeg2k_pack_shift_sse2(
        _mm_loadl_epi64((const __m128i *)ry), mask, 4);
    const __m128i b = nvjpeg2k_pack_shift_sse2(
        _mm_loadl_epi64((const __m128i *)rz), mask, 4);
    const __m128i r0 = _mm_setr_epi8(0, 1, -1, -1, -1, -1, 2, 3,
                                     -1, -1, -1, -1, 4, 5, -1, -1);
    const __m128i g0 = _mm_setr_epi8(-1, -1, 0, 1, -1, -1, -1, -1,
                                     2, 3, -1, -1, -1, -1, 4, 5);
    const __m128i b0 = _mm_setr_epi8(-1, -1, -1, -1, 0, 1, -1, -1,
                                     -1, -1, 2, 3, -1, -1, -1, -1);
    const __m128i r1 = _mm_setr_epi8(-1, -1, 6, 7, -1, -1, -1, -1,
                                     -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i g1 = _mm_setr_epi8(-1, -1, -1, -1, 6, 7, -1, -1,
                                     -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i b1 = _mm_setr_epi8(4, 5, -1, -1, -1, -1, 6, 7,
                                     -1, -1, -1, -1, -1, -1, -1, -1);
    __m128i first = _mm_or_si128(_mm_shuffle_epi8(r, r0),
                                 _mm_or_si128(_mm_shuffle_epi8(g, g0),
                                              _mm_shuffle_epi8(b, b0)));
    __m128i second = _mm_or_si128(_mm_shuffle_epi8(r, r1),
                                  _mm_or_si128(_mm_shuffle_epi8(g, g1),
                                               _mm_shuffle_epi8(b, b1)));

    _mm_storeu_si128((__m128i *)dst, first);
    _mm_storel_epi64((__m128i *)(dst + 8), second);
}

#endif

static inline int nvjpeg2k_pack_simd_mode(int cpu_flags)
{
#if defined(NVJPEG2K_PACK_X86_SIMD)
#if !defined(NVJPEG2K_PACK_FORCE_SCALAR)
    /* AVX-512 is available as an explicit experiment mode.  The normal
     * av_get_cpu_flags() mask also contains AVX2; keeping AVX2 as the default
     * avoids the frequency drop observed on CPUs where a full decode is not
     * packing-bound. */
    if ((cpu_flags & AV_CPU_FLAG_AVX512) && !(cpu_flags & AV_CPU_FLAG_AVX2))
        return 3;
    if (cpu_flags & AV_CPU_FLAG_AVX2)
        return 2;
    if (cpu_flags & AV_CPU_FLAG_SSE2)
        return 1;
#else
    (void)cpu_flags;
#endif
#else
    (void)cpu_flags;
#endif
    return 0;
}

static inline void nvjpeg2k_sfence(void)
{
#if defined(NVJPEG2K_PACK_X86_SIMD) && !defined(NVJPEG2K_PACK_FORCE_SCALAR)
    _mm_sfence();
#endif
}

static inline int nvjpeg2k_copy_plane_nt_nofence(uint8_t *dst, ptrdiff_t dst_stride,
                                                 const uint8_t *src, ptrdiff_t src_stride,
                                                 size_t row_bytes, uint32_t height,
                                                 int cpu_flags);

static inline void nvjpeg2k_copy_plane_nt(uint8_t *dst, ptrdiff_t dst_stride,
                                          const uint8_t *src, ptrdiff_t src_stride,
                                          size_t row_bytes, uint32_t height,
                                          int cpu_flags);

static inline int nvjpeg2k_pack_plane_data_nofence(uint8_t *dst, int dst_stride,
                                                   const void *src, size_t src_pitch,
                                                   int bpp, int dst_b, uint32_t width,
                                                   uint32_t height, int depth, int prec,
                                                   int cpu_flags, int *used_nt)
{
    const int shift = depth - prec;
    const uint32_t mask = nvjpeg2k_pack_mask(prec);
    const int simd = nvjpeg2k_pack_simd_mode(cpu_flags);

    if (!dst || !src || !width || !height ||
        (bpp != 1 && bpp != 2) || (dst_b != 1 && dst_b != 2) ||
        prec < 1 || prec > 16 || depth < 1 || depth > dst_b * 8 ||
        shift >= 32 || shift <= -32 ||
        width > SIZE_MAX / (size_t)bpp || width > SIZE_MAX / (size_t)dst_b ||
        dst_stride < 0 || (size_t)dst_stride < (size_t)width * dst_b ||
        src_pitch < (size_t)width * bpp ||
        (height > 1 && (src_pitch > SIZE_MAX / (height - 1) ||
                        (size_t)dst_stride > SIZE_MAX / (height - 1))))
        return -1;
    if (shift == 0 && bpp == dst_b) {
        if (nvjpeg2k_copy_plane_nt_nofence(dst, (ptrdiff_t)dst_stride,
                                           (const uint8_t *)src, (ptrdiff_t)src_pitch,
                                           (size_t)width * dst_b, height, cpu_flags) &&
            used_nt)
            *used_nt = 1;
        return 0;
    }

    for (uint32_t y = 0; y < height; y++) {
        uint8_t *d = dst + (size_t)y * dst_stride;
        const uint8_t *s = (const uint8_t *)src + (size_t)y * src_pitch;

#if defined(NVJPEG2K_PACK_X86_SIMD)
        if (bpp == 1 && dst_b == 1) {
            if (simd == 3)
                nvjpeg2k_pack_u8_avx512(d, s, width, mask, shift);
            else if (simd == 2)
                nvjpeg2k_pack_u8_avx2(d, s, width, mask, shift);
            else if (simd == 1)
                nvjpeg2k_pack_u8_sse2(d, s, width, mask, shift);
            else
                for (uint32_t x = 0; x < width; x++)
                    d[x] = (uint8_t)nvjpeg2k_pack_shift_sample(s[x], mask, shift);
            continue;
        }
        if (bpp == 2 && dst_b == 2) {
            if (simd == 3)
                nvjpeg2k_pack_u16_avx512((uint16_t *)d, (const uint16_t *)s,
                                         width, mask, shift);
            else if (simd == 2)
                nvjpeg2k_pack_u16_avx2((uint16_t *)d, (const uint16_t *)s,
                                       width, mask, shift);
            else if (simd == 1)
                nvjpeg2k_pack_u16_sse2((uint16_t *)d, (const uint16_t *)s,
                                       width, mask, shift);
            else
                for (uint32_t x = 0; x < width; x++)
                    ((uint16_t *)d)[x] = nvjpeg2k_pack_shift_sample(
                        ((const uint16_t *)s)[x], mask, shift);
            continue;
        }
#endif
        for (uint32_t x = 0; x < width; x++) {
            uint16_t value = bpp == 1 ? s[x] : ((const uint16_t *)s)[x];
            uint16_t packed = nvjpeg2k_pack_shift_sample(value, mask, shift);
            if (dst_b == 1)
                d[x] = (uint8_t)packed;
            else
                ((uint16_t *)d)[x] = packed;
        }
    }
    return 0;
}

static inline int nvjpeg2k_pack_plane_data(uint8_t *dst, int dst_stride,
                                           const void *src, size_t src_pitch,
                                           int bpp, int dst_b, uint32_t width,
                                           uint32_t height, int depth, int prec,
                                           int cpu_flags)
{
    int used_nt = 0;
    int ret = nvjpeg2k_pack_plane_data_nofence(dst, dst_stride, src, src_pitch,
                                               bpp, dst_b, width, height,
                                               depth, prec, cpu_flags, &used_nt);
    if (used_nt)
        nvjpeg2k_sfence();
    return ret;
}

static inline int nvjpeg2k_pack_xyz12le(uint8_t *dst, int dst_stride,
                                        const void *src_r, size_t pitch_r,
                                        const void *src_g, size_t pitch_g,
                                        const void *src_b, size_t pitch_b,
                                        uint32_t width, uint32_t height,
                                        int cpu_flags)
{
    const int simd = nvjpeg2k_pack_simd_mode(cpu_flags);

    if (!dst || !src_r || !src_g || !src_b || !width || !height ||
        width > SIZE_MAX / 6u || dst_stride < 0 ||
        (size_t)dst_stride < (size_t)width * 6u ||
        pitch_r < (size_t)width * 2u || pitch_g < (size_t)width * 2u ||
        pitch_b < (size_t)width * 2u ||
        (height > 1 && ((size_t)dst_stride > SIZE_MAX / (height - 1) ||
                        pitch_r > SIZE_MAX / (height - 1) ||
                        pitch_g > SIZE_MAX / (height - 1) ||
                        pitch_b > SIZE_MAX / (height - 1))))
        return -1;

    for (uint32_t y = 0; y < height; y++) {
        uint16_t *d = (uint16_t *)(dst + (size_t)y * dst_stride);
        const uint16_t *r = (const uint16_t *)((const uint8_t *)src_r +
                                               (size_t)y * pitch_r);
        const uint16_t *g = (const uint16_t *)((const uint8_t *)src_g +
                                               (size_t)y * pitch_g);
        const uint16_t *b = (const uint16_t *)((const uint8_t *)src_b +
                                               (size_t)y * pitch_b);
        uint32_t x = 0;

#if defined(NVJPEG2K_PACK_X86_SIMD)
        if (simd >= 2) {
            for (; x + 4 <= width; x += 4)
                nvjpeg2k_pack_xyz4_avx2(d + 3 * x, r + x, g + x, b + x);
        } else if (simd == 1) {
            for (; x + 4 <= width; x += 4)
                nvjpeg2k_pack_xyz4_sse2(d + 3 * x, r + x, g + x, b + x);
        }
#endif
        for (; x < width; x++) {
            d[3 * x + 0] = (uint16_t)((r[x] & 0x0FFF) << 4);
            d[3 * x + 1] = (uint16_t)((g[x] & 0x0FFF) << 4);
            d[3 * x + 2] = (uint16_t)((b[x] & 0x0FFF) << 4);
        }
    }
    return 0;
}

static inline int nvjpeg2k_pack_ya_data(uint8_t *dst, int dst_stride,
                                        const void *src_y, size_t pitch_y,
                                        const void *src_a, size_t pitch_a,
                                        int bpp, uint32_t width,
                                        uint32_t height, int depth, int prec,
                                        int normalize)
{
    const int dst_b = depth > 8 ? 2 : 1;
    int shift;
    uint32_t mask;
    size_t src_row_bytes;

    if (!dst || !src_y || !src_a || !width || !height ||
        (depth != 8 && depth != 16) || (bpp != 1 && bpp != 2) ||
        bpp != dst_b || prec < 1 || prec > depth ||
        width > SIZE_MAX / (size_t)bpp ||
        width > SIZE_MAX / (2u * (size_t)dst_b) ||
        dst_stride < 0 || (size_t)dst_stride < (size_t)width * 2u * dst_b)
        return -1;

    shift = depth - prec;
    mask = nvjpeg2k_pack_mask(prec);
    src_row_bytes = (size_t)width * bpp;
    if (pitch_y < src_row_bytes || pitch_a < src_row_bytes ||
        (height > 1 && (pitch_y > SIZE_MAX / (height - 1) ||
                        pitch_a > SIZE_MAX / (height - 1) ||
                        (size_t)dst_stride > SIZE_MAX / (height - 1))))
        return -1;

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
            yv = nvjpeg2k_pack_expand_sample(yv, mask, shift, normalize & 1);
            av = nvjpeg2k_pack_expand_sample(av, mask, shift, normalize & 2);
            size_t offset = (size_t)x * 2u * dst_b;
            d[offset] = (uint8_t)yv;
            if (dst_b == 2)
                d[offset + 1] = (uint8_t)(yv >> 8);
            d[offset + dst_b] = (uint8_t)av;
            if (dst_b == 2)
                d[offset + dst_b + 1] = (uint8_t)(av >> 8);
        }
    }
    return 0;
}

#if defined(NVJPEG2K_PACK_X86_SIMD)
static NVJPEG2K_PACK_TARGET_AVX2 void
nvjpeg2k_copy_row_nt_avx2(uint8_t *dst, const uint8_t *src, size_t nbytes)
{
    size_t off = 0;
    size_t align_mis = (uintptr_t)dst & 31u;

    if (align_mis) {
        size_t head = 32u - align_mis;
        if (head > nbytes)
            head = nbytes;
        memcpy(dst, src, head);
        off = head;
    }

    for (; off + 128u <= nbytes; off += 128u) {
        __m256i v0 = _mm256_loadu_si256((const __m256i *)(src + off));
        __m256i v1 = _mm256_loadu_si256((const __m256i *)(src + off + 32u));
        __m256i v2 = _mm256_loadu_si256((const __m256i *)(src + off + 64u));
        __m256i v3 = _mm256_loadu_si256((const __m256i *)(src + off + 96u));
        _mm256_stream_si256((__m256i *)(dst + off), v0);
        _mm256_stream_si256((__m256i *)(dst + off + 32u), v1);
        _mm256_stream_si256((__m256i *)(dst + off + 64u), v2);
        _mm256_stream_si256((__m256i *)(dst + off + 96u), v3);
    }
    for (; off + 32u <= nbytes; off += 32u) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(src + off));
        _mm256_stream_si256((__m256i *)(dst + off), v);
    }
    if (off < nbytes)
        memcpy(dst + off, src + off, nbytes - off);
}

static NVJPEG2K_PACK_TARGET_AVX512 void
nvjpeg2k_copy_row_nt_avx512(uint8_t *dst, const uint8_t *src, size_t nbytes)
{
    size_t off = 0;
    size_t align_mis = (uintptr_t)dst & 63u;

    if (align_mis) {
        size_t head = 64u - align_mis;
        if (head > nbytes)
            head = nbytes;
        memcpy(dst, src, head);
        off = head;
    }

    for (; off + 256u <= nbytes; off += 256u) {
        __m512i v0 = _mm512_loadu_si512((const void *)(src + off));
        __m512i v1 = _mm512_loadu_si512((const void *)(src + off + 64u));
        __m512i v2 = _mm512_loadu_si512((const void *)(src + off + 128u));
        __m512i v3 = _mm512_loadu_si512((const void *)(src + off + 192u));
        _mm512_stream_si512((__m512i *)(dst + off), v0);
        _mm512_stream_si512((__m512i *)(dst + off + 64u), v1);
        _mm512_stream_si512((__m512i *)(dst + off + 128u), v2);
        _mm512_stream_si512((__m512i *)(dst + off + 192u), v3);
    }
    for (; off + 64u <= nbytes; off += 64u) {
        __m512i v = _mm512_loadu_si512((const void *)(src + off));
        _mm512_stream_si512((__m512i *)(dst + off), v);
    }
    if (off < nbytes)
        memcpy(dst + off, src + off, nbytes - off);
}
#endif

static inline int nvjpeg2k_copy_plane_nt_nofence(uint8_t *dst, ptrdiff_t dst_stride,
                                                 const uint8_t *src, ptrdiff_t src_stride,
                                                 size_t row_bytes, uint32_t height,
                                                 int cpu_flags)
{
#if defined(NVJPEG2K_PACK_X86_SIMD) && !defined(NVJPEG2K_PACK_FORCE_SCALAR)
    if ((cpu_flags & AV_CPU_FLAG_AVX512) &&
        !(cpu_flags & AV_CPU_FLAG_AVX2) && row_bytes >= 256u) {
        for (uint32_t y = 0; y < height; y++) {
            nvjpeg2k_copy_row_nt_avx512(dst + (ptrdiff_t)y * dst_stride,
                                        src + (ptrdiff_t)y * src_stride,
                                        row_bytes);
        }
        return 1;
    }
    if ((cpu_flags & AV_CPU_FLAG_AVX2) && row_bytes >= 128u) {
        for (uint32_t y = 0; y < height; y++) {
            nvjpeg2k_copy_row_nt_avx2(dst + (ptrdiff_t)y * dst_stride,
                                      src + (ptrdiff_t)y * src_stride,
                                      row_bytes);
        }
        return 1;
    }
#else
    (void)cpu_flags;
#endif
    for (uint32_t y = 0; y < height; y++) {
        memcpy(dst + (ptrdiff_t)y * dst_stride,
               src + (ptrdiff_t)y * src_stride,
               row_bytes);
    }
    return 0;
}

static inline void nvjpeg2k_copy_plane_nt(uint8_t *dst, ptrdiff_t dst_stride,
                                          const uint8_t *src, ptrdiff_t src_stride,
                                          size_t row_bytes, uint32_t height,
                                          int cpu_flags)
{
    if (nvjpeg2k_copy_plane_nt_nofence(dst, dst_stride, src, src_stride,
                                       row_bytes, height, cpu_flags))
        nvjpeg2k_sfence();
}

#endif
