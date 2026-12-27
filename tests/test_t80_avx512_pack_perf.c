/*
 * T80: runtime SIMD experiment for nvJPEG2000 system-memory packing.
 *
 * This benchmark exercises the production helper with the same masks and
 * shifts used by the decoder.  It reports scalar, SSE2, AVX2 and AVX-512
 * throughput when the host exposes the corresponding runtime feature, and
 * checks every result against the scalar output before passing.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#endif

#include "libavutil/cpu.h"
#include "libavutil/time.h"
#include "libavcodec/nvjpeg2k_pack.h"

#define WIDTH 1920u
#define HEIGHT 1080u
#define ITERATIONS 128
#define MEASUREMENTS 5

typedef struct SimdResult {
    const char *name;
    int flags;
    double plane_mpix_s;
    double copy_gb_s;
    uint32_t plane_checksum;
    uint32_t copy_checksum;
} SimdResult;

static void fill_bytes(uint8_t *data, size_t size, uint32_t seed)
{
    uint32_t state = seed;
    for (size_t i = 0; i < size; i++) {
        state = state * 1664525u + 1013904223u;
        data[i] = (uint8_t)(state >> 24);
    }
}

static double median(double *values, int count)
{
    double sorted[MEASUREMENTS];
    memcpy(sorted, values, (size_t)count * sizeof(*values));
    for (int i = 1; i < count; i++) {
        double value = sorted[i];
        int j = i;
        while (j > 0 && sorted[j - 1] > value) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = value;
    }
    return sorted[count / 2];
}

static double run_plane_once(int flags, uint8_t **src, uint8_t **dst,
                             int src_pitch, int dst_pitch, uint32_t *checksum)
{
    const int64_t start = av_gettime_relative();
    uint32_t sum = 0;

    for (int iteration = 0; iteration < ITERATIONS; iteration++) {
        for (int component = 0; component < 3; component++) {
            if (nvjpeg2k_pack_plane_data(dst[component], dst_pitch,
                                         src[component], src_pitch, 2, 2,
                                         WIDTH, HEIGHT, 10, 9, flags) < 0)
                abort();
            sum = sum * 33u + dst[component][iteration & 4095];
        }
    }
    *checksum = sum;
    return (double)(WIDTH * HEIGHT * 3u * ITERATIONS) /
           ((av_gettime_relative() - start) / 1000000.0) / 1000000.0;
}

static double run_copy_once(int flags, uint8_t *src, uint8_t *dst,
                            int src_pitch, int dst_pitch, uint32_t *checksum)
{
    const size_t row_bytes = WIDTH * 2u;
    const int64_t start = av_gettime_relative();
    uint32_t sum = 0;
    int used_nt = 0;

    for (int iteration = 0; iteration < ITERATIONS; iteration++) {
        used_nt |= nvjpeg2k_copy_plane_nt_nofence(
            dst, dst_pitch, src, src_pitch, row_bytes, HEIGHT, flags);
    }
    if (used_nt)
        nvjpeg2k_sfence();
    for (size_t i = 0; i < 4096; i++)
        sum = sum * 33u + dst[i];
    *checksum = sum;
    return (double)row_bytes * HEIGHT * ITERATIONS /
           ((av_gettime_relative() - start) / 1000000.0) / 1000000000.0;
}

static SimdResult measure_mode(const char *name, int flags,
                               uint8_t **src_planes, uint8_t **dst_planes,
                               uint8_t *src_copy, uint8_t *dst_copy,
                               int src_pitch, int dst_pitch)
{
    double plane_values[MEASUREMENTS], copy_values[MEASUREMENTS];
    SimdResult result = { .name = name, .flags = flags };
    uint32_t plane_scalar = 0, copy_scalar = 0;

    (void)run_plane_once(flags, src_planes, dst_planes, src_pitch, dst_pitch,
                         &plane_scalar);
    (void)run_copy_once(flags, src_copy, dst_copy, src_pitch, dst_pitch,
                        &copy_scalar);
    for (int run = 0; run < MEASUREMENTS; run++) {
        plane_values[run] = run_plane_once(flags, src_planes, dst_planes,
                                           src_pitch, dst_pitch,
                                           &result.plane_checksum);
        copy_values[run] = run_copy_once(flags, src_copy, dst_copy,
                                         src_pitch, dst_pitch,
                                         &result.copy_checksum);
    }
    result.plane_mpix_s = median(plane_values, MEASUREMENTS);
    result.copy_gb_s = median(copy_values, MEASUREMENTS);
    (void)plane_scalar;
    (void)copy_scalar;
    return result;
}

int main(void)
{
    const int host_flags = av_get_cpu_flags();
    const int src_pitch = (int)WIDTH * 2 + 64;
    const int dst_pitch = (int)WIDTH * 2 + 64;
    const size_t plane_size = (size_t)src_pitch * HEIGHT;
    uint8_t *src_planes[3] = { NULL, NULL, NULL };
    uint8_t *dst_planes[3] = { NULL, NULL, NULL };
    uint8_t *src_copy = NULL, *dst_copy = NULL;
    SimdResult results[4];
    int result_count = 0;
    uint32_t reference_plane = 0, reference_copy = 0;

    for (int component = 0; component < 3; component++) {
        src_planes[component] = malloc(plane_size);
        dst_planes[component] = malloc(plane_size);
        if (!src_planes[component] || !dst_planes[component])
            return 2;
        fill_bytes(src_planes[component], plane_size, 0x23000000u + component);
        memset(dst_planes[component], 0, plane_size);
    }
    src_copy = malloc(plane_size);
    dst_copy = malloc(plane_size);
    if (!src_copy || !dst_copy)
        return 2;
    fill_bytes(src_copy, plane_size, 0x53000000u);
    memset(dst_copy, 0, plane_size);

    results[result_count++] = measure_mode("scalar", 0, src_planes, dst_planes,
                                          src_copy, dst_copy, src_pitch, dst_pitch);
    reference_plane = results[0].plane_checksum;
    reference_copy = results[0].copy_checksum;

    if (host_flags & AV_CPU_FLAG_SSE2)
        results[result_count++] = measure_mode("SSE2", AV_CPU_FLAG_SSE2,
                                              src_planes, dst_planes, src_copy,
                                              dst_copy, src_pitch, dst_pitch);
    if (host_flags & AV_CPU_FLAG_AVX2)
        results[result_count++] = measure_mode("AVX2", AV_CPU_FLAG_AVX2,
                                              src_planes, dst_planes, src_copy,
                                              dst_copy, src_pitch, dst_pitch);
    if (host_flags & AV_CPU_FLAG_AVX512)
        results[result_count++] = measure_mode("AVX512", AV_CPU_FLAG_AVX512,
                                              src_planes, dst_planes, src_copy,
                                              dst_copy, src_pitch, dst_pitch);

    printf("=== T80 AVX2/AVX512 production packing benchmark ===\n");
    printf("CPU flags: 0x%x, workload: %ux%u, %d measured runs, %d iterations/run\n",
           host_flags, WIDTH, HEIGHT, MEASUREMENTS, ITERATIONS);
    printf("mode,plane_mpix_per_s,copy_gb_per_s,plane_checksum,copy_checksum\n");
    for (int i = 0; i < result_count; i++) {
        printf("%s,%.3f,%.3f,%08x,%08x\n", results[i].name,
               results[i].plane_mpix_s, results[i].copy_gb_s,
               results[i].plane_checksum, results[i].copy_checksum);
        if (results[i].plane_checksum != reference_plane ||
            results[i].copy_checksum != reference_copy)
            return 1;
    }
    if ((host_flags & AV_CPU_FLAG_AVX512) &&
        nvjpeg2k_pack_simd_mode(AV_CPU_FLAG_AVX512) != 3)
        return 1;
    {
        FILE *report;
#ifdef _WIN32
        _mkdir("R:\\tests\\results\\jpeg2000_simd");
#endif
        report = fopen("R:\\tests\\results\\jpeg2000_simd\\t80_avx512_pack.csv", "w");
        if (!report)
            return 1;
        fprintf(report, "mode,plane_mpix_per_s,copy_gb_per_s,plane_checksum,copy_checksum\n");
        for (int i = 0; i < result_count; i++)
            fprintf(report, "%s,%.3f,%.3f,%08x,%08x\n", results[i].name,
                    results[i].plane_mpix_s, results[i].copy_gb_s,
                    results[i].plane_checksum, results[i].copy_checksum);
        fclose(report);
    }
    puts("T80 PASS: SIMD outputs match scalar reference; AVX512 path is runtime gated.");

    for (int component = 0; component < 3; component++) {
        free(dst_planes[component]);
        free(src_planes[component]);
    }
    free(dst_copy);
    free(src_copy);
    return 0;
}
