#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libavutil/cpu.h"
#include "libavutil/time.h"
#include "libavcodec/nvjpeg2k_pack.h"

static void fill_plane(uint8_t *data, size_t size, uint32_t seed)
{
    uint32_t state = seed;
    for (size_t i = 0; i < size; i++) {
        state = state * 1664525u + 1013904223u;
        data[i] = (uint8_t)(state >> 24);
    }
}

static void run_plane_benchmark(int cpu_flags, const char *name,
                                  uint8_t **src, uint8_t **dst,
                                  int src_pitch, int dst_pitch,
                                  uint32_t width, uint32_t height,
                                  int iterations, uint32_t *checksum)
{
    int64_t start = av_gettime_relative();
    double elapsed;

    for (int i = 0; i < iterations; i++) {
        for (int c = 0; c < 3; c++) {
            if (nvjpeg2k_pack_plane_data(dst[c], dst_pitch, src[c], src_pitch,
                                        2, 2, width, height, 10, 9, cpu_flags) != 0) {
                fputs("plane packing failed\n", stderr);
                exit(1);
            }
        }
        *checksum = *checksum * 33u + dst[0][i & 4095] + dst[1][i & 4095] +
                    dst[2][i & 4095];
    }
    elapsed = (av_gettime_relative() - start) / 1000000.0;

    printf("plane,%s,%u,%u,%d,%.6f,%.3f,%u\n", name, width, height,
           iterations, elapsed, (double)width * height * 3 * iterations /
               elapsed / 1000000.0,
           *checksum);
}

static void run_xyz_benchmark(int cpu_flags, const char *name,
                                uint8_t **src, uint8_t *dst,
                                int src_pitch, int dst_pitch,
                                uint32_t width, uint32_t height,
                                int iterations, uint32_t *checksum)
{
    int64_t start = av_gettime_relative();
    double elapsed;

    for (int i = 0; i < iterations; i++) {
        if (nvjpeg2k_pack_xyz12le(dst, dst_pitch, src[0], src_pitch, src[1], src_pitch,
                                 src[2], src_pitch, width, height, cpu_flags) != 0) {
            fputs("XYZ packing failed\n", stderr);
            exit(1);
        }
        *checksum = *checksum * 33u + dst[i & 4095];
    }
    elapsed = (av_gettime_relative() - start) / 1000000.0;

    printf("xyz12le,%s,%u,%u,%d,%.6f,%.3f,%u\n", name, width, height,
           iterations, elapsed, (double)width * height * 3 * iterations /
               elapsed / 1000000.0,
           *checksum);
}

int main(int argc, char **argv)
{
    const uint32_t width = 1920;
    const uint32_t height = 1080;
    const int iterations = argc > 1 ? atoi(argv[1]) : 100;
    const int src_pitch = width * 2 + 64;
    const int dst_pitch = width * 2 + 64;
    const int xyz_dst_pitch = width * 6 + 64;
    const size_t src_size = (size_t)src_pitch * height;
    const size_t dst_size = (size_t)dst_pitch * height;
    const size_t xyz_dst_size = (size_t)xyz_dst_pitch * height;
    uint8_t *src[3] = { NULL, NULL, NULL };
    uint8_t *dst[3] = { NULL, NULL, NULL };
    uint8_t *xyz_dst = NULL;
    uint32_t plane_scalar_checksum = 0;
    uint32_t plane_simd_checksum = 0;
    uint32_t xyz_scalar_checksum = 0;
    uint32_t xyz_simd_checksum = 0;
    int flags = av_get_cpu_flags();
    volatile int scalar_flags = 0;
    const char *simd_name;

    if (iterations <= 0) {
        fputs("iterations must be positive\n", stderr);
        return 2;
    }
    for (int c = 0; c < 3; c++) {
        src[c] = malloc(src_size);
        dst[c] = malloc(dst_size);
        if (!src[c] || !dst[c])
            return 2;
        fill_plane(src[c], src_size, 0x23000000u + c);
        memset(dst[c], 0, dst_size);
    }
    xyz_dst = malloc(xyz_dst_size);
    if (!xyz_dst)
        return 2;
    memset(xyz_dst, 0, xyz_dst_size);

    if (nvjpeg2k_pack_simd_mode(flags) == 2)
        simd_name = "AVX2";
    else if (nvjpeg2k_pack_simd_mode(flags) == 1)
        simd_name = "SSE2";
    else
        simd_name = "scalar";

    printf("workload,mode,width,height,iterations,elapsed_seconds,megapixels_per_second,checksum\n");
    run_plane_benchmark(scalar_flags, "scalar", src, dst, src_pitch, dst_pitch,
                        width, height, iterations, &plane_scalar_checksum);
    run_plane_benchmark(flags, simd_name, src, dst, src_pitch, dst_pitch,
                        width, height, iterations, &plane_simd_checksum);
    run_xyz_benchmark(scalar_flags, "scalar", src, xyz_dst, src_pitch, xyz_dst_pitch,
                      width, height, iterations, &xyz_scalar_checksum);
    run_xyz_benchmark(flags, simd_name, src, xyz_dst, src_pitch, xyz_dst_pitch,
                      width, height, iterations, &xyz_simd_checksum);

    for (int c = 0; c < 3; c++) {
        free(dst[c]);
        free(src[c]);
    }
    free(xyz_dst);
    if (plane_scalar_checksum != plane_simd_checksum || xyz_scalar_checksum != xyz_simd_checksum) {
        fputs("scalar and SIMD checksums differ\n", stderr);
        return 1;
    }
    return 0;
}
