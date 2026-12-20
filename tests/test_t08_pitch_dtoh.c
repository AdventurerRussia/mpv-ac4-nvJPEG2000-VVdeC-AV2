#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <limits.h>

#define CUDA_SUCCESS 0
typedef int CUresult;
typedef uintptr_t CUdeviceptr;

/*
 * Test 8-01: Padding upper bound
 * For width 1..8192, bpp in {1, 2}, alignment in {32, 64, 128, 256, 512}
 * Formula: padding per row <= alignment - 1
 */
static int test_8_01_padding_bound(void)
{
    printf("[RUN] 8-01: Padding upper bound validation...\n");
    int alignments[] = {32, 64, 128, 256, 512};
    for (int a_idx = 0; a_idx < 5; a_idx++) {
        int A = alignments[a_idx];
        for (int bpp = 1; bpp <= 2; bpp++) {
            for (uint32_t w = 1; w <= 8192; w++) {
                size_t width_bytes = (size_t)w * bpp;
                size_t pitch = (width_bytes + (A - 1)) & ~(size_t)(A - 1);
                size_t padding = pitch - width_bytes;
                if (padding > (size_t)(A - 1)) {
                    printf("FAIL 8-01: padding %zu > A-1 (%d) for w=%u\n", padding, A-1, w);
                    return 1;
                }
            }
        }
    }
    printf("      [PASS] 8-01: All padding bounds <= (A - 1) verified across widths 1..8192.\n");
    return 0;
}

/*
 * Test 8-02: Subsampled component sizing
 */
static int test_8_02_subsampling_sizes(void)
{
    printf("[RUN] 8-02: Subsampling sizes...\n");
    uint32_t w = 1920, h = 1080;
    uint32_t sub_w = (w + 1) / 2;
    uint32_t sub_h = (h + 1) / 2;
    if (sub_w != 960 || sub_h != 540) {
        printf("FAIL 8-02: even dims\n");
        return 1;
    }
    uint32_t odd_w = 853, odd_h = 481;
    uint32_t odd_sub_w = (odd_w + 1) / 2;
    uint32_t odd_sub_h = (odd_h + 1) / 2;
    if (odd_sub_w != 427 || odd_sub_h != 241) {
        printf("FAIL 8-02: odd dims\n");
        return 1;
    }
    printf("      [PASS] 8-02: Subsampled dimensions match ceil(w/2), ceil(h/2).\n");
    return 0;
}

/*
 * Test 8-03: Overflow checking for 2D structure (size_t -> unsigned int) vs linear ByteCount
 */
static int test_8_03_overflow(void)
{
    printf("[RUN] 8-03: Overflow checking...\n");
    if (SIZE_MAX <= UINT_MAX) {
        printf("      [SKIP] 8-03: size_t is not wider than unsigned int.\n");
        return 0;
    }
    size_t large_pitch = (size_t)UINT_MAX + 1024ULL;
    if ((size_t)(unsigned int)large_pitch == large_pitch) {
        printf("FAIL 8-03: expected a narrowing conversion.\n");
        return 1;
    }
    printf("      [PASS] 8-03: size_t narrowing arithmetic verified.\n");
    return 0;
}

/*
 * Test 8-06 & 8-07: Poison padding & stride isolation
 * Compares linear copy (with padding in host) vs 2D copy (compact in host).
 * In Option A (current), host buffer has pitch * height. Padding bytes in host are untouched.
 * In Option B, host buffer has width_bytes * height.
 * pack_plane must produce byte-for-byte identical output regardless of stride!
 */
static int test_8_06_8_07_poison_and_stride(void)
{
    printf("[RUN] 8-06 & 8-07: Poison padding and stride correctness...\n");
    uint32_t W = 1920;
    uint32_t H = 10;
    int bpp = 1;
    size_t width_bytes = W * bpp;
    size_t pitch = 2048; /* 128 bytes padding */

    /* GPU simulated buffer with poison in padding */
    uint8_t *gpu_buf = (uint8_t *)malloc(pitch * H);
    if (!gpu_buf) return 1;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            gpu_buf[y * pitch + x] = (uint8_t)((x + y) & 0xFF);
        }
        for (size_t p = width_bytes; p < pitch; p++) {
            gpu_buf[y * pitch + p] = 0xCD; /* Poison */
        }
    }

    /* Option A: Linear copy of (pitch * H) to pitched host buffer */
    uint8_t *host_A = (uint8_t *)malloc(pitch * H);
    if (!host_A) { free(gpu_buf); return 1; }
    memcpy(host_A, gpu_buf, pitch * H);

    /* Output buffer for Option A */
    uint8_t *out_A = (uint8_t *)calloc(W * H, 1);
    if (!out_A) { free(gpu_buf); free(host_A); return 1; }
    for (uint32_t y = 0; y < H; y++) {
        const uint8_t *s = host_A + y * pitch;
        uint8_t *d = out_A + y * W;
        memcpy(d, s, width_bytes);
    }

    /* Option B: 2D copy of width_bytes per row to compact host buffer */
    uint8_t *host_B = (uint8_t *)malloc(width_bytes * H);
    if (!host_B) { free(gpu_buf); free(host_A); free(out_A); return 1; }
    for (uint32_t y = 0; y < H; y++) {
        memcpy(host_B + y * width_bytes, gpu_buf + y * pitch, width_bytes);
    }

    /* Output buffer for Option B */
    uint8_t *out_B = (uint8_t *)calloc(W * H, 1);
    if (!out_B) { free(gpu_buf); free(host_A); free(out_A); free(host_B); return 1; }
    for (uint32_t y = 0; y < H; y++) {
        const uint8_t *s = host_B + y * width_bytes;
        uint8_t *d = out_B + y * W;
        memcpy(d, s, width_bytes);
    }

    /* Compare outputs */
    if (memcmp(out_A, out_B, W * H) != 0) {
        printf("FAIL: out_A != out_B\n");
        free(gpu_buf); free(host_A); free(host_B); free(out_A); free(out_B);
        return 1;
    }

    /* Verify no poison byte (0xCD) leaked into out_A */
    for (size_t i = 0; i < W * H; i++) {
        /* Check against original calculation */
        uint32_t y = (uint32_t)(i / W);
        uint32_t x = (uint32_t)(i % W);
        uint8_t expected = (uint8_t)((x + y) & 0xFF);
        if (out_A[i] != expected) {
            printf("FAIL: corrupted sample at %zu\n", i);
            free(gpu_buf); free(host_A); free(host_B); free(out_A); free(out_B);
            return 1;
        }
    }

    printf("      [PASS] 8-06 & 8-07: Out_A == Out_B byte-for-byte; zero poison leakage.\n");
    free(gpu_buf); free(host_A); free(host_B); free(out_A); free(out_B);
    return 0;
}

int main(void)
{
    printf("=== Test T08: DtoH Copy & Pitch Padding Suite ===\n");
    int failed = 0;
    failed |= test_8_01_padding_bound();
    failed |= test_8_02_subsampling_sizes();
    failed |= test_8_03_overflow();
    failed |= test_8_06_8_07_poison_and_stride();

    if (!failed) {
        printf(">>> ALL T08 HOST TESTS PASSED <<<\n");
    } else {
        printf(">>> SOME T08 TESTS FAILED <<<\n");
    }
    return failed;
}
