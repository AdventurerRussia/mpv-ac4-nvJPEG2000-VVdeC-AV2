#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "libavutil/frame.h"
#include "libavutil/pixfmt.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/packet.h"

static AVPacket *read_nlt3_packet(void)
{
    FILE *input = fopen("R:/samples/jpeg2000/sample_nlt3_raw.j2k", "rb");
    AVPacket *packet;
    long size;

    assert(input != NULL);
    assert(fseek(input, 0, SEEK_END) == 0);
    size = ftell(input);
    assert(size > 0 && fseek(input, 0, SEEK_SET) == 0);
    packet = av_packet_alloc();
    assert(packet != NULL && av_new_packet(packet, (int)size) == 0);
    assert(fread(packet->data, 1, (size_t)size, input) == (size_t)size);
    fclose(input);
    return packet;
}

static int select_sw_thread_count(int parent_thread_count)
{
    return parent_thread_count > 1 ? parent_thread_count : 0;
}

static void test_e2e_sync_decode(int req_threads)
{
    const AVCodec *nv_codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    AVCodecContext *ctx;
    AVPacket *pkt = read_nlt3_packet();
    AVFrame *frame;

    assert(nv_codec != NULL);
    ctx = avcodec_alloc_context3(nv_codec);
    assert(ctx != NULL);
    ctx->thread_count = req_threads;
    /* Keep this fallback API check synchronous at the outer decoder. The
     * software decoder opened by nvjpeg2k still gets FF_THREAD_SLICE and the
     * requested thread_count. */
    ctx->thread_type = FF_THREAD_SLICE;
    assert(avcodec_open2(ctx, nv_codec, NULL) >= 0);
    assert(!(ctx->active_thread_type & FF_THREAD_FRAME));

    frame = av_frame_alloc();
    assert(pkt != NULL && frame != NULL);

    /* This NLT3 JP2 is rejected by nvJPEG2000 and must use the native software
     * decoder. The YA8 fixture formerly used here became GPU-decodable in 2.5.0. */
    for (int i = 0; i < 3; i++) {
        assert(avcodec_send_packet(ctx, pkt) == 0);
        assert(avcodec_receive_frame(ctx, frame) == 0);
        assert(frame->format != AV_PIX_FMT_CUDA);
        assert(frame->width > 0 && frame->height > 0);
        av_frame_unref(frame);
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
}

int main(void)
{
    printf("[RUN] 19-01: sw_fallback thread_count selection helper... ");
    assert(select_sw_thread_count(0) == 0);
    assert(select_sw_thread_count(1) == 0);
    assert(select_sw_thread_count(4) == 4);
    printf("PASSED\n");

    printf("[RUN] 19-02: Real NLT3 software fallback sync decode (thread_count=0)... ");
    test_e2e_sync_decode(0);
    printf("PASSED\n");

    printf("[RUN] 19-03: Real NLT3 software fallback sync decode (thread_count=4)... ");
    test_e2e_sync_decode(4);
    printf("PASSED\n");

    printf("\n=== Summary: 3 passed, 0 failed ===\n");
    return 0;
}
