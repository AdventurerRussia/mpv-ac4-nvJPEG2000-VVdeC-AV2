#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>

static int drain_frames(AVCodecContext *decoder, AVFrame *frame,
                        int *total, int *cuda, int *system_memory)
{
    int ret;
    while ((ret = avcodec_receive_frame(decoder, frame)) >= 0) {
        const char *name = av_get_pix_fmt_name(frame->format);
        (*total)++;
        if (frame->format == AV_PIX_FMT_CUDA)
            (*cuda)++;
        else
            (*system_memory)++;
        printf("T61-R5 frame=%d format=%s\n", *total, name ? name : "unknown");
        av_frame_unref(frame);
    }
    return ret == AVERROR(EAGAIN) || ret == AVERROR_EOF ? 0 : ret;
}

int main(int argc, char **argv)
{
    const char *input = argc > 1 ? argv[1] : "R:/samples/jpeg2000/test_12bit.mkv";
    int total_frames = argc > 2 ? atoi(argv[2]) : 120;
    AVFormatContext *format = NULL;
    AVCodecContext *decoder = NULL;
    AVBufferRef *device = NULL;
    AVPacket *packet = NULL;
    AVFrame *frame = NULL;
    int stream_index = -1;
    int packet_count = 0;
    int frame_count = 0, cuda_before = 0, sysmem_before = 0;
    int cuda_after = 0, sysmem_after = 0;
    int ret = 1;

    if (avformat_open_input(&format, input, NULL, NULL) < 0 ||
        avformat_find_stream_info(format, NULL) < 0) {
        fprintf(stderr, "T61-R5 FAIL: could not open input %s\n", input);
        goto end;
    }
    for (unsigned i = 0; i < format->nb_streams; i++) {
        if (format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            stream_index = (int)i;
            break;
        }
    }
    if (stream_index < 0) {
        fprintf(stderr, "T61-R5 FAIL: input has no video stream\n");
        goto end;
    }

    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    if (!codec) {
        fprintf(stderr, "T61-R5 FAIL: jpeg2000_nvjpeg decoder is unavailable\n");
        goto end;
    }
    decoder = avcodec_alloc_context3(codec);
    if (!decoder || avcodec_parameters_to_context(decoder,
            format->streams[stream_index]->codecpar) < 0) {
        fprintf(stderr, "T61-R5 FAIL: could not initialize decoder parameters\n");
        goto end;
    }
    decoder->thread_count = 1;
    if (av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_CUDA, NULL, NULL, 0) < 0) {
        fprintf(stderr, "T61-R5 SKIP: CUDA hardware device could not be created\n");
        ret = 77;
        goto end;
    }
    decoder->hw_device_ctx = av_buffer_ref(device);
    if (!decoder->hw_device_ctx || avcodec_open2(decoder, codec, NULL) < 0) {
        fprintf(stderr, "T61-R5 FAIL: could not open CUDA decoder\n");
        goto end;
    }

    packet = av_packet_alloc();
    frame = av_frame_alloc();
    if (!packet || !frame) {
        fprintf(stderr, "T61-R5 FAIL: allocation failed\n");
        goto end;
    }

    while (packet_count < total_frames && av_read_frame(format, packet) >= 0) {
        if (packet->stream_index != stream_index) {
            av_packet_unref(packet);
            continue;
        }
        if (packet_count == 5) {
            avcodec_flush_buffers(decoder);
            printf("T61-R5 flushed decoder after %d packet(s)\n", packet_count);
        }
        ret = avcodec_send_packet(decoder, packet);
        av_packet_unref(packet);
        if (ret < 0) {
            fprintf(stderr, "T61-R5 FAIL: send packet %d returned %d\n", packet_count, ret);
            goto end;
        }
        if (drain_frames(decoder, frame, &frame_count,
                         packet_count < 5 ? &cuda_before : &cuda_after,
                         packet_count < 5 ? &sysmem_before : &sysmem_after) < 0) {
            fprintf(stderr, "T61-R5 FAIL: receive failed near packet %d\n", packet_count);
            goto end;
        }
        packet_count++;
    }

    if (packet_count != total_frames || frame_count != total_frames || cuda_before != 0 ||
        sysmem_before != 5 || cuda_after == 0) {
        fprintf(stderr,
                "T61-R5 FAIL: packets=%d frames=%d before(cuda=%d sysmem=%d) after(cuda=%d sysmem=%d)\n",
                packet_count, frame_count, cuda_before, sysmem_before, cuda_after, sysmem_after);
        ret = 1;
        goto end;
    }
    puts("T61-R5 PASS: five allocation faults fell back to system memory; decoder flush restored CUDA output");
    ret = 0;

end:
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    av_buffer_unref(&device);
    avformat_close_input(&format);
    return ret;
}
