#include "jpeg2000_api_helpers.h"

int main(void)
{
    AVPacket *gpu = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");
    AVPacket *software = ya8_packet();
    AVCodecContext *ctx = open_decoder(1);
    const AVCodec *native_codec = avcodec_find_decoder(AV_CODEC_ID_JPEG2000);
    CHECK(native_codec);
    AVCodecContext *native = avcodec_alloc_context3(native_codec);
    CHECK(native && avcodec_open2(native, native_codec, NULL) == 0);
    unsigned char first[32], current[32];
    AVFrame *frame = decode_one(ctx, gpu);
    CHECK(frame->format == AV_PIX_FMT_CUDA);
    frame_hash(frame, first);
    av_frame_free(&frame);
    frame = decode_one(ctx, software);
    CHECK(frame->format == AV_PIX_FMT_CUDA);
    AVHWFramesContext *hwframes = (AVHWFramesContext *)frame->hw_frames_ctx->data;
    CHECK(hwframes->sw_format == AV_PIX_FMT_YA8);
    unsigned char ya_cuda[32], ya_native[32];
    frame_hash(frame, ya_cuda);
    av_frame_free(&frame);
    AVFrame *reference = decode_one(native, software);
    CHECK(reference->format == AV_PIX_FMT_YA8);
    frame_hash(reference, ya_native);
    CHECK(memcmp(ya_cuda, ya_native, sizeof(ya_cuda)) == 0);
    av_frame_free(&reference);
    frame = decode_one(ctx, gpu);
    CHECK(frame->format == AV_PIX_FMT_CUDA);
    frame_hash(frame, current);
    CHECK(memcmp(first, current, sizeof(first)) == 0);
    av_frame_free(&frame);
    for (int i = 0; i < 3; i++) {
        frame = decode_one(ctx, software);
        CHECK(frame->format == AV_PIX_FMT_CUDA);
        hwframes = (AVHWFramesContext *)frame->hw_frames_ctx->data;
        CHECK(hwframes->sw_format == AV_PIX_FMT_YA8);
        av_frame_free(&frame);
        frame = decode_one(ctx, gpu);
        CHECK(frame->format == AV_PIX_FMT_CUDA);
        frame_hash(frame, current);
        CHECK(memcmp(first, current, sizeof(first)) == 0);
        av_frame_free(&frame);
    }
    av_packet_free(&gpu);
    av_packet_free(&software);
    avcodec_free_context(&native);
    avcodec_free_context(&ctx);
    puts("T36 PASS: CUDA YUV -> CUDA YA8 -> CUDA YUV with packed-alpha pixel parity");
    return 0;
}
