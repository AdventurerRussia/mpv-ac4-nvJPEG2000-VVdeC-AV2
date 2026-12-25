/*
 * T71: Behavioral fault-injection tests for CUDA-D3D11 interop defects
 * (C1: prepare_xyz12_to_rgba64 missing cuLaunchKernel & dimension/overflow check,
 *  C2: mapper_map xyz12 src_pitch validation,
 *  C3: cuda_d3d11_init missing graphics interop symbol checks).
 *
 * The companion script tests/test_t71_cuda_d3d11_defects.ps1 extracts the
 * production functions from src/mpv/video/out/hwdec/hwdec_cuda.c and
 * hwdec_cuda_d3d11.c into cuda_d3d11_interop_under_test.inc.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int CUresult;
typedef int CUdevice;
typedef void *CUcontext;
typedef void *CUmodule;
typedef void *CUfunction;
typedef void *CUarray;
typedef void *CUgraphicsResource;
typedef uintptr_t CUdeviceptr;

#define CUDA_SUCCESS 0
#define CUDA_FAILURE 999
#define CU_CTX_SCHED_BLOCKING_SYNC 4
#define CU_D3D11_DEVICE_LIST_ALL 1
#define CU_MEMORYTYPE_DEVICE 2
#define CU_MEMORYTYPE_ARRAY 3
#define MP_ERR(ctx, ...) do { (void)(ctx); } while (0)
#define MP_VERBOSE(ctx, ...) do { (void)(ctx); } while (0)
#define MP_WARN(ctx, ...) do { (void)(ctx); } while (0)
#define talloc_free(p) free(p)

typedef struct ID3D11Device ID3D11Device;
static int g_d3d_release_calls = 0;
static void ID3D11Device_Release(ID3D11Device *d) { (void)d; g_d3d_release_calls++; }

typedef struct CUDA_MEMCPY2D {
    int srcMemoryType;
    CUdeviceptr srcDevice;
    size_t srcPitch;
    size_t srcY;
    int dstMemoryType;
    CUarray dstArray;
    size_t WidthInBytes;
    size_t Height;
} CUDA_MEMCPY2D;

typedef struct CudaFunctions {
    CUresult (*cuModuleLoadData)(CUmodule *, const void *);
    CUresult (*cuModuleGetFunction)(CUfunction *, CUmodule, const char *);
    CUresult (*cuMemAlloc)(CUdeviceptr *, size_t);
    CUresult (*cuModuleUnload)(CUmodule);
    CUresult (*cuMemFree)(CUdeviceptr);
    CUresult (*cuLaunchKernel)(CUfunction, unsigned, unsigned, unsigned,
                               unsigned, unsigned, unsigned, unsigned,
                               void *, void **, void **);
    CUresult (*cuCtxPushCurrent)(CUcontext);
    CUresult (*cuCtxPopCurrent)(CUcontext *);
    CUresult (*cuMemcpy2DAsync)(const CUDA_MEMCPY2D *, void *);
    CUresult (*cuStreamSynchronize)(void *);
    CUresult (*cuD3D11GetDevices)(unsigned int *, CUdevice *, unsigned int,
                                  ID3D11Device *, int);
    CUresult (*cuGraphicsD3D11RegisterResource)(CUgraphicsResource *, void *, unsigned int);
    CUresult (*cuGraphicsUnregisterResource)(CUgraphicsResource);
    CUresult (*cuGraphicsMapResources)(unsigned int, CUgraphicsResource *, void *);
    CUresult (*cuGraphicsUnmapResources)(unsigned int, CUgraphicsResource *, void *);
    CUresult (*cuGraphicsSubResourceGetMappedArray)(CUarray *, CUgraphicsResource,
                                                    unsigned int, unsigned int);
    CUresult (*cuDeviceGet)(CUdevice *, int);
    CUresult (*cuCtxCreate)(CUcontext *, unsigned int, CUdevice);
} CudaFunctions;

struct ra_format { size_t pixel_size; };
struct mp_image_params { int w, h, imgfmt; };
struct mp_image {
    int num_planes;
    uint8_t *planes[4];
    ptrdiff_t stride[4];
};
struct ra_tex_params { const struct ra_format *format; };
struct ra_tex { struct ra_tex_params params; };
struct ra_ctx { void *ra; };
struct ra_hwdec {
    void *priv;
    struct ra_ctx *ra_ctx;
    void *global;
};
struct cuda_opts { int cuda_device; };
static int g_cuda_conf = 0;
#define cuda_conf g_cuda_conf
static struct cuda_opts *mp_get_config_group(void *t, void *g, const void *c)
{
    (void)t; (void)g; (void)c;
    struct cuda_opts *o = calloc(1, sizeof(*o));
    o->cuda_device = -1;
    return o;
}
static ID3D11Device *ra_d3d11_get_device(void *ra) { (void)ra; return (ID3D11Device *)(uintptr_t)0x1234; }
static const char *mp_imgfmt_to_name(int f) { (void)f; return "rgba64"; }
static int g_unref_calls = 0;
static void mp_image_unrefp(struct mp_image **img) { if (img && *img) { g_unref_calls++; *img = NULL; } }
static int mp_image_plane_w(const struct mp_image *m, int n) { (void)m; (void)n; return 16; }
static int mp_image_plane_h(const struct mp_image *m, int n) { (void)m; (void)n; return 16; }

struct ra_hwdec_mapper;
struct cuda_hw_priv {
    CudaFunctions *cu;
    CUcontext display_ctx;
    CUcontext decode_ctx;
    bool do_full_sync;
    bool (*ext_init)(struct ra_hwdec_mapper *, const struct ra_format *, int);
    void (*ext_uninit)(const struct ra_hwdec_mapper *, int, bool);
    bool (*ext_wait)(const struct ra_hwdec_mapper *, int);
    bool (*ext_signal)(const struct ra_hwdec_mapper *, int);
};
struct cuda_mapper_priv {
    struct mp_image layout;
    CUarray cu_array[4];
    CUdeviceptr xyz12_buffer;
    size_t xyz12_buffer_size;
    CUmodule xyz12_module;
    CUfunction xyz12_kernel;
    bool xyz12_to_rgba64;
    CUcontext display_ctx;
    void *ext[4];
};
struct ra_hwdec_mapper {
    struct ra_hwdec *owner;
    void *priv;
    struct mp_image_params dst_params;
    struct mp_image *src;
    struct ra_tex *tex[4];
};

static int check_cu(const struct ra_hwdec *hw, CUresult err, const char *func)
{
    (void)hw; (void)func;
    return err == CUDA_SUCCESS ? 0 : -1;
}
#define CHECK_CU(x) check_cu((mapper)->owner, (x), #x)

/* Stubs required for extracting cuda_d3d11_init */
static bool cuda_ext_d3d11_init(struct ra_hwdec_mapper *m, const struct ra_format *f, int n)
{ (void)m; (void)f; (void)n; return true; }
static void cuda_ext_d3d11_uninit(const struct ra_hwdec_mapper *m, int n, bool c)
{ (void)m; (void)n; (void)c; }
static bool cuda_ext_d3d11_wait(const struct ra_hwdec_mapper *m, int n)
{ (void)m; (void)n; return true; }
static bool cuda_ext_d3d11_signal(const struct ra_hwdec_mapper *m, int n)
{ (void)m; (void)n; return true; }

