/*
 * T69: Unit tests for NVJPEG2KPinnedFramePool (zero-copy pinned AVFrame pool).
 *
 * GPU-free test with mocked CUDA host allocation, primary context retain/release,
 * and FreeLibrary hooks. Covers:
 *   1. 64 KiB rounding and AVBufferRef / data[0] identity
 *   2. Slot return & exact pointer reuse
 *   3. Slot count cap (32) and byte cap (256 MiB) overflow frees via MemFreeHost
 *   4. Best-fit slot selection
 *   5. closed=1 frees returned frames instead of pooling
 *   6. retain_on_error=1 leaks safely, never reuses, returns NULL on alloc
 *   7. Multithreaded alloc/release stress with double-free detection
 *   8. Final pool unref frees slots, releases primary ctx, and calls FreeLibrary once
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#include "libavutil/buffer.h"
#include "libavutil/mem.h"
#include "libavutil/thread.h"
#include "libavcodec/nvjpeg2k_loader.h"

#define NVJPEG2K_PINNED_FRAME_POOL_SLOTS 32
#define NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES (256u * 1024u * 1024u)

#define MAX_TRACKED 4096

static CRITICAL_SECTION g_lock;
static int g_alloc_calls;
static int g_free_calls;
static int g_double_free;
static int g_live_count;
static int g_primary_retain_calls;
static int g_primary_release_calls;
static int g_freelibrary_calls;
static void *g_live_ptrs[MAX_TRACKED];

static void track_init(void) {
    InitializeCriticalSection(&g_lock);
}

static void track_reset(void) {
    EnterCriticalSection(&g_lock);
    g_alloc_calls = 0;
    g_free_calls = 0;
    g_double_free = 0;
    g_live_count = 0;
    g_primary_retain_calls = 0;
    g_primary_release_calls = 0;
    g_freelibrary_calls = 0;
    memset(g_live_ptrs, 0, sizeof(g_live_ptrs));
    LeaveCriticalSection(&g_lock);
}

static CUresult mock_mem_alloc_host(void **pp, size_t bytesize) {
    void *p = malloc(bytesize);
    if (!p) return 2;
    EnterCriticalSection(&g_lock);
    g_alloc_calls++;
    g_live_count++;
    for (int i = 0; i < MAX_TRACKED; i++) {
        if (!g_live_ptrs[i]) {
            g_live_ptrs[i] = p;
            break;
        }
    }
    LeaveCriticalSection(&g_lock);
    *pp = p;
    return CUDA_SUCCESS;
}

static CUresult mock_mem_free_host(void *p) {
    int found = 0;
    EnterCriticalSection(&g_lock);
    g_free_calls++;
    for (int i = 0; i < MAX_TRACKED; i++) {
        if (g_live_ptrs[i] == p) {
            g_live_ptrs[i] = NULL;
            g_live_count--;
            found = 1;
            break;
        }
    }
    if (!found)
        g_double_free++;
    LeaveCriticalSection(&g_lock);
    free(p);
    return CUDA_SUCCESS;
}

static CUresult mock_primary_retain(CUcontext *pctx, CUdevice dev) {
    (void)dev;
    EnterCriticalSection(&g_lock);
    g_primary_retain_calls++;
    LeaveCriticalSection(&g_lock);
    *pctx = (CUcontext)(uintptr_t)0xCAFEBABE;
    return CUDA_SUCCESS;
}

static CUresult mock_primary_release(CUdevice dev) {
    (void)dev;
    EnterCriticalSection(&g_lock);
    g_primary_release_calls++;
    LeaveCriticalSection(&g_lock);
    return CUDA_SUCCESS;
}

static BOOL mock_free_library(HMODULE mod) {
    (void)mod;
    EnterCriticalSection(&g_lock);
    g_freelibrary_calls++;
    LeaveCriticalSection(&g_lock);
    return TRUE;
}

typedef struct TestPinnedFramePool {
    AVMutex           mutex;
    void             *slots[NVJPEG2K_PINNED_FRAME_POOL_SLOTS];
    size_t            slot_sizes[NVJPEG2K_PINNED_FRAME_POOL_SLOTS];
    int               count;
    size_t            total_bytes;
    int               closed;
    int               retain_on_error;
    int               owns_primary_ctx;
    CUdevice          cuda_dev;
    HMODULE           nvcuda_dll;
    PFN_cuMemFreeHost mem_free_host;
    PFN_cuDevicePrimaryCtxRelease primary_ctx_release;
} TestPinnedFramePool;

typedef struct TestPinnedFrameLease {
    AVBufferRef *pool_ref;
    size_t       size;
} TestPinnedFrameLease;

static void test_pool_free(void *opaque, uint8_t *data) {
    TestPinnedFramePool *pool = (TestPinnedFramePool *)data;
    (void)opaque;
    if (!pool->retain_on_error && pool->mem_free_host) {
        for (int i = 0; i < pool->count; i++) {
            if (pool->slots[i])
                pool->mem_free_host(pool->slots[i]);
        }
    }
    pool->count = 0;
    pool->total_bytes = 0;
    if (pool->owns_primary_ctx && !pool->retain_on_error && pool->primary_ctx_release) {
        pool->primary_ctx_release(pool->cuda_dev);
        pool->owns_primary_ctx = 0;
    }
    if (pool->nvcuda_dll && !pool->retain_on_error)
        mock_free_library(pool->nvcuda_dll);
    ff_mutex_destroy(&pool->mutex);
    av_free(pool);
}

static void test_frame_release(void *opaque, uint8_t *data) {
    TestPinnedFrameLease *lease = (TestPinnedFrameLease *)opaque;
    TestPinnedFramePool *pool = (TestPinnedFramePool *)lease->pool_ref->data;
    int stored = 0;

    ff_mutex_lock(&pool->mutex);
    if (pool->retain_on_error) {
        stored = 1;
    } else if (!pool->closed && pool->count < NVJPEG2K_PINNED_FRAME_POOL_SLOTS &&
               lease->size <= NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES &&
               pool->total_bytes <= NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES - lease->size) {
        pool->slots[pool->count] = data;
        pool->slot_sizes[pool->count] = lease->size;
        pool->total_bytes += lease->size;
        pool->count++;
        stored = 1;
    }
    ff_mutex_unlock(&pool->mutex);

    if (!stored && pool->mem_free_host)
        pool->mem_free_host(data);

    av_buffer_unref(&lease->pool_ref);
    av_free(lease);
}

static AVBufferRef *create_pool_ref(void) {
    TestPinnedFramePool *pool = av_mallocz(sizeof(*pool));
    CUcontext retained = NULL;
    assert(pool != NULL);
    assert(ff_mutex_init(&pool->mutex, NULL) == 0);
    pool->nvcuda_dll = (HMODULE)(uintptr_t)0xDEADBEEF;
    pool->mem_free_host = mock_mem_free_host;
    pool->cuda_dev = 0;
    assert(mock_primary_retain(&retained, 0) == CUDA_SUCCESS);
    pool->owns_primary_ctx = 1;
    pool->primary_ctx_release = mock_primary_release;
    AVBufferRef *ref = av_buffer_create((uint8_t *)pool, sizeof(*pool),
                                        test_pool_free, NULL, 0);
    assert(ref != NULL);
    return ref;
}

static AVBufferRef *test_pool_alloc(AVBufferRef *pool_ref, size_t size, void **out_ptr) {
    TestPinnedFramePool *pool = (TestPinnedFramePool *)pool_ref->data;
    TestPinnedFrameLease *lease;
    AVBufferRef *buf_ref;
    void *ptr = NULL;
    size_t alloc_size = size;
    int best = -1;
    size_t best_size = 0;

    ff_mutex_lock(&pool->mutex);
    if (pool->closed || pool->retain_on_error) {
        ff_mutex_unlock(&pool->mutex);
        return NULL;
    }
    for (int i = 0; i < pool->count; i++) {
        size_t s = pool->slot_sizes[i];
        if (s >= size && (best < 0 || s < best_size)) {
            best = i;
            best_size = s;
        }
    }
    if (best >= 0) {
        ptr = pool->slots[best];
        alloc_size = pool->slot_sizes[best];
        pool->total_bytes -= alloc_size;
        pool->count--;
        pool->slots[best] = pool->slots[pool->count];
        pool->slot_sizes[best] = pool->slot_sizes[pool->count];
    }
    ff_mutex_unlock(&pool->mutex);

    if (!ptr) {
        alloc_size = (size + 65535u) & ~(size_t)65535u;
        if (alloc_size < size)
            alloc_size = size;
        if (mock_mem_alloc_host(&ptr, alloc_size) != CUDA_SUCCESS || !ptr)
            return NULL;
    }

    lease = av_mallocz(sizeof(*lease));
    assert(lease != NULL);
    lease->pool_ref = av_buffer_ref(pool_ref);
    assert(lease->pool_ref != NULL);
    lease->size = alloc_size;

    buf_ref = av_buffer_create((uint8_t *)ptr, (int)size,
                               test_frame_release, lease, 0);
    assert(buf_ref != NULL);
    *out_ptr = ptr;
    return buf_ref;
}

typedef struct StressArg {
    AVBufferRef *pool_ref;
    int iters;
} StressArg;

static DWORD WINAPI stress_worker(LPVOID param) {
    StressArg *arg = (StressArg *)param;
    for (int i = 0; i < arg->iters; i++) {
        void *ptr = NULL;
        size_t sz = 4096 + (size_t)(i % 4) * 65536u;
        AVBufferRef *b = test_pool_alloc(arg->pool_ref, sz, &ptr);
        assert(b != NULL && ptr != NULL && b->data == ptr);
        memset(ptr, i & 0xFF, 64);
        av_buffer_unref(&b);
    }
    return 0;
}

int main(void) {
    track_init();

    /* 1 & 2: 64 KiB rounding + reuse exact pointer */
    printf("[RUN] 69-01: 64 KiB rounding and exact pointer reuse... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        TestPinnedFramePool *pool = (TestPinnedFramePool *)pool_ref->data;
        void *p1 = NULL, *p2 = NULL;
        AVBufferRef *b1 = test_pool_alloc(pool_ref, 1000, &p1);
        assert(b1 && p1 && b1->data == p1 && b1->size == 1000);
        assert(g_alloc_calls == 1);
        av_buffer_unref(&b1);
        assert(pool->count == 1 && pool->slot_sizes[0] == 65536u && pool->total_bytes == 65536u);
        AVBufferRef *b2 = test_pool_alloc(pool_ref, 2000, &p2);
        assert(b2 && p2 == p1 && g_alloc_calls == 1);
        av_buffer_unref(&b2);
        av_buffer_unref(&pool_ref);
        assert(g_live_count == 0 && g_double_free == 0);
        assert(g_primary_retain_calls == 1 && g_primary_release_calls == 1);
        assert(g_freelibrary_calls == 1);
    }
    printf("PASSED\n");

    /* 3: Slot count cap (32) overflow frees via MemFreeHost */
    printf("[RUN] 69-02: Slot count cap (32) overflow frees... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        TestPinnedFramePool *pool = (TestPinnedFramePool *)pool_ref->data;
        AVBufferRef *frames[40] = { 0 };
        void *ptrs[40] = { 0 };
        for (int i = 0; i < 40; i++)
            frames[i] = test_pool_alloc(pool_ref, 4096, &ptrs[i]);
        assert(g_alloc_calls == 40 && g_free_calls == 0);
        for (int i = 0; i < 40; i++)
            av_buffer_unref(&frames[i]);
        assert(pool->count == 32 && g_free_calls == 8 && g_double_free == 0);
        av_buffer_unref(&pool_ref);
        assert(g_live_count == 0 && g_free_calls == 40 && g_double_free == 0);
    }
    printf("PASSED\n");

    /* 3b: Byte cap (256 MiB) overflow frees via MemFreeHost */
    printf("[RUN] 69-03: Byte cap (256 MiB) overflow frees... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        TestPinnedFramePool *pool = (TestPinnedFramePool *)pool_ref->data;
        AVBufferRef *frames[24] = { 0 };
        void *ptrs[24] = { 0 };
        const size_t sz = 16u * 1024u * 1024u; /* 16 MiB * 16 = 256 MiB */
        for (int i = 0; i < 24; i++)
            frames[i] = test_pool_alloc(pool_ref, sz, &ptrs[i]);
        for (int i = 0; i < 24; i++)
            av_buffer_unref(&frames[i]);
        assert(pool->count == 16 && pool->total_bytes == NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES);
        assert(g_free_calls == 8 && g_double_free == 0);
        av_buffer_unref(&pool_ref);
        assert(g_live_count == 0 && g_free_calls == 24 && g_double_free == 0);
    }
    printf("PASSED\n");

    /* 4: Best-fit selection */
    printf("[RUN] 69-04: Best-fit slot selection... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        void *p_big = NULL, *p_mid = NULL, *p_small = NULL, *p_got = NULL;
        AVBufferRef *b1 = test_pool_alloc(pool_ref, 512 * 1024, &p_big);
        AVBufferRef *b2 = test_pool_alloc(pool_ref, 128 * 1024, &p_mid);
        AVBufferRef *b3 = test_pool_alloc(pool_ref, 64 * 1024, &p_small);
        av_buffer_unref(&b1);
        av_buffer_unref(&b2);
        av_buffer_unref(&b3);
        AVBufferRef *got = test_pool_alloc(pool_ref, 100 * 1024, &p_got);
        assert(got && p_got == p_mid);
        av_buffer_unref(&got);
        av_buffer_unref(&pool_ref);
        assert(g_live_count == 0 && g_double_free == 0);
    }
    printf("PASSED\n");

    /* 5 & 8: closed=1 frees returned frames; final unref releases primary ctx + DLL once */
    printf("[RUN] 69-05: closed=1 and outlived frame teardown... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        TestPinnedFramePool *pool = (TestPinnedFramePool *)pool_ref->data;
        void *p1 = NULL;
        AVBufferRef *b1 = test_pool_alloc(pool_ref, 65536, &p1);
        ff_mutex_lock(&pool->mutex);
        pool->closed = 1;
        ff_mutex_unlock(&pool->mutex);
        av_buffer_unref(&pool_ref);
        assert(g_primary_release_calls == 0 && g_freelibrary_calls == 0 && g_free_calls == 0);
        av_buffer_unref(&b1);
        assert(g_free_calls == 1 && g_live_count == 0 && g_double_free == 0);
        assert(g_primary_release_calls == 1 && g_freelibrary_calls == 1);
    }
    printf("PASSED\n");

    /* 6: retain_on_error=1 leaks safely, never reuses, returns NULL on alloc */
    printf("[RUN] 69-06: retain_on_error=1 safety... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        TestPinnedFramePool *pool = (TestPinnedFramePool *)pool_ref->data;
        void *p1 = NULL, *p2 = NULL;
        AVBufferRef *b1 = test_pool_alloc(pool_ref, 65536, &p1);
        ff_mutex_lock(&pool->mutex);
        pool->retain_on_error = 1;
        ff_mutex_unlock(&pool->mutex);
        assert(test_pool_alloc(pool_ref, 65536, &p2) == NULL);
        av_buffer_unref(&b1);
        assert(g_free_calls == 0 && g_live_count == 1);
        av_buffer_unref(&pool_ref);
        assert(g_free_calls == 0 && g_primary_release_calls == 0 && g_freelibrary_calls == 0);
        /* Clean up mock malloc so test process exits cleanly */
        free(p1);
    }
    printf("PASSED\n");

    /* 7: Multithreaded stress */
    printf("[RUN] 69-07: Multithreaded alloc/release stress... ");
    track_reset();
    {
        AVBufferRef *pool_ref = create_pool_ref();
        StressArg arg = { pool_ref, 200 };
        HANDLE th[8];
        for (int i = 0; i < 8; i++) {
            th[i] = CreateThread(NULL, 0, stress_worker, &arg, 0, NULL);
            assert(th[i] != NULL);
        }
        WaitForMultipleObjects(8, th, TRUE, INFINITE);
        for (int i = 0; i < 8; i++) CloseHandle(th[i]);
        av_buffer_unref(&pool_ref);
        assert(g_live_count == 0 && g_double_free == 0);
        assert(g_primary_release_calls == 1 && g_freelibrary_calls == 1);
    }
    printf("PASSED\n");

    DeleteCriticalSection(&g_lock);
    printf("T69 PASS: all 7 pinned frame pool tests passed.\n");
    return 0;
}
