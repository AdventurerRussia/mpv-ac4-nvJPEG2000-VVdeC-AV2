#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <limits.h>

#define MAX_COMPONENTS 4
#define AVERROR(e) (-(e))

typedef uint64_t CUdeviceptr;
typedef int CUresult;
typedef void *CUcontext;

#define CUDA_SUCCESS 0
#define CUDA_ERROR_OUT_OF_MEMORY 2
#define CUDA_ERROR_INVALID_VALUE 1
#define CUDA_ERROR_UNKNOWN 999 /* Asynchronous deferred error simulation */

#define MOCK_VALID_CONTEXT ((CUcontext)(uintptr_t)0xC0FFEE)

typedef struct {
    uint32_t component_width;
    uint32_t component_height;
    uint8_t precision;
    uint8_t sgn;
} nvjpeg2kImageComponentInfo_t;

/* Registry of active allocations to detect leaks, double free, bounds */
typedef struct {
    CUdeviceptr dptr;
    size_t pitch;
    size_t height;
    size_t total_size;
    int is_freed;
} DevAllocEntry;

#define MAX_LOG_ALLOCS 1024

typedef struct {
    int alloc_pitch_calls;
    int alloc_calls;
    int free_calls;
    int alloc_host_calls;
    int free_host_calls;
    int allocation_errors;
    int live_host_allocs;
    
    int fail_at_call_idx;     /* Fail when total alloc calls == fail_at_call_idx */
    int current_call_idx;
    int failure_code;          /* Error code to return on injected failure */
    
    int disable_memalloc_pitch; /* Force fallback to MemAlloc */
    
    CUcontext current_ctx;
    
    uint64_t next_dev_ptr;
    DevAllocEntry allocs[MAX_LOG_ALLOCS];
    int num_allocs;
} AdvancedMockState;

static AdvancedMockState g_state;

static void mock_reset(void)
{
    memset(&g_state, 0, sizeof(g_state));
    g_state.current_ctx = MOCK_VALID_CONTEXT;
    g_state.next_dev_ptr = 0x1000;
}

static CUresult mock_MemAllocPitch(CUdeviceptr *dptr, size_t *pitch, size_t width, size_t height, unsigned int align)
{
    g_state.current_call_idx++;
    g_state.alloc_pitch_calls++;
    
    if (g_state.current_ctx != MOCK_VALID_CONTEXT) {
        return CUDA_ERROR_INVALID_VALUE; /* T01-16 context check */
    }
    
    if (g_state.disable_memalloc_pitch) {
        return CUDA_ERROR_UNKNOWN;
    }
    
    if (g_state.fail_at_call_idx > 0 && g_state.current_call_idx == g_state.fail_at_call_idx) {
        return g_state.failure_code ? g_state.failure_code : CUDA_ERROR_OUT_OF_MEMORY;
    }
    
    /* Documented rule: ElementSizeBytes must be 4, 8, or 16 */
    if (align != 4 && align != 8 && align != 16) {
        return CUDA_ERROR_INVALID_VALUE;
    }
    
    *pitch = (width + 511u) & ~(size_t)511; /* Align to 512 */
    *dptr = ++g_state.next_dev_ptr;
    
    if (g_state.num_allocs < MAX_LOG_ALLOCS) {
        DevAllocEntry *e = &g_state.allocs[g_state.num_allocs++];
        e->dptr = *dptr;
        e->pitch = *pitch;
        e->height = height;
        e->total_size = (*pitch) * height;
        e->is_freed = 0;
    }
    return CUDA_SUCCESS;
}

static CUresult mock_MemAlloc(CUdeviceptr *dptr, size_t bytesize)
{
    g_state.current_call_idx++;
    g_state.alloc_calls++;
    
    if (g_state.current_ctx != MOCK_VALID_CONTEXT) {
        return CUDA_ERROR_INVALID_VALUE;
    }
    
    if (g_state.fail_at_call_idx > 0 && g_state.current_call_idx == g_state.fail_at_call_idx) {
        return g_state.failure_code ? g_state.failure_code : CUDA_ERROR_OUT_OF_MEMORY;
    }
    
    *dptr = ++g_state.next_dev_ptr;
    if (g_state.num_allocs < MAX_LOG_ALLOCS) {
        DevAllocEntry *e = &g_state.allocs[g_state.num_allocs++];
        e->dptr = *dptr;
        e->pitch = 0;
        e->height = 0;
        e->total_size = bytesize;
        e->is_freed = 0;
    }
    return CUDA_SUCCESS;
}