#include "cuda_d3d11_interop_under_test.inc"

static int g_alloc_calls = 0;
static int g_launch_calls = 0;
static int g_memcpy_calls = 0;
static int g_sync_calls = 0;

static CUresult fake_load(CUmodule *m, const void *p) { (void)p; *m = (CUmodule)(uintptr_t)1; return CUDA_SUCCESS; }
static CUresult fake_getfn(CUfunction *f, CUmodule m, const char *n) { (void)m; (void)n; *f = (CUfunction)(uintptr_t)2; return CUDA_SUCCESS; }
static CUresult fake_alloc(CUdeviceptr *d, size_t sz) { g_alloc_calls++; (void)sz; *d = (CUdeviceptr)0x10000; return CUDA_SUCCESS; }
static CUresult fake_unload(CUmodule m) { (void)m; return CUDA_SUCCESS; }
static CUresult fake_free(CUdeviceptr d) { (void)d; return CUDA_SUCCESS; }
static CUresult fake_launch(CUfunction f, unsigned gx, unsigned gy, unsigned gz,
                            unsigned bx, unsigned by, unsigned bz, unsigned sm,
                            void *st, void **params, void **extra)
{
    (void)f; (void)gx; (void)gy; (void)gz; (void)bx; (void)by; (void)bz;
    (void)sm; (void)st; (void)params; (void)extra;
    g_launch_calls++;
    return CUDA_SUCCESS;
}
static CUresult fake_push(CUcontext c) { (void)c; return CUDA_SUCCESS; }
static CUresult fake_pop(CUcontext *c) { if (c) *c = NULL; return CUDA_SUCCESS; }
static CUresult fake_memcpy2d(const CUDA_MEMCPY2D *c, void *s) { (void)c; (void)s; g_memcpy_calls++; return CUDA_SUCCESS; }
static CUresult fake_sync(void *s) { (void)s; g_sync_calls++; return CUDA_SUCCESS; }
static CUresult fake_get_devs(unsigned int *cnt, CUdevice *dev, unsigned int max,
                              ID3D11Device *d, int list)
{
    (void)max; (void)d; (void)list;
    *cnt = 1;
    *dev = 0;
    return CUDA_SUCCESS;
}
static CUresult fake_reg(CUgraphicsResource *r, void *res, unsigned int flags)
{ (void)r; (void)res; (void)flags; return CUDA_SUCCESS; }
static CUresult fake_unreg(CUgraphicsResource r) { (void)r; return CUDA_SUCCESS; }
static CUresult fake_map(unsigned int n, CUgraphicsResource *r, void *s) { (void)n; (void)r; (void)s; return CUDA_SUCCESS; }
static CUresult fake_unmap(unsigned int n, CUgraphicsResource *r, void *s) { (void)n; (void)r; (void)s; return CUDA_SUCCESS; }
static CUresult fake_arr(CUarray *a, CUgraphicsResource r, unsigned int x, unsigned int y)
{ (void)r; (void)x; (void)y; *a = (CUarray)(uintptr_t)3; return CUDA_SUCCESS; }
static CUresult fake_devget(CUdevice *d, int idx) { *d = idx; return CUDA_SUCCESS; }
static CUresult fake_ctx_create(CUcontext *c, unsigned int f, CUdevice d)
{ (void)f; (void)d; *c = (CUcontext)(uintptr_t)4; return CUDA_SUCCESS; }

