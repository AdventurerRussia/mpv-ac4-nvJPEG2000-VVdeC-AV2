#include "jpeg2000_api_helpers.h"
#include "libavutil/base64.h"
#include "libavutil/hwcontext.h"

static const char dcp_xyz12_base64[] =
    "/0//UQAvAAMAAAAQAAAAEAAAAAAAAAAAAAABAAAAAQAAAAAAAAAAAAADCwEBCwEBCwEB/1IADAAA"
    "AAEABgICAAH/XAAWIGBoaHBoaHBoaHBoaHBoaHBoaHD/ZAAQAAFMYXZjNjMuMS4xMDL/kAAKAAAA"
    "AAUQAAH/k8fmBAgh38gQCCLA+oCABy8AAAAAAADP5A5/IHB+YEAFgn8Efr8Aa8PzAo/YCj+QIACf"
    "A08E78/kDv8AOH7AQAbJfwh5DwLXz+QafyDz/AQAD6qO+Ok8BliWIFEf4QYBZG5JDBjfx+wPH7A0"
    "fyDgCx6d1RDDPw5gIqCsJw4lAbJOfC/P5B7/AIn+AgAJS+Z0CqJHDn4y7WSy8rcH97pTdMo1P9/g"
    "dv8By/8ADoAGSvpvzmzm6FJ+LD/d43Cp/g6zvCh7J1J+NdKMnxo40yy35r1WK/wC5QZT6v2hCRTd"
    "4ldI0Pg3TAcgyHLNjtWZxPbENmwwKyRnBogxDqVnoA309nUNd9/gav8Bmf4HACI/gn9VCHCk1bVN"
    "WmuXI8egPAJ7DTTPp/O/G83SzsYEtz3oaAPleGXE3Rit4/Gr7LcyRyDH7LkD2XWRuLQYsoSnahPK"
    "YZR8xqgf+lSYxV/P5F7/AZj+RkAMvqYlOw9KKe3iuB2fra5sxe7cKjCHIw9iZOW6E8BozYnZCKB5"
    "8ZpuJmrV8OmZet8dYnWXOzdAQXC+s0AwDBb7f1w3qixhu+Kf3+GG/wXZ/hcATmymWAW5CHa32wT9"
    "owxvXYn0OEVkzKCw11L67qpPOuO1uviCuo/0GXGll51wNWVtXJqk7jYGLA+QW8qhSf9ckQ9euDvu"
    "abJtPnHt20jWd293x0x5qoe/dFPVYCq39+6BzVIJTF1KYrNZDMeLzZ5t3d/KSJSvqPR39kFZ13bd"
    "PnHEARviT1CJBCKYYglDd4MXtOU0RlHgujkA8QV85kmpCbGiRCTfy057Yk5yRRgnf8iqnWo+Kuw0"
    "UaJ+/Orh/F1GCXj57TRV60j0cYHHXhR2z3MMa33EbthlvFAKeD+DBPDAa48Vpdk1krlxIUEBzVeA"
    "CczOvurI+Pe3HXOU5R4zoafr09h4Y02aoEWCdEzW+21NxY5LQxP/IOR/3+F2/wV4/lZATmymZUSM"
    "h85SD+NzgYy1iPhga2Bg365BpkKutQT5n15V/2C5ZzsQjQIR9+NxRuyNie3tigC98ztcjxJKwDMM"
    "WZhirI3oHIjrNumh6P0ViCY+z3r9H7qubgmWQL10Uk09p9ULDd6QC3ZwuV9wFIHw7tdjGmE6n1yk"
    "0YjY9X7mymSwR9QL+8TOa5GpywXw38pzEsDNejpuUHHKQrV6HU8MuzEPkU/O6uzB3C75CwfrFaqb"
    "CRE/Hsoz/KXCMKPCSUzTb2IcSVuG6VHBclSYBhIRoJ4ItRyYq36pWLsSwkh6uTQRxgS5P12s6+ro"
    "k+dUMND4ZXYrzsH9Bs9z7k4tMO6tjq28SdcgrLeGkLgPoj/P5XJ/K7H8rYBOYvmCWmhChbinBmXL"
    "+FiIg8okNMgQnnywX9MDekTfhZJLrVIn6WPXXXrKFUj9tVZhcBd4n45iUTEAseqJF5zAWqmQajTu"
    "zdedyFYp6mRthQ+SLZUwTZkf8TnH3y5F1h+0liizWF15pOTjTESs8Qewi3+nGRaQQazzcqf1jImt"
    "twxeDDGSSiWxx5g+M8uQLlwx07FqKmoodIACoUJnmQV3aBi6N4Jh2AqYs9AgOwjCBFShi+5wOGG+"
    "zR7r20v977KzXR48nGb0MCoaKDpYTihE0bw4rtwqRaJywCOWmNFhpvQGSI6vETPjLXEmgMzR9p4x"
    "yd/W8fObavqwqOG/4K9vRhgVlwljllAj0e7DcV5SzgM+4z//2Q==";

