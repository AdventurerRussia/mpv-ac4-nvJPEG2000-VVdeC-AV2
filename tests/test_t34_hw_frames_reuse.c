#include "jpeg2000_api_helpers.h"

static int format_calls;

static enum AVPixelFormat select_cuda(AVCodecContext *ctx,
                                      const enum AVPixelFormat *formats)
{
    (void)ctx;
    format_calls++;
    for (; *formats != AV_PIX_FMT_NONE; formats++)
        if (*formats == AV_PIX_FMT_CUDA)
            return *formats;
    return AV_PIX_FMT_NONE;
}

int main(void)
{
    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    AVPacket *pkt = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");
    AVBufferRef *original_pool = NULL;
    CHECK(codec && ctx);
    create_test_cuda_device(&ctx->hw_device_ctx);
    ctx->extra_hw_frames = 3;
    ctx->get_format = select_cuda;
    CHECK(avcodec_open2(ctx, codec, NULL) == 0);

    for (int i = 0; i < 3; i++) {
        if (i == 1)
            avcodec_flush_buffers(ctx);
        AVFrame *frame = decode_one(ctx, pkt);
        CHECK(frame->format == AV_PIX_FMT_CUDA && frame->hw_frames_ctx);
        const AVHWFramesContext *pool = (const void *)frame->hw_frames_ctx->data;
        CHECK(pool->sw_format == AV_PIX_FMT_YUV420P && pool->initial_pool_size == 5);
        CHECK(ctx->hw_frames_ctx &&
              ctx->hw_frames_ctx->data == frame->hw_frames_ctx->data);
        if (!original_pool) {
            original_pool = av_buffer_ref(frame->hw_frames_ctx);
            CHECK(original_pool);
        }
        CHECK(frame->hw_frames_ctx->data == original_pool->data);
        av_frame_free(&frame);
    }
    CHECK(format_calls == 2);
    puts("[PASS] CUDA frame pool shared across flush and renegotiated once");
    av_buffer_unref(&original_pool);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return 0;
}
