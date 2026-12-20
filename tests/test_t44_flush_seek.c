#include "jpeg2000_api_helpers.h"

int main(void)
{
    AVFormatContext *input = NULL;
    AVPacket *packet = av_packet_alloc();
    AVBufferRef *original_pool = NULL;
    unsigned char baseline[32], actual[32];
    CHECK(packet);
    CHECK(avformat_open_input(&input, SAMPLE_DIR "zc_10s/test_10s_yuv420p.mkv", NULL, NULL) == 0);
    CHECK(avformat_find_stream_info(input, NULL) >= 0);
    int stream = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    CHECK(stream >= 0);
    AVCodecContext *ctx = open_decoder(1);
    AVStream *video = input->streams[stream];
    int64_t ticks_per_frame = av_rescale_q_rnd(1, av_inv_q(video->avg_frame_rate),
                                               video->time_base, AV_ROUND_UP);
    CHECK(ticks_per_frame > 0);
    const int seconds[] = {0, 6, 2, 8, 0, 4, 0};
    for (int i = 0; i < 7; i++) {
        int64_t timestamp = av_rescale_q(seconds[i], (AVRational){1,1}, video->time_base);
        CHECK(av_seek_frame(input, stream, timestamp, AVSEEK_FLAG_BACKWARD) >= 0);
        avcodec_flush_buffers(ctx);
        for (int j = 0; j < 3; j++) {
            do {
                av_packet_unref(packet);
                CHECK(av_read_frame(input, packet) >= 0);
            } while (packet->stream_index != stream);
            if (j == 0) {
                CHECK(packet->pts != AV_NOPTS_VALUE);
                CHECK(packet->pts <= timestamp && packet->pts >= timestamp - ticks_per_frame);
            }
            AVFrame *frame = decode_one(ctx, packet);
            CHECK(frame->format == AV_PIX_FMT_CUDA && frame->hw_frames_ctx);
            CHECK(ctx->hw_frames_ctx && ctx->hw_frames_ctx->data == frame->hw_frames_ctx->data);
            if (!original_pool) {
                original_pool = av_buffer_ref(frame->hw_frames_ctx);
                CHECK(original_pool);
            }
            CHECK(frame->hw_frames_ctx->data == original_pool->data);
            if (seconds[i] == 0 && j == 0) {
                frame_hash(frame, actual);
                if (i == 0)
                    memcpy(baseline, actual, sizeof(baseline));
                else
                    CHECK(memcmp(baseline, actual, sizeof(baseline)) == 0);
            }
            av_frame_free(&frame);
        }
    }
    av_buffer_unref(&original_pool);
    av_packet_free(&packet);
    avformat_close_input(&input);
    avcodec_free_context(&ctx);
    puts("T44 PASS: seven forward/backward seeks with flush and three decoded frames each");
    return 0;
}
