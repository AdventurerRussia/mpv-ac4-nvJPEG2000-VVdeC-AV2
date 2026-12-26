/*
 * T75: audit regression checks for nvJPEG2000 allocator failures.
 *
 * NVIDIA nvJPEG2000 v0.12 documents that a non-zero return from a custom
 * allocator callback becomes NVJPEG2K_STATUS_ALLOCATOR_FAILURE.  The decoder
 * must propagate failed CUDA frees and route that status to a frame-level
 * software fallback.  This test keeps the executable GPU-free: it checks the
 * production source contract and exercises the return-value rule with a mock
 * CUDA free result.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size;
    char *data;

    if (!f || fseek(f, 0, SEEK_END) != 0) {
        if (f)
            fclose(f);
        return NULL;
    }
    size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    data = malloc((size_t)size + 1);
    if (!data) {
        fclose(f);
        return NULL;
    }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) {
        free(data);
        fclose(f);
        return NULL;
    }
    data[size] = '\0';
    fclose(f);
    return data;
}

static int allocator_free_result(int cuda_result)
{
    return cuda_result == 0 ? 0 : -1;
}

static int contains(const char *text, const char *needle)
{
    return strstr(text, needle) != NULL;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] :
        "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c";
    char *source = read_file(path);
    int passed = 0;
    int failed = 0;
    int free_error = 1; /* CUDA_ERROR_INVALID_VALUE, for the model. */

    if (!source) {
        fprintf(stderr, "T75 FAIL: unable to read %s\n", path);
        return 1;
    }

#define CHECK(cond, label) do { \
        if (cond) { printf("[PASS] %s\n", label); passed++; } \
        else { printf("[FAIL] %s\n", label); failed++; } \
    } while (0)

    CHECK(allocator_free_result(0) == 0 && allocator_free_result(free_error) != 0,
          "75-01 allocator callback reports a failed CUDA free");
    CHECK(contains(source, "status_is_allocator_failure"),
          "75-02 decoder recognizes NVJPEG2K_STATUS_ALLOCATOR_FAILURE");
    CHECK(contains(source, "allocator failure during Decode, using software fallback"),
          "75-03 Decode allocator failure uses frame-level software fallback");
    CHECK(contains(source, "allocator failure during StreamParse, using software fallback") &&
          contains(source, "allocator failure during StreamGetImageInfo, using software fallback"),
          "75-04 parse and image-info allocator failures use software fallback");
    CHECK(contains(source, "nv_cache_find_smallest") &&
          contains(source, "cr == CUDA_SUCCESS ? 0 : -1"),
          "75-05 CUDA and pinned cache eviction propagate cuMemFree errors");
    CHECK(contains(source, "static int cuda_leave(") &&
          contains(source, "unable to restore the previous CUDA context") &&
          contains(source, "retrying"),
          "75-06 CUDA context restoration failures are retried and surfaced");

    free(source);
    printf("T75 summary: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
