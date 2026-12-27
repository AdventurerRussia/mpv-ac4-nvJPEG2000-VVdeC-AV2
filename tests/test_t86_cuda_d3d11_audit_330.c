/*
 * T86: Behavioral fault-injection tests for v3.3.0 CUDA-D3D11 interop audit
 * (C4: cuda_d3d11_init checks cuDeviceGet/cuCtxCreate/cuMemcpy2DAsync/
 *      cuStreamSynchronize,
 *  C5: prepare_xyz12_to_rgba64 and cuda_ext_d3d11_init clean up partial
 *      allocations on failure,
 *  C6: mapper_map validates dimensions/kernel/array/src pointers/stride for
 *      both XYZ12 and non-XYZ12 paths).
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
typedef int HRESULT;
typedef int DXGI_FORMAT;

#define CUDA_SUCCESS 0
#define CUDA_FAILURE 999
#define CU_CTX_SCHED_BLOCKING_SYNC 4
#define CU_D3D11_DEVICE_LIST_ALL 1
#define CU_MEMORYTYPE_DEVICE 2
#define CU_MEMORYTYPE_ARRAY 3
#define CU_GRAPHICS_REGISTER_FLAGS_NONE 0
#define DXGI_FORMAT_UNKNOWN 0
#define DXGI_FORMAT_R8_UNORM 61
#define D3D11_USAGE_DEFAULT 0
#define D3D11_BIND_SHADER_RESOURCE 8
#define D3D11_RESOURCE_MISC_SHARED 2
#define S_OK 0
#define FAILED(hr) ((hr) < 0)

#define MP_ERR(ctx, ...) do { (void)(ctx); } while (0)
#define MP_VERBOSE(ctx, ...) do { (void)(ctx); } while (0)
#define MP_WARN(ctx, ...) do { (void)(ctx); } while (0)
#define talloc_free(p) free(p)
#define talloc_zero_ptrtype(ctx, p) calloc(1, sizeof(*(p)))

typedef struct ID3D11Device ID3D11Device;
typedef struct ID3D11Texture2D ID3D11Texture2D;
typedef struct ID3D11Resource ID3D11Resource;
typedef struct D3D11_SAMPLE_DESC { unsigned Count, Quality; } D3D11_SAMPLE_DESC;
typedef struct D3D11_TEXTURE2D_DESC {
    unsigned Width, Height, MipLevels, ArraySize;
    DXGI_FORMAT Format;
    D3D11_SAMPLE_DESC SampleDesc;
    int Usage;
    unsigned BindFlags, CPUAccessFlags, MiscFlags;
} D3D11_TEXTURE2D_DESC;

static int g_d3d_release_calls = 0;
static int g_tex_free_calls = 0;
static int g_unload_calls = 0;
static int g_alloc_calls = 0;
static int g_launch_calls = 0;
static int g_memcpy_calls = 0;
static int g_signal_calls = 0;
static int g_unref_calls = 0;
static bool g_fail_getfn = false;
static bool g_fail_alloc = false;
static bool g_fail_reg = false;

static void ID3D11Device_Release(ID3D11Device *d) { (void)d; g_d3d_release_calls++; }
static void ID3D11Texture2D_Release(ID3D11Texture2D *t) { (void)t; }
static void ID3D11Resource_Release(ID3D11Resource *r) { (void)r; }
static HRESULT ID3D11Device_CreateTexture2D(ID3D11Device *d, const D3D11_TEXTURE2D_DESC *desc,
                                            const void *init, ID3D11Texture2D **out)
{
    (void)d; (void)desc; (void)init;
    *out = (ID3D11Texture2D *)(uintptr_t)0x5678;
    return S_OK;
}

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
static DXGI_FORMAT ra_d3d11_get_format(const struct ra_format *f) { (void)f; return DXGI_FORMAT_R8_UNORM; }
static struct ra_tex g_fake_tex;
static struct ra_tex *ra_d3d11_wrap_tex(void *ra, ID3D11Resource *r)
{ (void)ra; (void)r; return &g_fake_tex; }
static ID3D11Resource *ra_d3d11_get_raw_tex(void *ra, struct ra_tex *t, int *s)
{ (void)ra; (void)t; (void)s; return (ID3D11Resource *)(uintptr_t)0x9ABC; }
static void ra_tex_free(void *ra, struct ra_tex **t)
{
    (void)ra;
    if (t && *t) {
        g_tex_free_calls++;
        *t = NULL;
    }
}
static const char *mp_imgfmt_to_name(int f) { (void)f; return "rgba64"; }
static void mp_image_unrefp(struct mp_image **img) { if (img && *img) { g_unref_calls++; *img = NULL; } }
static int mp_image_plane_w(const struct mp_image *m, int n) { (void)m; (void)n; return 16; }
static int mp_image_plane_h(const struct mp_image *m, int n) { (void)m; (void)n; return 16; }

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
    void *ra;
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

struct ext_d3d11 {
    CUgraphicsResource cu_res;
    bool mapped;
};

static void cuda_ext_d3d11_uninit(const struct ra_hwdec_mapper *m, int n, bool c)
{ (void)m; (void)n; (void)c; }
static bool cuda_ext_d3d11_wait(const struct ra_hwdec_mapper *m, int n)
{ (void)m; (void)n; return true; }
static bool cuda_ext_d3d11_signal(const struct ra_hwdec_mapper *m, int n)
{ (void)m; (void)n; g_signal_calls++; return true; }

#include "cuda_d3d11_audit_330_under_test.inc"

static CUresult fake_load(CUmodule *m, const void *p) { (void)p; *m = (CUmodule)(uintptr_t)1; return CUDA_SUCCESS; }
static CUresult fake_getfn(CUfunction *f, CUmodule m, const char *n)
{
    (void)m; (void)n;
    if (g_fail_getfn) return CUDA_FAILURE;
    *f = (CUfunction)(uintptr_t)2;
    return CUDA_SUCCESS;
}
static CUresult fake_alloc(CUdeviceptr *d, size_t sz)
{
    g_alloc_calls++;
    (void)sz;
    if (g_fail_alloc) return CUDA_FAILURE;
    *d = (CUdeviceptr)0x10000;
    return CUDA_SUCCESS;
}
static CUresult fake_unload(CUmodule m) { (void)m; g_unload_calls++; return CUDA_SUCCESS; }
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
static CUresult fake_sync(void *s) { (void)s; return CUDA_SUCCESS; }
static CUresult fake_get_devs(unsigned int *cnt, CUdevice *dev, unsigned int max,
                              ID3D11Device *d, int list)
{ (void)max; (void)d; (void)list; *cnt = 1; *dev = 0; return CUDA_SUCCESS; }
static CUresult fake_reg(CUgraphicsResource *r, void *res, unsigned int flags)
{
    (void)res; (void)flags;
    if (g_fail_reg) return CUDA_FAILURE;
    *r = (CUgraphicsResource)(uintptr_t)0xDEAD;
    return CUDA_SUCCESS;
}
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

static int g_pass = 0, g_fail = 0;
static void check(int cond, const char *id, const char *desc)
{
    if (cond) { printf("[PASS] %s: %s\n", id, desc); g_pass++; }
    else { printf("[FAIL] %s: %s\n", id, desc); g_fail++; }
    fflush(stdout);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    /* C4: cuda_d3d11_init checks cuDeviceGet/cuCtxCreate/cuMemcpy2DAsync/cuStreamSynchronize */
    {
        struct ra_ctx rctx = { .ra = (void *)(uintptr_t)1 };
        const char *names[4] = { "cuDeviceGet", "cuCtxCreate", "cuMemcpy2DAsync", "cuStreamSynchronize" };
        for (int i = 0; i < 4; i++) {
            CudaFunctions cu = full_cu();
            if (i == 0) cu.cuDeviceGet = NULL;
            if (i == 1) cu.cuCtxCreate = NULL;
            if (i == 2) cu.cuMemcpy2DAsync = NULL;
            if (i == 3) cu.cuStreamSynchronize = NULL;
            struct cuda_hw_priv hp = { .cu = &cu };
            struct ra_hwdec hw = { .priv = &hp, .ra_ctx = &rctx };
            g_d3d_release_calls = 0;
            bool ok = cuda_d3d11_init(&hw);
            char id[16], desc[128];
            snprintf(id, sizeof(id), "C4%c", 'a' + i);
            snprintf(desc, sizeof(desc), "cuda_d3d11_init rejects NULL %s", names[i]);
            check(!ok && g_d3d_release_calls == 1, id, desc);
        }
    }

    /* C5a: prepare_xyz12_to_rgba64 unloads module when cuModuleGetFunction fails */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = { .cu = &cu };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = { 0 };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 } };
        g_fail_getfn = true;
        g_fail_alloc = false;
        g_unload_calls = 0;
        int rc = prepare_xyz12_to_rgba64(&m);
        g_fail_getfn = false;
        check(rc < 0 && g_unload_calls == 1 && !mp.xyz12_module && !mp.xyz12_kernel,
              "C5a", "prepare_xyz12_to_rgba64 cleans up module on GetFunction failure");
    }

    /* C5b: prepare_xyz12_to_rgba64 unloads module when cuMemAlloc fails */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = { .cu = &cu };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = { 0 };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 } };
        g_fail_getfn = false;
        g_fail_alloc = true;
        g_unload_calls = 0;
        int rc = prepare_xyz12_to_rgba64(&m);
        g_fail_alloc = false;
        check(rc < 0 && g_unload_calls == 1 && !mp.xyz12_module && !mp.xyz12_kernel,
              "C5b", "prepare_xyz12_to_rgba64 cleans up module/kernel on MemAlloc failure");
    }

    /* C5c: cuda_ext_d3d11_init frees mapper->tex[n] on registration failure */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = { .cu = &cu };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = { 0 };
        struct ra_hwdec_mapper m = { .owner = &hw, .ra = (void *)(uintptr_t)1, .priv = &mp };
        struct ra_format fmt = { .pixel_size = 1 };
        g_fail_reg = true;
        g_tex_free_calls = 0;
        bool ok = cuda_ext_d3d11_init(&m, &fmt, 0);
        g_fail_reg = false;
        check(!ok && g_tex_free_calls == 1 && !m.tex[0] && !mp.ext[0],
              "C5c", "cuda_ext_d3d11_init frees wrapped texture on register failure");
    }

    /* C6a: mapper_map xyz12 rejects NULL kernel/array and unmaps */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = {
            .cu = &cu, .do_full_sync = true,
            .ext_wait = cuda_ext_d3d11_wait, .ext_signal = cuda_ext_d3d11_signal
        };
        struct ra_hwdec hw = { .priv = &hp };
        struct cuda_mapper_priv mp = {
            .xyz12_to_rgba64 = true,
            .xyz12_buffer = (CUdeviceptr)0x10000,
            .xyz12_buffer_size = 16 * 8 * 16,
            .xyz12_kernel = NULL,
            .cu_array = { (CUarray)(uintptr_t)3 },
        };
        struct mp_image src = { .num_planes = 1, .planes = { (uint8_t *)(uintptr_t)0x20000 }, .stride = { 96 } };
        struct ra_hwdec_mapper m = { .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 }, .src = &src };
        g_launch_calls = 0;
        g_signal_calls = 0;
        int rc = mapper_map(&m);
        check(rc < 0 && g_launch_calls == 0 && g_signal_calls == 1,
              "C6a", "mapper_map xyz12 rejects NULL kernel and calls ext_signal");
    }

    /* C6b: mapper_map non-xyz12 rejects negative src stride and calls ext_signal */
    {
        CudaFunctions cu = full_cu();
        struct cuda_hw_priv hp = {
            .cu = &cu, .do_full_sync = true,
            .ext_wait = cuda_ext_d3d11_wait, .ext_signal = cuda_ext_d3d11_signal
        };
        struct ra_hwdec hw = { .priv = &hp };
        struct ra_format fmt = { .pixel_size = 1 };
        struct ra_tex tex = { .params = { .format = &fmt } };
        struct cuda_mapper_priv mp = {
            .layout = { .num_planes = 1 },
            .cu_array = { (CUarray)(uintptr_t)3 },
        };
        struct mp_image src = { .num_planes = 1, .planes = { (uint8_t *)(uintptr_t)0x20000 }, .stride = { -16 } };
        struct ra_hwdec_mapper m = {
            .owner = &hw, .priv = &mp, .dst_params = { 16, 16, 0 }, .src = &src, .tex = { &tex }
        };
        g_memcpy_calls = 0;
        g_signal_calls = 0;
        int rc = mapper_map(&m);
        check(rc < 0 && g_memcpy_calls == 0 && g_signal_calls == 1,
              "C6b", "mapper_map non-xyz12 rejects negative src stride and calls ext_signal");
    }

    printf("T86 summary: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