static CUresult mock_MemFree(CUdeviceptr dptr)
{
    g_state.free_calls++;
    if (!dptr) {
        /* Rule 1-14: never MemFree(0) */
        printf("ERROR: mock_MemFree called with dptr = 0!\n");
        g_state.allocation_errors++;
        return CUDA_ERROR_INVALID_VALUE;
    }
    
    for (int i = 0; i < g_state.num_allocs; i++) {
        if (g_state.allocs[i].dptr == dptr) {
            if (g_state.allocs[i].is_freed) {
                printf("ERROR: Double free of dptr %llu!\n", (unsigned long long)dptr);
                g_state.allocation_errors++;
                return CUDA_ERROR_INVALID_VALUE;
            }
            g_state.allocs[i].is_freed = 1;
            return CUDA_SUCCESS;
        }
    }
    g_state.allocation_errors++;
    return CUDA_ERROR_INVALID_VALUE;
}

static CUresult mock_MemAllocHost(void **pp, size_t bytesize)
{
    g_state.current_call_idx++;
    g_state.alloc_host_calls++;
    if (g_state.fail_at_call_idx > 0 && g_state.current_call_idx == g_state.fail_at_call_idx) {
        return g_state.failure_code ? g_state.failure_code : CUDA_ERROR_OUT_OF_MEMORY;
    }
    /* This allocation model never reads or writes host pixel data. */
    *pp = bytesize ? malloc(1) : NULL;
    if (*pp)
        g_state.live_host_allocs++;
    return *pp ? CUDA_SUCCESS : CUDA_ERROR_OUT_OF_MEMORY;
}

static CUresult mock_MemFreeHost(void *p)
{
    g_state.free_host_calls++;
    if (!p) {
        printf("ERROR: mock_MemFreeHost called with NULL!\n");
        g_state.allocation_errors++;
        return CUDA_ERROR_INVALID_VALUE;
    }
    free(p);
    g_state.live_host_allocs--;
    return CUDA_SUCCESS;
}

typedef struct {
    CUresult (*MemAllocPitch)(CUdeviceptr *, size_t *, size_t, size_t, unsigned int);
    CUresult (*MemAlloc)(CUdeviceptr *, size_t);
    CUresult (*MemFree)(CUdeviceptr);
    CUresult (*MemAllocHost)(void **, size_t);
    CUresult (*MemFreeHost)(void *);
} NVJPEG2KFunctions;

typedef struct {
    NVJPEG2KFunctions fn;
    CUdeviceptr dev_buf[MAX_COMPONENTS];
    size_t dev_buf_size[MAX_COMPONENTS];
    size_t dev_pitch[MAX_COMPONENTS];
    size_t dev_buf_h[MAX_COMPONENTS];
    void *host_buf[MAX_COMPONENTS];
    size_t host_buf_size[MAX_COMPONENTS];
} NVJPEG2KContext;

typedef void AVCodecContext;
#define av_log(...) do {} while(0)