static AVPacket *make_dcp_xyz12_packet(void)
{
    int max_len = (int)strlen(dcp_xyz12_base64);
    AVPacket *pkt = av_packet_alloc();
    CHECK(pkt && av_new_packet(pkt, max_len) == 0);
    int decoded_len = av_base64_decode(pkt->data, dcp_xyz12_base64, max_len);
    CHECK(decoded_len > 0);
    pkt->size = decoded_len;
    return pkt;
}

/* Test 1: FF_THREAD_FRAME (4 threads) transitions across GPU formats and sw_fallback */
static int test_frame_thread_mixed_transitions(int use_cuda)
{
    AVBufferRef *hw_dev = NULL;
    if (use_cuda) {
        if (av_hwdevice_ctx_create(&hw_dev, AV_HWDEVICE_TYPE_CUDA, NULL, NULL, 0) < 0)
            return 77;
    }

    const char *inputs[] = {
        SAMPLE_DIR "f_rgb24.j2k",
        SAMPLE_DIR "f_rgb24.j2k",
        SAMPLE_DIR "sample_nlt3_single_comp.jp2",
        SAMPLE_DIR "f_yuv420.j2k",
        SAMPLE_DIR "f_yuv420.j2k",
        SAMPLE_DIR "sample_nlt3_all_comps.jp2",
        SAMPLE_DIR "f_rgb24.j2k",
        SAMPLE_DIR "f_yuv444.j2k",
    };
    const int n_pkts = (int)(sizeof(inputs) / sizeof(inputs[0]));
    AVPacket *pkts[8];
    for (int i = 0; i < n_pkts; i++)
        pkts[i] = read_first_packet(inputs[i]);

    const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
    CHECK(codec);
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    CHECK(ctx);
    if (use_cuda) {
        ctx->hw_device_ctx = av_buffer_ref(hw_dev);
        CHECK(ctx->hw_device_ctx);
    }
    ctx->thread_count = 4;
    ctx->thread_type = FF_THREAD_FRAME;
    CHECK(avcodec_open2(ctx, codec, NULL) == 0);

    AVFrame *frame = av_frame_alloc();
    CHECK(frame);
    int decoded = 0;
    for (int i = 0; i < n_pkts; i++) {
        int ret = avcodec_send_packet(ctx, pkts[i]);
        CHECK(ret == 0);
        while ((ret = avcodec_receive_frame(ctx, frame)) == 0) {
            CHECK(frame->width > 0 && frame->height > 0);
            decoded++;
            av_frame_unref(frame);
        }
        CHECK(ret == AVERROR(EAGAIN));
    }
    CHECK(avcodec_send_packet(ctx, NULL) == 0);
    while (avcodec_receive_frame(ctx, frame) == 0) {
        CHECK(frame->width > 0 && frame->height > 0);
        decoded++;
        av_frame_unref(frame);
    }

    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    for (int i = 0; i < n_pkts; i++)
        av_packet_free(&pkts[i]);
    if (hw_dev)
        av_buffer_unref(&hw_dev);

    CHECK(decoded == n_pkts);
    return 0;
}

/* Test 2: XYZ12LE -> YUV420P -> XYZ12LE transitions (exercises free_sysmem_packed) */
static int test_xyz12_format_transitions(int use_cuda)
{
    AVPacket *xyz_pkt = make_dcp_xyz12_packet();
    AVPacket *yuv_pkt = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");

    AVCodecContext *ctx = open_decoder(use_cuda);
    AVFrame *f1 = decode_one(ctx, xyz_pkt);
    CHECK(f1->width == 16 && f1->height == 16);
    if (!use_cuda)
        CHECK(f1->format == AV_PIX_FMT_XYZ12LE);
    else
        CHECK(f1->format == AV_PIX_FMT_CUDA);

    AVFrame *f2 = decode_one(ctx, yuv_pkt);
    CHECK(f2->width == 320 && f2->height == 240);
    if (!use_cuda)
        CHECK(f2->format == AV_PIX_FMT_YUV420P);
    else
        CHECK(f2->format == AV_PIX_FMT_CUDA);

    AVFrame *f3 = decode_one(ctx, xyz_pkt);
    CHECK(f3->width == 16 && f3->height == 16);

    av_frame_free(&f1);
    av_frame_free(&f2);
    av_frame_free(&f3);
    avcodec_free_context(&ctx);
    av_packet_free(&xyz_pkt);
    av_packet_free(&yuv_pkt);
    return 0;
}

int main(void)
{
    int ret = test_frame_thread_mixed_transitions(0);
    if (ret != 0)
        return ret;
    ret = test_xyz12_format_transitions(0);
    if (ret != 0)
        return ret;
    ret = test_frame_thread_mixed_transitions(1);
    if (ret == 77) {
        puts("T56 PASS (sysmem), CUDA SKIP");
        return 0;
    }
    if (ret != 0)
        return ret;
    ret = test_xyz12_format_transitions(1);
    if (ret != 0)
        return ret;
    puts("T56 PASS: frame-thread mixed transitions and XYZ12LE cleanup paths succeeded");
    return 0;
}
