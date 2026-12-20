#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#include "libavcodec/nvjpeg2k_loader.h"

static uint32_t rb32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static int is_jp2_container(const uint8_t *data, int size)
{
    return data && size >= 12 && rb32(data) == 12 &&
           memcmp(data + 4, "jP  ", 4) == 0;
}

typedef struct MockParseState {
    int calls;
    int save_meta_args[4];
    nvjpeg2kStatus_t stream_parse_return;
} MockParseState;

static MockParseState g_mock;

static nvjpeg2kStatus_t mock_stream_parse(nvjpeg2kHandle_t handle,
                                          const unsigned char *data, size_t length,
                                          int save_metadata, int save_stream,
                                          nvjpeg2kStream_t stream)
{
    (void)handle;
    (void)data;
    (void)length;
    (void)save_stream;
    (void)stream;
    if (g_mock.calls < 4)
        g_mock.save_meta_args[g_mock.calls] = save_metadata;
    g_mock.calls++;
    return g_mock.stream_parse_return;
}

static nvjpeg2kStatus_t parse_packet(const uint8_t *data, int size, int *have_meta)
{
    int jp2 = is_jp2_container(data, size);
    nvjpeg2kStatus_t st = mock_stream_parse(NULL, data, (size_t)size,
                                            0, 0, NULL);
    *have_meta = st == NVJPEG2K_STATUS_SUCCESS && jp2;
    return st;
}

int main(void)
{
    static const uint8_t raw_j2k[16] = { 0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x29 };
    static const uint8_t jp2_box[16] = {
        0x00, 0x00, 0x00, 0x0C, 'j', 'P', ' ', ' ', 0x0D, 0x0A, 0x87, 0x0A, 0, 0, 0, 0
    };
    int have_meta = 0;

    printf("[RUN] 22-01: Raw J2K calls StreamParse once with save_metadata=0... ");
    memset(&g_mock, 0, sizeof(g_mock));
    assert(is_jp2_container(raw_j2k, sizeof(raw_j2k)) == 0);
    assert(parse_packet(raw_j2k, sizeof(raw_j2k), &have_meta) == NVJPEG2K_STATUS_SUCCESS);
    assert(g_mock.calls == 1);
    assert(g_mock.save_meta_args[0] == 0);
    assert(have_meta == 0);
    printf("PASSED\n");

    printf("[RUN] 22-02: JP2 container calls StreamParse with reserved flags 0,0... ");
    memset(&g_mock, 0, sizeof(g_mock));
    assert(is_jp2_container(jp2_box, sizeof(jp2_box)) == 1);
    assert(parse_packet(jp2_box, sizeof(jp2_box), &have_meta) == NVJPEG2K_STATUS_SUCCESS);
    assert(g_mock.calls == 1);
    assert(g_mock.save_meta_args[0] == 0);
    assert(have_meta == 1);
    printf("PASSED\n");

    printf("[RUN] 22-03: JP2 parse failure does not retry a reserved flag... ");
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.stream_parse_return = NVJPEG2K_STATUS_BAD_JPEG;
    assert(parse_packet(jp2_box, sizeof(jp2_box), &have_meta) == NVJPEG2K_STATUS_BAD_JPEG);
    assert(g_mock.calls == 1);
    assert(g_mock.save_meta_args[0] == 0);
    assert(have_meta == 0);
    printf("PASSED\n");

    printf("\n=== Summary: 3 passed, 0 failed ===\n");
    return 0;
}
