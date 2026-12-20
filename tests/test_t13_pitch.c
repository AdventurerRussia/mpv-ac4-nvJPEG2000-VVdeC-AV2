#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <windows.h>

typedef int CUresult;
typedef uintptr_t CUdeviceptr;
typedef void *CUcontext;
typedef int CUdevice;

#define CUDA_SUCCESS 0
#define CUDA_ERROR_NO_DEVICE 100

typedef CUresult (*PFN_cuInit)(unsigned int Flags);
typedef CUresult (*PFN_cuDeviceGet)(CUdevice *device, int ordinal);
typedef CUresult (*PFN_cuCtxCreate)(CUcontext *pctx, unsigned int flags, CUdevice dev);
typedef CUresult (*PFN_cuCtxDestroy)(CUcontext ctx);
typedef CUresult (*PFN_cuMemAllocPitch)(CUdeviceptr *dptr, size_t *pPitch, size_t WidthInBytes, size_t Height, unsigned int ElementSizeBytes);
typedef CUresult (*PFN_cuMemFree)(CUdeviceptr dptr);

int main(void)
{
    printf("=== T13 Pitch Allocation & Alignment Audit on NVIDIA GPU ===\n");

    HMODULE cuda = LoadLibraryExA("nvcuda.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!cuda) {
        DWORD error = GetLastError();
        if (error == ERROR_MOD_NOT_FOUND) {
            puts("[SKIP] NVIDIA CUDA driver unavailable");
            return 77;
        }
        printf("ERROR: Failed to load nvcuda.dll (%lu)\n", (unsigned long)error);
        return 1;
    }

    PFN_cuInit pfn_cuInit = (PFN_cuInit)GetProcAddress(cuda, "cuInit");
    PFN_cuDeviceGet pfn_cuDeviceGet = (PFN_cuDeviceGet)GetProcAddress(cuda, "cuDeviceGet");
    PFN_cuCtxCreate pfn_cuCtxCreate = (PFN_cuCtxCreate)GetProcAddress(cuda, "cuCtxCreate_v2");
    if (!pfn_cuCtxCreate) pfn_cuCtxCreate = (PFN_cuCtxCreate)GetProcAddress(cuda, "cuCtxCreate");
    PFN_cuCtxDestroy pfn_cuCtxDestroy = (PFN_cuCtxDestroy)GetProcAddress(cuda, "cuCtxDestroy_v2");
    if (!pfn_cuCtxDestroy) pfn_cuCtxDestroy = (PFN_cuCtxDestroy)GetProcAddress(cuda, "cuCtxDestroy");
    PFN_cuMemAllocPitch pfn_cuMemAllocPitch = (PFN_cuMemAllocPitch)GetProcAddress(cuda, "cuMemAllocPitch_v2");
    PFN_cuMemFree pfn_cuMemFree = (PFN_cuMemFree)GetProcAddress(cuda, "cuMemFree_v2");

    if (!pfn_cuInit || !pfn_cuDeviceGet || !pfn_cuCtxCreate || !pfn_cuCtxDestroy ||
        !pfn_cuMemAllocPitch || !pfn_cuMemFree) {
        printf("ERROR: Required CUDA symbols not found\n");
        FreeLibrary(cuda);
        return 1;
    }

    CUresult init = pfn_cuInit(0);
    if (init != CUDA_SUCCESS) {
        printf("cuInit returned %d\n", init);
        FreeLibrary(cuda);
        return init == CUDA_ERROR_NO_DEVICE ? 77 : 1;
    }

    CUdevice dev;
    if (pfn_cuDeviceGet(&dev, 0) != CUDA_SUCCESS) {
        printf("ERROR: cuDeviceGet failed\n");
        FreeLibrary(cuda);
        return 1;
    }

    CUcontext ctx;
    if (pfn_cuCtxCreate(&ctx, 0, dev) != CUDA_SUCCESS) {
        printf("ERROR: cuCtxCreate failed\n");
        FreeLibrary(cuda);
        return 1;
    }

    struct {
        const char *desc;
        uint32_t w, h;
        int bpp;
    } cases[] = {
        { "HD 1080p 8-bit (1920x1080)", 1920, 1080, 1 },
        { "HD 1080p 12-bit (1920x1080)", 1920, 1080, 2 },
        { "Cinema 2K 12-bit (1998x1080)", 1998, 1080, 2 },
        { "Chroma 4:2:0 subsampled 12-bit (960x540)", 960, 540, 2 },
        { "UHD 4K 12-bit (3840x2160)", 3840, 2160, 2 },
        { "Cinema 4K 12-bit (4096x2160)", 4096, 2160, 2 },
        { "Odd width component (853x480, 8-bit)", 853, 480, 1 },
    };

    int failures = 0;
    int num_cases = (int)(sizeof(cases) / sizeof(cases[0]));
    for (int i = 0; i < num_cases; i++) {
        size_t width_bytes = (size_t)cases[i].w * cases[i].bpp;
        CUdeviceptr dptr = 0;
        size_t pitch = 0;

        CUresult res = pfn_cuMemAllocPitch(&dptr, &pitch, width_bytes, cases[i].h, 4);
        if (res != CUDA_SUCCESS || !dptr) {
            printf("[FAIL] %s: cuMemAllocPitch failed (%d)\n", cases[i].desc, res);
            failures++;
            continue;
        }

        if (pitch < width_bytes) {
            printf("[FAIL] %s: pitch smaller than the requested row\n", cases[i].desc);
            failures++;
            pfn_cuMemFree(dptr);
            continue;
        }

        size_t raw_size = width_bytes * cases[i].h;
        size_t pitched_size = pitch * cases[i].h;
        size_t padding_per_row = pitch - width_bytes;
        double padding_pct = ((double)(pitched_size - raw_size) / (double)raw_size) * 100.0;

        printf("[PASS] %s\n", cases[i].desc);
        printf("       Width: %u px, Height: %u, BPP: %d\n", cases[i].w, cases[i].h, cases[i].bpp);
        printf("       WidthInBytes: %zu, Returned Pitch: %zu bytes (Alignment: %d bytes)\n",
               width_bytes, pitch, pitch % 512 == 0 ? 512 : (pitch % 256 == 0 ? 256 : (pitch % 128 == 0 ? 128 : (pitch % 64 == 0 ? 64 : 0))));
        printf("       Padding per row: %zu bytes (Total overhead: %.2f%%, raw: %zu KB -> pitched: %zu KB)\n",
               padding_per_row, padding_pct, raw_size / 1024, pitched_size / 1024);
        printf("       Alignment invariant satisfied: pitch >= width_bytes (%s)\n", pitch >= width_bytes ? "YES" : "NO");

        /* Fallback alignment calculation comparison */
        size_t fallback_pitch = (width_bytes + 255u) & ~(size_t)255;
        printf("       Fallback 256B pitch: %zu bytes (Diff with cuMemAllocPitch: %td bytes)\n\n",
               fallback_pitch, (ptrdiff_t)pitch - (ptrdiff_t)fallback_pitch);

        if (pfn_cuMemFree(dptr) != CUDA_SUCCESS) {
            printf("[FAIL] %s: cuMemFree failed\n", cases[i].desc);
            failures++;
        }
    }

    if (pfn_cuCtxDestroy(ctx) != CUDA_SUCCESS) {
        printf("[FAIL] cuCtxDestroy failed\n");
        failures++;
    }
    FreeLibrary(cuda);
    printf(">>> T13 AUDIT COMPLETE: %d failure(s) <<<\n", failures);
    return failures ? 1 : 0;
}
