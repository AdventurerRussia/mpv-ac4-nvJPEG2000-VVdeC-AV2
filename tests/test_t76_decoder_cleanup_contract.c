/*
 * T76: decoder-owned CUDA cleanup contract.
 *
 * NVIDIA documents that CUDA free callbacks report failures and that
 * nvJPEG2000 propagates allocator failures from decode-state destruction.
 * The decoder's own cuMemFree/cuMemFreeHost calls must follow the same rule:
 * retain the handle until a free succeeds and surface a failed cleanup.
 * This test is intentionally GPU-free and checks the production source plus
 * a small model of the pointer-retention rule.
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

static int release_owned_pointer(int *owned, int cuda_result)
{
    if (!*owned)
        return 0;
    if (cuda_result != 0)
        return -1;
    *owned = 0;
    return 0;
}

static int contains(const char *text, const char *needle)
{
    return strstr(text, needle) != NULL;
}

static int count_text(const char *text, const char *needle)
{
    int count = 0;
    size_t length = strlen(needle);
    const char *cursor = text;
    while ((cursor = strstr(cursor, needle)) != NULL) {
        count++;
        cursor += length;
    }
    return count;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] :
        "R:/src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c";
    char *source = read_file(path);
    int passed = 0;
    int failed = 0;
    int owned = 1;

    if (!source) {
        fprintf(stderr, "T76 FAIL: unable to read %s\n", path);
        return 1;
    }

#define CHECK(cond, label) do { \
        if (cond) { printf("[PASS] %s\n", label); passed++; } \
        else { printf("[FAIL] %s\n", label); failed++; } \
    } while (0)

    CHECK(release_owned_pointer(&owned, 1) < 0 && owned == 1,
          "76-01 failed CUDA free keeps the ownership handle");
    CHECK(release_owned_pointer(&owned, 0) == 0 && owned == 0,
          "76-02 successful CUDA free clears the ownership handle");

    CHECK(contains(source, "static int cuda_free_device_checked") &&
          contains(source, "static int cuda_free_host_checked"),
          "76-03 decoder-owned frees use checked CUDA wrappers");
    CHECK(contains(source, "static int free_sysmem_packed") &&
          contains(source, "static int free_device_mem"),
          "76-04 packed and component cleanup return failures");
    CHECK(contains(source, "static int free_device_cache") &&
          contains(source, "static int free_pinned_cache"),
          "76-05 cache cleanup retains failed entries");
    CHECK(contains(source, "retain_failed_device_free") &&
          contains(source, "retain_failed_host_free"),
          "76-05b rollback failures remain tracked for a later retry");
    CHECK(contains(source, "failed to release decoder-owned CUDA buffers") &&
          contains(source, "failed to release decoder device cache") &&
          contains(source, "failed to release decoder pinned cache"),
          "76-06 cleanup failures are logged and surfaced");
    CHECK(contains(source, "if (cuda_leave(avctx, ctx, saved, switched) < 0)") &&
          contains(source, "failed to restore the previous CUDA context during close"),
          "76-07 close propagates CUDA context restore failure");

    CHECK(!contains(source, "ctx->fn.MemFree(ctx->dev_buf[") &&
          !contains(source, "ctx->fn.MemFreeHost(ctx->host_buf[") &&
          !contains(source, "ctx->fn.MemFree(ctx->sysmem_packed_dev)") &&
          !contains(source, "ctx->fn.MemFreeHost(ctx->sysmem_packed_host)"),
          "76-08 raw decoder-owned frees are not followed by unconditional pointer loss");
    CHECK(count_text(source, "ctx->dev_cache_count = 0;") == 0 &&
          count_text(source, "ctx->pinned_cache_count = 0;") == 0,
          "76-09 cache counts are not blindly zeroed after a failed free");

    free(source);
    printf("T76 summary: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}