static CudaFunctions full_cu(void)
{
    CudaFunctions cu = {
        .cuModuleLoadData = fake_load,
        .cuModuleGetFunction = fake_getfn,
        .cuMemAlloc = fake_alloc,
        .cuModuleUnload = fake_unload,
        .cuMemFree = fake_free,
        .cuLaunchKernel = fake_launch,
        .cuCtxPushCurrent = fake_push,
        .cuCtxPopCurrent = fake_pop,
        .cuMemcpy2DAsync = fake_memcpy2d,
        .cuStreamSynchronize = fake_sync,
        .cuD3D11GetDevices = fake_get_devs,
        .cuGraphicsD3D11RegisterResource = fake_reg,
        .cuGraphicsUnregisterResource = fake_unreg,
        .cuGraphicsMapResources = fake_map,
        .cuGraphicsUnmapResources = fake_unmap,
        .cuGraphicsSubResourceGetMappedArray = fake_arr,
        .cuDeviceGet = fake_devget,
        .cuCtxCreate = fake_ctx_create,
    };
    return cu;
}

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

int main(void)
{
    /* C1a: prepare_xyz12_to_rgba64 must reject NULL cuLaunchKernel. */
    {
        CudaFunctions cu = full_cu();
        cu.cuLaunchKernel = NULL;
        struct cuda_hw_priv hp = { .cu = &cu };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = { 0 };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 } };
        g_alloc_calls = 0;
        int rc = prepare_xyz12_to_rgba64(&m);
        check(rc < 0 && g_alloc_calls == 0,
              "C1a", "prepare_xyz12_to_rgba64 rejects NULL cuLaunchKernel");
    }

    /* C1b: prepare_xyz12_to_rgba64 must reject zero/negative dimensions. */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = { .cu = &cu };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = { 0 };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 0, 16, 0 } };
        g_alloc_calls = 0;
        int rc = prepare_xyz12_to_rgba64(&m);
        check(rc < 0 && g_alloc_calls == 0,
              "C1b", "prepare_xyz12_to_rgba64 rejects zero/negative dimensions");
    }

    /* C2a: mapper_map xyz12 rejects too-small src stride. */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = { .cu = &cu, .do_full_sync = true };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = {
            .xyz12_to_rgba64 = true,
            .xyz12_buffer = (CUdeviceptr)0x10000,
            .xyz12_buffer_size = 16 * 8 * 16,
            .xyz12_kernel = (CUfunction)(uintptr_t)2,
        };
        struct mp_image src = { .num_planes = 1, .planes = { (uint8_t *)(uintptr_t)0x20000 }, .stride = { 16 * 6 - 2 } };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 }, .src = &src };
        g_launch_calls = 0;
        int rc = mapper_map(&m);
        check(rc < 0 && g_launch_calls == 0,
              "C2a", "mapper_map xyz12 rejects src->stride[0] < width * 6");
    }

    /* C2b: mapper_map xyz12 rejects negative/odd src stride. */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = { .cu = &cu, .do_full_sync = true };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = {
            .xyz12_to_rgba64 = true,
            .xyz12_buffer = (CUdeviceptr)0x10000,
            .xyz12_buffer_size = 16 * 8 * 16,
            .xyz12_kernel = (CUfunction)(uintptr_t)2,
        };
        struct mp_image src = { .num_planes = 1, .planes = { (uint8_t *)(uintptr_t)0x20000 }, .stride = { -96 } };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 }, .src = &src };
        g_launch_calls = 0;
        int rc = mapper_map(&m);
        check(rc < 0 && g_launch_calls == 0,
              "C2b", "mapper_map xyz12 rejects negative src->stride[0]");

        src.stride[0] = 16 * 6 + 1;
        m.src = &src;
        g_launch_calls = 0;
        rc = mapper_map(&m);
        check(rc < 0 && g_launch_calls == 0,
              "C2c", "mapper_map xyz12 rejects odd src->stride[0] (misaligned u16)");
    }

    /* C3: cuda_d3d11_init must require all graphics interop symbols. */
    {
        const char *names[] = {
            "cuGraphicsUnregisterResource",
            "cuGraphicsMapResources",
            "cuGraphicsUnmapResources",
            "cuGraphicsSubResourceGetMappedArray",
        };
        for (int i = 0; i < 4; i++) {
            CudaFunctions cu = full_cu();
            if (i == 0) cu.cuGraphicsUnregisterResource = NULL;
            if (i == 1) cu.cuGraphicsMapResources = NULL;
            if (i == 2) cu.cuGraphicsUnmapResources = NULL;
            if (i == 3) cu.cuGraphicsSubResourceGetMappedArray = NULL;
            struct cuda_hw_priv hp = { .cu = &cu };
            struct ra_ctx ctx = { .ra = (void *)(uintptr_t)1 };
            struct ra_hwdec hw = { .priv = &hp, .ra_ctx = &ctx };
            bool ok = cuda_d3d11_init(&hw);
            char id[16], msg[128];
            snprintf(id, sizeof(id), "C3%c", 'a' + i);
            snprintf(msg, sizeof(msg), "cuda_d3d11_init rejects NULL %s", names[i]);
            check(!ok, id, msg);
        }
    }

    printf("T71 summary: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