/* Include the EXACT ensure_buffers implementation under test */
static int ensure_buffers(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                          const nvjpeg2kImageComponentInfo_t comp[],
                          uint32_t ncomp, int bpp)
{
    CUdeviceptr new_dev[MAX_COMPONENTS] = { 0 };
    size_t new_pitch[MAX_COMPONENTS] = { 0 };
    size_t new_dev_size[MAX_COMPONENTS] = { 0 };
    size_t new_dev_h[MAX_COMPONENTS] = { 0 };
    void *new_host[MAX_COMPONENTS] = { NULL };
    size_t new_host_size[MAX_COMPONENTS] = { 0 };
    int needs_new_dev[MAX_COMPONENTS] = { 0 };
    int needs_new_host[MAX_COMPONENTS] = { 0 };
    int ret = 0;

    for (uint32_t c = 0; c < ncomp; c++) {
        uint32_t w = comp[c].component_width;
        uint32_t h = comp[c].component_height;
        size_t width_bytes;
        size_t pitch = 0;
        size_t total = 0;
        size_t needed_host;

        if (!w || !h || (size_t)bpp > SIZE_MAX / w) {
            ret = AVERROR(EINVAL);
            goto fail;
        }
        width_bytes = (size_t)w * (size_t)bpp;
        if (width_bytes > SIZE_MAX / 4) {
            ret = AVERROR(ENOMEM);
            goto fail;
        }

        /* Check if existing dev_buf can be reused */
        if (ctx->dev_buf[c] && width_bytes <= ctx->dev_pitch[c] &&
            (size_t)h <= ctx->dev_buf_h[c]) {
            needs_new_dev[c] = 0;
            pitch = ctx->dev_pitch[c];
        } else {
            CUdeviceptr dev = 0;
            CUresult cr;

            needs_new_dev[c] = 1;
            if (ctx->fn.MemAllocPitch) {
                cr = ctx->fn.MemAllocPitch(&dev, &pitch, width_bytes, h, 4);
                if (cr != CUDA_SUCCESS || !dev || pitch < width_bytes) {
                    if (dev && ctx->fn.MemFree)
                        ctx->fn.MemFree(dev);
                    dev = 0;
                    if (cr == CUDA_ERROR_OUT_OF_MEMORY || cr == CUDA_ERROR_UNKNOWN) {
                        ret = AVERROR(ENOMEM);
                        goto fail;
                    }
                }
            }
            if (!dev) {
                pitch = (width_bytes + 255u) & ~(size_t)255;
                if (pitch < width_bytes || pitch > SIZE_MAX / h) {
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
                total = pitch * (size_t)h;
                if (!ctx->fn.MemAlloc) {
                    ret = AVERROR(ENOSYS);
                    goto fail;
                }
                cr = ctx->fn.MemAlloc(&dev, total);
                if (cr != CUDA_SUCCESS || !dev) {
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
            } else {
                if (pitch > SIZE_MAX / h) {
                    if (ctx->fn.MemFree)
                        ctx->fn.MemFree(dev);
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
                total = pitch * (size_t)h;
            }

            new_dev[c] = dev;
            new_pitch[c] = pitch;
            new_dev_size[c] = total;
            new_dev_h[c] = h;
        }

        /* Check host buffer requirements */
        if (pitch > SIZE_MAX / h) {
            ret = AVERROR(ENOMEM);
            goto fail;
        }
        needed_host = pitch * (size_t)h;

        if (ctx->host_buf[c] && ctx->host_buf_size[c] >= needed_host) {
            needs_new_host[c] = 0;
        } else {
            void *host = NULL;
            CUresult cr;

            needs_new_host[c] = 1;
            if (!ctx->fn.MemAllocHost) {
                ret = AVERROR(ENOSYS);
                goto fail;
            }
            cr = ctx->fn.MemAllocHost(&host, needed_host);
            if (cr != CUDA_SUCCESS || !host) {
                ret = AVERROR(ENOMEM);
                goto fail;
            }
            new_host[c] = host;
            new_host_size[c] = needed_host;
        }
    }

    /* All allocations succeeded! Commit new buffers and free superseded ones. */
    for (uint32_t c = 0; c < ncomp; c++) {
        if (needs_new_dev[c]) {
            if (ctx->dev_buf[c] && ctx->fn.MemFree)
                ctx->fn.MemFree(ctx->dev_buf[c]);
            ctx->dev_buf[c] = new_dev[c];
            ctx->dev_pitch[c] = new_pitch[c];
            ctx->dev_buf_size[c] = new_dev_size[c];
            ctx->dev_buf_h[c] = new_dev_h[c];
        }
        if (needs_new_host[c]) {
            if (ctx->host_buf[c] && ctx->fn.MemFreeHost)
                ctx->fn.MemFreeHost(ctx->host_buf[c]);
            ctx->host_buf[c] = new_host[c];
            ctx->host_buf_size[c] = new_host_size[c];
        }
    }

    /* Free unused components if ncomp decreased */
    for (uint32_t c = ncomp; c < MAX_COMPONENTS; c++) {
        if (ctx->dev_buf[c]) {
            if (ctx->fn.MemFree)
                ctx->fn.MemFree(ctx->dev_buf[c]);
            ctx->dev_buf[c] = 0;
            ctx->dev_buf_size[c] = 0;
            ctx->dev_pitch[c] = 0;
            ctx->dev_buf_h[c] = 0;
        }
        if (ctx->host_buf[c]) {
            if (ctx->fn.MemFreeHost)
                ctx->fn.MemFreeHost(ctx->host_buf[c]);
            ctx->host_buf[c] = NULL;
            ctx->host_buf_size[c] = 0;
        }
    }

    return 0;

fail:
    for (int i = 0; i < MAX_COMPONENTS; i++) {
        if (new_dev[i] && ctx->fn.MemFree)
            ctx->fn.MemFree(new_dev[i]);
        if (new_host[i] && ctx->fn.MemFreeHost)
            ctx->fn.MemFreeHost(new_host[i]);
    }
    return ret;
}

static void free_all_context(NVJPEG2KContext *ctx)
{
    for (int i = 0; i < MAX_COMPONENTS; i++) {
        if (ctx->dev_buf[i]) {
            ctx->fn.MemFree(ctx->dev_buf[i]);
            ctx->dev_buf[i] = 0;
            ctx->dev_buf_size[i] = 0;
            ctx->dev_pitch[i] = 0;
            ctx->dev_buf_h[i] = 0;
        }
        if (ctx->host_buf[i]) {
            ctx->fn.MemFreeHost(ctx->host_buf[i]);
            ctx->host_buf[i] = NULL;
            ctx->host_buf_size[i] = 0;
        }
    }
}

static void init_ctx(NVJPEG2KContext *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->fn.MemAllocPitch = mock_MemAllocPitch;
    ctx->fn.MemAlloc = mock_MemAlloc;
    ctx->fn.MemFree = mock_MemFree;
    ctx->fn.MemAllocHost = mock_MemAllocHost;
    ctx->fn.MemFreeHost = mock_MemFreeHost;
}

int main(void)
{
    printf("=================================================================\n");
    printf("=== T01 Mock Allocation and Reuse Verification Suite         ===\n");
    printf("=================================================================\n");

    NVJPEG2KContext ctx;
    nvjpeg2kImageComponentInfo_t comp[4];
    int failed = 0;

    /* ------------------------------------------------------------------
     * 1-01: 1000 identical frames RGB (3 components, 8-bit)
     * ------------------------------------------------------------------ */
    mock_reset();
    init_ctx(&ctx);
    for (int c = 0; c < 3; c++) {
        comp[c].component_width = 1920;
        comp[c].component_height = 1080;
        comp[c].precision = 8;
    }
    
    int ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret == 0);
    int initial_alloc_pitch = g_state.alloc_pitch_calls;
    int initial_free = g_state.free_calls;
    
    for (int frame = 1; frame < 1000; frame++) {
        ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
        assert(ret == 0);
    }
    int hotpath_allocs = g_state.alloc_pitch_calls - initial_alloc_pitch;
    int hotpath_frees = g_state.free_calls - initial_free;
    printf("[1-01] 1000 RGB frames: hot path allocs = %d, frees = %d -> %s\n",
           hotpath_allocs, hotpath_frees, (hotpath_allocs == 0 && hotpath_frees == 0) ? "PASS" : "FAIL");
    if (hotpath_allocs != 0 || hotpath_frees != 0) failed++;

    /* ------------------------------------------------------------------
     * 1-02: 1000 identical frames RGBA (4 components, 16-bit)
     * ------------------------------------------------------------------ */
    for (int c = 0; c < 4; c++) {
        comp[c].component_width = 1920;
        comp[c].component_height = 1080;
        comp[c].precision = 16;
    }
    ret = ensure_buffers(NULL, &ctx, comp, 4, 2);
    assert(ret == 0);
    initial_alloc_pitch = g_state.alloc_pitch_calls;
    initial_free = g_state.free_calls;
    for (int frame = 1; frame < 1000; frame++) {
        ret = ensure_buffers(NULL, &ctx, comp, 4, 2);
        assert(ret == 0);
    }
    hotpath_allocs = g_state.alloc_pitch_calls - initial_alloc_pitch;
    hotpath_frees = g_state.free_calls - initial_free;
    printf("[1-02] 1000 RGBA 16-bit frames: hot path allocs = %d, frees = %d -> %s\n",
           hotpath_allocs, hotpath_frees, (hotpath_allocs == 0 && hotpath_frees == 0) ? "PASS" : "FAIL");
    if (hotpath_allocs != 0 || hotpath_frees != 0) failed++;

    /* ------------------------------------------------------------------
     * 1-04: Resolution decrease (1920x1080 -> 1280x720)
     * ------------------------------------------------------------------ */
    for (int c = 0; c < 3; c++) {
        comp[c].component_width = 1280;
        comp[c].component_height = 720;
        comp[c].precision = 8;
    }
    int prev_allocs = g_state.alloc_pitch_calls;
    size_t old_pitch = ctx.dev_pitch[0];
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret == 0);
    printf("[1-04] Resolution decrease: new allocs = %d, retained pitch = %zu -> %s\n",
           g_state.alloc_pitch_calls - prev_allocs, ctx.dev_pitch[0],
           (g_state.alloc_pitch_calls == prev_allocs && ctx.dev_pitch[0] == old_pitch) ? "PASS" : "FAIL");
    if (g_state.alloc_pitch_calls != prev_allocs || ctx.dev_pitch[0] != old_pitch) failed++;

    /* ------------------------------------------------------------------
     * 1-05: Same volume, different geometry (1920x1080 -> 1080x1920)
     * Height increases from 1080 to 1920, so buffer MUST be reallocated!
     * ------------------------------------------------------------------ */
    for (int c = 0; c < 3; c++) {
        comp[c].component_width = 1080;
        comp[c].component_height = 1920;
        comp[c].precision = 8;
    }
    prev_allocs = g_state.alloc_pitch_calls;
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret == 0);
    int reallocated = (g_state.alloc_pitch_calls > prev_allocs && ctx.dev_buf_h[0] >= 1920);
    printf("[1-05] Geometry swap (1920x1080 -> 1080x1920, height 1080 < 1920): realloc = %s -> %s\n",
           reallocated ? "YES" : "NO", reallocated ? "PASS" : "FAIL");
    if (!reallocated) failed++;

    /* ------------------------------------------------------------------
     * 1-06: Resolution increase (1080x1920 -> 3840x2160)
     * ------------------------------------------------------------------ */
    for (int c = 0; c < 3; c++) {
        comp[c].component_width = 3840;
        comp[c].component_height = 2160;
        comp[c].precision = 8;
    }
    prev_allocs = g_state.alloc_pitch_calls;
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret == 0);
    printf("[1-06] Resolution increase to 4K: new allocs = %d -> %s\n",
           g_state.alloc_pitch_calls - prev_allocs, (g_state.alloc_pitch_calls > prev_allocs) ? "PASS" : "FAIL");
    if (g_state.alloc_pitch_calls == prev_allocs) failed++;

    /* ------------------------------------------------------------------
     * 1-07 & 1-08: Allocation failure injection (OOM and deferred async error)
     * Old valid buffer must be preserved!
     * ------------------------------------------------------------------ */
    CUdeviceptr saved_dptr = ctx.dev_buf[0];
    size_t saved_pitch = ctx.dev_pitch[0];
    size_t saved_h = ctx.dev_buf_h[0];
    
    /* Attempt growth to 8K with failure */
    for (int c = 0; c < 3; c++) {
        comp[c].component_width = 7680;
        comp[c].component_height = 4320;
        comp[c].precision = 8;
    }
    g_state.fail_at_call_idx = g_state.current_call_idx + 1;
    g_state.failure_code = CUDA_ERROR_OUT_OF_MEMORY;
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret != 0);
    int preserved = (ctx.dev_buf[0] == saved_dptr && ctx.dev_pitch[0] == saved_pitch && ctx.dev_buf_h[0] == saved_h);
    printf("[1-07] OOM error: old buffer preserved = %s -> %s\n",
           preserved ? "YES" : "NO", preserved ? "PASS" : "FAIL");
    if (!preserved) failed++;

    /* Same with deferred async unknown error code */
    g_state.fail_at_call_idx = g_state.current_call_idx + 1;
    g_state.failure_code = CUDA_ERROR_UNKNOWN;
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret != 0);
    preserved = (ctx.dev_buf[0] == saved_dptr && ctx.dev_pitch[0] == saved_pitch && ctx.dev_buf_h[0] == saved_h);
    printf("[1-08] Async deferred error: old buffer preserved = %s -> %s\n",
           preserved ? "YES" : "NO", preserved ? "PASS" : "FAIL");
    if (!preserved) failed++;

    /* ------------------------------------------------------------------
     * 1-09: Fail-point sweep: failure on component 2 of 3
     * ------------------------------------------------------------------ */
    g_state.fail_at_call_idx = g_state.current_call_idx + 3; /* After the first component's device and host allocations */
    g_state.failure_code = CUDA_ERROR_OUT_OF_MEMORY;
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret != 0);
    preserved = (ctx.dev_buf[0] == saved_dptr);
    printf("[1-09] Fail-point sweep (comp 2 failure): old buffers intact = %s -> %s\n",
           preserved ? "YES" : "NO", preserved ? "PASS" : "FAIL");
    if (!preserved) failed++;

    /* ------------------------------------------------------------------
     * 1-10: Fallback MemAlloc when MemAllocPitch unavailable
     * ------------------------------------------------------------------ */
    g_state.fail_at_call_idx = 0;
    ctx.fn.MemAllocPitch = NULL; /* MemAllocPitch symbol absent in driver */
    int prior_alloc_calls = g_state.alloc_calls;
    for (int c = 0; c < 3; c++) {
        comp[c].component_width = 8000;
        comp[c].component_height = 4000;
        comp[c].precision = 8;
    }
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret == 0);
    int fallback_ok = (g_state.alloc_calls - prior_alloc_calls == 3);
    printf("[1-10] Fallback MemAlloc: called %d times -> %s\n",
           g_state.alloc_calls - prior_alloc_calls, fallback_ok ? "PASS" : "FAIL");
    if (!fallback_ok) failed++;
    ctx.fn.MemAllocPitch = mock_MemAllocPitch;

    /* ------------------------------------------------------------------
     * 1-11: Overflow checks (gigantic dimensions)
     * ------------------------------------------------------------------ */
    comp[0].component_width = 65535;
    comp[0].component_height = 65535;
    ret = ensure_buffers(NULL, &ctx, comp, 1, 2);
    /* 65535 * 65535 * 2 = 8.5 GB, should either be handled or safely fail ENOMEM without crash */
    printf("[1-11] Large allocation model diagnostic: ret = %d (not scored)\n", ret);

    /* ------------------------------------------------------------------
     * 1-12: Component count decrease (4 -> 3)
     * ------------------------------------------------------------------ */
    /* Allocate 4 comps */
    for (int c = 0; c < 4; c++) {
        comp[c].component_width = 1920;
        comp[c].component_height = 1080;
        comp[c].precision = 8;
    }
    ret = ensure_buffers(NULL, &ctx, comp, 4, 1);
    assert(ret == 0);
    assert(ctx.dev_buf[3] != 0);
    /* Decrease to 3 comps */
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    assert(ret == 0);
    int comp4_freed = (ctx.dev_buf[3] == 0 && ctx.host_buf[3] == NULL);
    printf("[1-12] Component count 4 -> 3: 4th component cleanly freed = %s -> %s\n",
           comp4_freed ? "YES" : "NO", comp4_freed ? "PASS" : "FAIL");
    if (!comp4_freed) failed++;

    /* ------------------------------------------------------------------
     * 1-14: Clean close / double free / null free prevention
     * ------------------------------------------------------------------ */
    free_all_context(&ctx);
    int all_cleared = g_state.live_host_allocs == 0 && g_state.allocation_errors == 0;
    for (int c = 0; c < MAX_COMPONENTS; c++) {
        all_cleared &= !ctx.dev_buf[c] && !ctx.dev_buf_size[c] && !ctx.dev_pitch[c] &&
                       !ctx.dev_buf_h[c] && !ctx.host_buf[c] && !ctx.host_buf_size[c];
    }
    for (int c = 0; c < g_state.num_allocs; c++)
        all_cleared &= g_state.allocs[c].is_freed;
    printf("[1-14] Clean close: all fields zeroed = %s -> %s\n",
           all_cleared ? "YES" : "NO", all_cleared ? "PASS" : "FAIL");
    if (!all_cleared) failed++;

    /* ------------------------------------------------------------------
     * 1-16: Context validation check
     * ------------------------------------------------------------------ */
    g_state.current_ctx = (CUcontext)0xBAD;
    ret = ensure_buffers(NULL, &ctx, comp, 3, 1);
    printf("[1-16] Invalid context rejected: ret = %d -> %s\n",
           ret, ret != 0 ? "PASS" : "FAIL");
    if (ret == 0) failed++;
    g_state.current_ctx = MOCK_VALID_CONTEXT;

    /* ------------------------------------------------------------------
     * Final report
     * ------------------------------------------------------------------ */
    printf("=================================================================\n");
    if (failed == 0) {
        printf(">>> ALL T01 AUDIT TESTS COMPLETED SUCCESSFULLY (0 FAILS) <<<\n");
    } else {
        printf(">>> T01 AUDIT FAILED WITH %d FAILURES <<<\n", failed);
    }
    printf("=================================================================\n");

    return failed;
}
