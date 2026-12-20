/* Execute the production D3D11 mapper functions with injected CUDA results.
 * test_cuda_d3d11_faults.ps1 extracts the functions from the working source;
 * this is a CPU-only state/ownership test, not a graphics driver test. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef int CUresult;
typedef void *CUgraphicsResource;
typedef void *CUarray;
#define CUDA_SUCCESS 0
#define CUDA_FAILURE 999

typedef struct CudaFunctions {
    CUresult (*cuGraphicsMapResources)(unsigned int, CUgraphicsResource *, void *);
    CUresult (*cuGraphicsUnmapResources)(unsigned int, CUgraphicsResource *, void *);
    CUresult (*cuGraphicsSubResourceGetMappedArray)(CUarray *, CUgraphicsResource,
                                                    unsigned int, unsigned int);
    CUresult (*cuGraphicsUnregisterResource)(CUgraphicsResource);
} CudaFunctions;
struct cuda_hw_priv { CudaFunctions *cu; };
struct cuda_mapper_priv { CUarray cu_array[4]; void *ext[4]; };
struct ra_hwdec { void *priv; };
struct ra_hwdec_mapper { struct ra_hwdec *owner; void *priv; };
static int check_cu(const struct ra_hwdec *owner, CUresult r, const char *name)
{
    (void)owner; (void)name;
    return r == CUDA_SUCCESS ? 0 : -1;
}
#define CHECK_CU(x) check_cu((mapper)->owner, (x), #x)
#define talloc_free(p) free(p)

#include "cuda_d3d11_under_test.inc"

static int map_calls, unmap_calls, array_calls, unregister_calls;
static int map_result, array_result, unmap_result;
static CUresult fake_map(unsigned int n, CUgraphicsResource *r, void *stream)
{
    assert(n == 1 && *r && !stream);
    map_calls++;
    return map_result;
}
static CUresult fake_unmap(unsigned int n, CUgraphicsResource *r, void *stream)
{
    assert(n == 1 && *r && !stream);
    unmap_calls++;
    return unmap_result;
}
static CUresult fake_array(CUarray *out, CUgraphicsResource r, unsigned int a,
                           unsigned int b)
{
    assert(r && a == 0 && b == 0);
    array_calls++;
    if (array_result == CUDA_SUCCESS)
        *out = (void *)2;
    return array_result;
}
static CUresult fake_unregister(CUgraphicsResource r)
{
    assert(r);
    unregister_calls++;
    return CUDA_SUCCESS;
}
static CudaFunctions functions = {fake_map, fake_unmap, fake_array, fake_unregister};
static struct cuda_hw_priv owner_private = {&functions};
static struct ra_hwdec owner = {&owner_private};
static struct cuda_mapper_priv private;
static struct ra_hwdec_mapper mapper = {&owner, &private};

static struct ext_d3d11 *reset(void)
{
    map_calls = unmap_calls = array_calls = unregister_calls = 0;
    map_result = array_result = unmap_result = CUDA_SUCCESS;
    private.cu_array[0] = NULL;
    struct ext_d3d11 *state = calloc(1, sizeof(*state));
    assert(state);
    state->cu_res = (void *)1;
    private.ext[0] = state;
    return state;
}
static void cleanup(bool current)
{
    cuda_ext_d3d11_uninit(&mapper, 0, current);
    assert(!private.ext[0] && !private.cu_array[0]);
}

int main(void)
{
    struct ext_d3d11 *state = reset();
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    assert(state->mapped && private.cu_array[0] && map_calls == 1 && array_calls == 1);
    assert(cuda_ext_d3d11_signal(&mapper, 0));
    assert(!state->mapped && !private.cu_array[0] && unmap_calls == 1);
    cleanup(true);
    assert(unregister_calls == 1);

    state = reset();
    map_result = CUDA_FAILURE;
    assert(!cuda_ext_d3d11_wait(&mapper, 0));
    assert(!state->mapped && !array_calls && !unmap_calls);
    cleanup(true);
    assert(unregister_calls == 1);

    state = reset();
    map_result = D3D11_CUDA_ALREADY_MAPPED;
    assert(!cuda_ext_d3d11_wait(&mapper, 0));
    assert(state->mapped && !array_calls);
    map_result = CUDA_SUCCESS;
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    assert(state->mapped && unmap_calls == 1 && map_calls == 2);
    cleanup(true);
    assert(unmap_calls == 2 && unregister_calls == 1);

    state = reset();
    array_result = CUDA_FAILURE;
    assert(!cuda_ext_d3d11_wait(&mapper, 0));
    assert(!state->mapped && !private.cu_array[0] && unmap_calls == 1);
    cleanup(true);

    state = reset();
    array_result = CUDA_FAILURE;
    unmap_result = CUDA_FAILURE;
    assert(!cuda_ext_d3d11_wait(&mapper, 0));
    assert(state->mapped && !private.cu_array[0] && unmap_calls == 1);
    array_result = CUDA_SUCCESS;
    unmap_result = D3D11_CUDA_NOT_MAPPED;
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    assert(state->mapped && unmap_calls == 2 && map_calls == 2);
    unmap_result = CUDA_SUCCESS;
    cleanup(true);

    state = reset();
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    unmap_result = CUDA_FAILURE;
    assert(!cuda_ext_d3d11_signal(&mapper, 0));
    assert(state->mapped && !private.cu_array[0]);
    unmap_result = CUDA_SUCCESS;
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    assert(state->mapped && unmap_calls == 2);
    cleanup(true);

    state = reset();
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    unmap_result = D3D11_CUDA_NOT_MAPPED;
    assert(!cuda_ext_d3d11_signal(&mapper, 0));
    assert(!state->mapped && !private.cu_array[0]);
    cleanup(true);
    assert(unregister_calls == 1);

    /* A failed teardown unmap must not prevent the unregister attempt.  The
     * fake unregister returns success; real driver recovery is not covered. */
    state = reset();
    assert(cuda_ext_d3d11_wait(&mapper, 0));
    unmap_result = CUDA_FAILURE;
    cleanup(true);
    assert(unmap_calls == 1 && unregister_calls == 1);

    state = reset();
    state->mapped = true;
    private.cu_array[0] = (void *)2;
    cleanup(false);
    assert(!unmap_calls && !unregister_calls);

    puts("CUDA-D3D11 production mapper injected faults: PASS (9 scenarios)");
    return 0;
}
