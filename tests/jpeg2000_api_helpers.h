#ifndef JPEG2000_API_TEST_HELPERS_H
#define JPEG2000_API_TEST_HELPERS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"
#include "libavutil/hwcontext.h"
#include "libavutil/imgutils.h"
#include "libavutil/pixdesc.h"
#include "libavutil/sha.h"

#ifdef _WIN32
#include <windows.h>
#endif

#define SAMPLE_DIR "R:/samples/jpeg2000/"
#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static void create_test_cuda_device(AVBufferRef **device)
{
    int ret = av_hwdevice_ctx_create(device, AV_HWDEVICE_TYPE_CUDA, NULL, NULL, 0);
    if (ret >= 0)
        return;
#ifdef _WIN32
    HMODULE driver = LoadLibraryExA("nvcuda.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!driver && GetLastError() == ERROR_MOD_NOT_FOUND) {
        fputs("CUDA driver is unavailable\n", stderr);
        exit(77);
    }
    if (driver) {
        typedef int (WINAPI *InitCuda)(unsigned);
        InitCuda init = (InitCuda)GetProcAddress(driver, "cuInit");
        int status = init ? init(0) : -1;
        FreeLibrary(driver);
        if (status == 100) { /* CUDA_ERROR_NO_DEVICE */
            fputs("No CUDA device found\n", stderr);
            exit(77);
        }
    }
#endif
    fprintf(stderr, "Could not initialize CUDA device: %s\n", av_err2str(ret));
    exit(1);
}

static AVCodecContext *open_decoder(int hardware)
{
    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    CHECK(codec);
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    CHECK(ctx);
    if (hardware)
        create_test_cuda_device(&ctx->hw_device_ctx);
    CHECK(avcodec_open2(ctx, codec, NULL) == 0);
    return ctx;
}

static AVPacket *read_first_packet(const char *path)
{
    AVFormatContext *input = NULL;
    AVPacket *packet = av_packet_alloc();
    CHECK(packet);
    CHECK(avformat_open_input(&input, path, NULL, NULL) == 0);
    CHECK(avformat_find_stream_info(input, NULL) >= 0);
    int stream = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    CHECK(stream >= 0);
    do {
        av_packet_unref(packet);
        CHECK(av_read_frame(input, packet) >= 0);
    } while (packet->stream_index != stream);
    avformat_close_input(&input);
    return packet;
}

static AVFrame *decode_one(AVCodecContext *ctx, AVPacket *packet)
{
    AVFrame *frame = av_frame_alloc();
    CHECK(frame);
    CHECK(avcodec_send_packet(ctx, packet) == 0);
    CHECK(avcodec_receive_frame(ctx, frame) == 0);
    CHECK(frame->width > 0 && frame->height > 0);
    return frame;
}

static void frame_hash(AVFrame *frame, unsigned char hash[32])
{
    AVFrame *download = NULL;
    if (frame->format == AV_PIX_FMT_CUDA) {
        download = av_frame_alloc();
        CHECK(download && av_hwframe_transfer_data(download, frame, 0) == 0);
        frame = download;
    }
    int size = av_image_get_buffer_size(frame->format, frame->width, frame->height, 1);
    CHECK(size > 0);
    uint8_t *bytes = av_malloc(size);
    struct AVSHA *sha = av_sha_alloc();
    CHECK(bytes && sha);
    CHECK(av_image_copy_to_buffer(bytes, size, (const uint8_t * const *)frame->data,
          frame->linesize, frame->format, frame->width, frame->height, 1) == size);
    CHECK(av_sha_init(sha, 256) == 0);
    av_sha_update(sha, bytes, size);
    av_sha_final(sha, hash);
    av_free(sha);
    av_free(bytes);
    av_frame_free(&download);
}

static AVPacket *ya8_packet(void)
{
    const uint8_t data[] = {
0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x07, 0x01, 0x01, 0x07, 0x01, 0x01,
    0xFF, 0x52, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x01, 0x00, 0x06, 0x02, 0x02, 0x00, 0x00, 0xFF, 0x5C,
    0x00, 0x29, 0x22, 0x7F, 0x20, 0x7E, 0xE0, 0x7E, 0xE0, 0x7E, 0xA0, 0x76, 0xF0, 0x76, 0xF0, 0x76,
    0xC0, 0x6F, 0x00, 0x6F, 0x00, 0x6E, 0xE0, 0x67, 0x50, 0x67, 0x50, 0x67, 0x68, 0x50, 0x05, 0x50,
    0x05, 0x50, 0x47, 0x57, 0xD3, 0x57, 0xD3, 0x57, 0x62, 0xFF, 0x64, 0x00, 0x10, 0x00, 0x01, 0x4C,
    0x61, 0x76, 0x63, 0x36, 0x33, 0x2E, 0x31, 0x2E, 0x31, 0x30, 0x32, 0xFF, 0x90, 0x00, 0x0A, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x01, 0xFF, 0x93, 0x00, 0xDF, 0xF8, 0x30, 0x18, 0x04, 0x8A,
    0xDF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD9
    };
    AVPacket *packet = av_packet_alloc();
    CHECK(packet && av_new_packet(packet, sizeof(data)) == 0);
    memcpy(packet->data, data, sizeof(data));
    return packet;
}

#endif

