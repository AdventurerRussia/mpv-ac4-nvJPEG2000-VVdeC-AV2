#include "jpeg2000_api_helpers.h"
#include "libavutil/intreadwrite.h"

static AVBufferRef *load_srgb_icc(void)
{
    FILE *file = fopen("test_t45_srgb.icm", "rb");
    CHECK(file);
    CHECK(fseek(file, 0, SEEK_END) == 0);
    long size = ftell(file);
    CHECK(size > 132 && size < 1024 * 1024);
    CHECK(fseek(file, 0, SEEK_SET) == 0);
    AVBufferRef *profile = av_buffer_alloc(size);
    CHECK(profile && fread(profile->data, 1, profile->size, file) == profile->size);
    fclose(file);
    return profile;
}

static AVPacket *encode_ya8_j2k(int width, int height)
{
    const AVCodec *enc = avcodec_find_encoder_by_name("jpeg2000");
    CHECK(enc);
    AVCodecContext *ectx = avcodec_alloc_context3(enc);
    CHECK(ectx);
    ectx->width = width;
    ectx->height = height;
    ectx->pix_fmt = AV_PIX_FMT_YA8;
    ectx->time_base = (AVRational){1, 25};
    CHECK(avcodec_open2(ectx, enc, NULL) == 0);

    AVFrame *in = av_frame_alloc();
    CHECK(in);
    in->format = AV_PIX_FMT_YA8;
    in->width = width;
    in->height = height;
    CHECK(av_frame_get_buffer(in, 0) == 0);
    for (int y = 0; y < height; y++) {
        uint8_t *row = in->data[0] + y * in->linesize[0];
        for (int x = 0; x < width; x++) {
            row[2 * x + 0] = (uint8_t)((x * 7 + y * 3) & 0xFF);
            row[2 * x + 1] = 200;
        }
    }

    AVPacket *pkt = av_packet_alloc();
    CHECK(pkt);
    CHECK(avcodec_send_frame(ectx, in) == 0);
    CHECK(avcodec_receive_packet(ectx, pkt) == 0);
    av_frame_free(&in);
    avcodec_free_context(&ectx);
    return pkt;
}

/* Wrap a J2K codestream in a JP2 container with an enumerated GRAY colr box. */
static AVPacket *make_jp2_gray(const AVPacket *codestream, int width, int height, int ncomp)
{
    static const uint8_t signature[] = {0,0,0,12,'j','P',' ',' ',13,10,135,10};
    static const uint8_t file_type[] = {0,0,0,20,'f','t','y','p','j','p','2',' ',
                                         0,0,0,0,'j','p','2',' '};
    uint8_t ihdr[22] = {0,0,0,22,'i','h','d','r'};
    AV_WB32(ihdr + 8, height);
    AV_WB32(ihdr + 12, width);
    AV_WB16(ihdr + 16, ncomp);
    ihdr[18] = 7; /* 8-bit unsigned */
    ihdr[19] = 7;

    /* colr box: METH=1 (enumerated), PREC=0, APPROX=0, EnumCS=17 (greyscale) */
    uint8_t colr[15] = {0,0,0,15,'c','o','l','r', 1, 0, 0, 0,0,0,17};

    size_t header_size = 8 + sizeof(ihdr) + sizeof(colr);
    AVPacket *packet = av_packet_alloc();
    CHECK(packet && av_new_packet(packet, sizeof(signature) + sizeof(file_type) +
                                  header_size + 8 + codestream->size) == 0);
    uint8_t *p = packet->data;
    memcpy(p, signature, sizeof(signature)); p += sizeof(signature);
    memcpy(p, file_type, sizeof(file_type)); p += sizeof(file_type);
    AV_WB32(p, header_size); memcpy(p + 4, "jp2h", 4); p += 8;
    memcpy(p, ihdr, sizeof(ihdr)); p += sizeof(ihdr);
    memcpy(p, colr, sizeof(colr)); p += sizeof(colr);
    AV_WB32(p, codestream->size + 8); memcpy(p + 4, "jp2c", 4); p += 8;
    memcpy(p, codestream->data, codestream->size); p += codestream->size;
    CHECK(p == packet->data + packet->size);
    return packet;
}

/* JP2 with two colr boxes: first METH=1 (sRGB), second METH=2 (ICC profile). */
static AVPacket *make_jp2_multi_colr(const AVPacket *codestream, const AVBufferRef *profile)
{
    static const uint8_t signature[] = {0,0,0,12,'j','P',' ',' ',13,10,135,10};
    static const uint8_t file_type[] = {0,0,0,20,'f','t','y','p','j','p','2',' ',
                                         0,0,0,0,'j','p','2',' '};
    static const uint8_t ihdr[] = {0,0,0,22,'i','h','d','r',
                                   0,0,0,240,0,0,1,64,0,3,7,7,0,0};
    static const uint8_t colr1[] = {0,0,0,15,'c','o','l','r', 1, 0, 0, 0,0,0,16};
    size_t header_size = 8 + sizeof(ihdr) + sizeof(colr1) + 11 + profile->size;
    AVPacket *packet = av_packet_alloc();
    CHECK(packet && av_new_packet(packet, sizeof(signature) + sizeof(file_type) +
                                  header_size + 8 + codestream->size) == 0);
    uint8_t *p = packet->data;
    memcpy(p, signature, sizeof(signature)); p += sizeof(signature);
    memcpy(p, file_type, sizeof(file_type)); p += sizeof(file_type);
    AV_WB32(p, header_size); memcpy(p + 4, "jp2h", 4); p += 8;
    memcpy(p, ihdr, sizeof(ihdr)); p += sizeof(ihdr);
    memcpy(p, colr1, sizeof(colr1)); p += sizeof(colr1);
    AV_WB32(p, 11 + profile->size); memcpy(p + 4, "colr", 4);
    p[8] = 2; p[9] = 0; p[10] = 0; p += 11;
    memcpy(p, profile->data, profile->size); p += profile->size;
    AV_WB32(p, codestream->size + 8); memcpy(p + 4, "jp2c", 4); p += 8;
    memcpy(p, codestream->data, codestream->size); p += codestream->size;
    CHECK(p == packet->data + packet->size);
    return packet;
}

static AVPacket *insert_nlt3_marker(const AVPacket *source)
{
    static const uint8_t marker[] = {
        0xFF, 0x76, 0x00, 0x06, 0x00, 0x00, 0x08, 0x03
    };
    AVPacket *packet = av_packet_alloc();
    int insert_at = -1;
    CHECK(packet);
    for (int i = 2; i + 1 < source->size; i++) {
        if (source->data[i] == 0xFF && source->data[i + 1] == 0x90) {
            insert_at = i;
            break;
        }
    }
    CHECK(insert_at > 2);
    CHECK(av_new_packet(packet, source->size + sizeof(marker)) == 0);
    memcpy(packet->data, source->data, insert_at);
    memcpy(packet->data + insert_at, marker, sizeof(marker));
    memcpy(packet->data + insert_at + sizeof(marker),
           source->data + insert_at, source->size - insert_at);
    return packet;
}

static enum AVPixelFormat reject_cuda_get_format(AVCodecContext *s, const enum AVPixelFormat *fmts)
{
    (void)s;
    for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++) {
        if (*p != AV_PIX_FMT_CUDA)
            return *p;
    }
    return AV_PIX_FMT_NONE;
}

int main(void)
{
    int failures = 0;

    /* 1. YA8 monochrome+alpha color metadata (system memory and CUDA). */
    {
        AVPacket *ya8_j2k = encode_ya8_j2k(32, 32);
        AVPacket *ya8_jp2 = make_jp2_gray(ya8_j2k, 32, 32, 2);

        for (int hw = 0; hw <= 1; hw++) {
            const AVCodec *codec = avcodec_find_decoder_by_name("jpeg2000_nvjpeg");
            CHECK(codec);
            AVCodecContext *ctx = avcodec_alloc_context3(codec);
            CHECK(ctx);
            ctx->colorspace = AVCOL_SPC_BT709;
            ctx->chroma_sample_location = AVCHROMA_LOC_LEFT;
            if (hw)
                create_test_cuda_device(&ctx->hw_device_ctx);
            CHECK(avcodec_open2(ctx, codec, NULL) == 0);

            AVFrame *f = decode_one(ctx, ya8_j2k);
            if (f->color_range != AVCOL_RANGE_JPEG) {
                printf("T55 FAIL [YA8 hw=%d]: range=%d (expected %d)\n",
                       hw, f->color_range, AVCOL_RANGE_JPEG);
                failures++;
            } else {
                printf("[PASS] T55-1 YA8 color metadata (hw=%d)\n", hw);
            }
            av_frame_free(&f);
            avcodec_free_context(&ctx);
        }
        av_packet_free(&ya8_jp2);
        av_packet_free(&ya8_j2k);
    }

    /* 2. Stale avctx->hw_frames_ctx cleared on sw_fallback and get_format->sw. */
    {
        AVPacket *raw = read_first_packet(SAMPLE_DIR "f_rgb24.j2k");
        AVPacket *nlt3 = insert_nlt3_marker(raw);
        AVCodecContext *ctx = open_decoder(1);

        AVFrame *f1 = decode_one(ctx, raw);
        CHECK(f1->format == AV_PIX_FMT_CUDA);
        CHECK(ctx->hw_frames_ctx != NULL);
        av_frame_free(&f1);

        AVFrame *f2 = decode_one(ctx, nlt3);
        CHECK(f2->format != AV_PIX_FMT_CUDA);
        if (ctx->hw_frames_ctx != NULL) {
            fprintf(stderr, "T55 FAIL [stale hw_frames_ctx on sw_fallback]: still non-NULL\n");
            failures++;
        } else {
            printf("[PASS] T55-2a hw_frames_ctx cleared on sw_fallback\n");
        }
        av_frame_free(&f2);
        avcodec_free_context(&ctx);

        /* Also test get_format switching from CUDA to system memory on format change. */
        AVPacket *yuv = read_first_packet(SAMPLE_DIR "f_yuv420.j2k");
        ctx = open_decoder(1);
        f1 = decode_one(ctx, raw);
        CHECK(f1->format == AV_PIX_FMT_CUDA);
        CHECK(ctx->hw_frames_ctx != NULL);
        av_frame_free(&f1);

        ctx->get_format = reject_cuda_get_format;
        f2 = decode_one(ctx, yuv);
        CHECK(f2->format != AV_PIX_FMT_CUDA);
        if (ctx->hw_frames_ctx != NULL) {
            fprintf(stderr, "T55 FAIL [stale hw_frames_ctx on get_format->sw]: still non-NULL\n");
            failures++;
        } else {
            printf("[PASS] T55-2b hw_frames_ctx cleared on get_format->sw\n");
        }
        av_frame_free(&f2);
        avcodec_free_context(&ctx);
        av_packet_free(&yuv);
        av_packet_free(&nlt3);
        av_packet_free(&raw);
    }

    /* 3. Multiple colr boxes in jp2h (enumerated + ICC). */
    {
        AVBufferRef *profile = load_srgb_icc();
        AVPacket *raw = read_first_packet(SAMPLE_DIR "f_rgb24.j2k");
        AVPacket *jp2 = make_jp2_multi_colr(raw, profile);
        AVCodecContext *ctx = open_decoder(0);
        AVFrame *f = decode_one(ctx, jp2);
        AVFrameSideData *icc = av_frame_get_side_data(f, AV_FRAME_DATA_ICC_PROFILE);
        if (!icc || icc->size != profile->size || memcmp(icc->data, profile->data, profile->size)) {
            fprintf(stderr, "T55 FAIL [multi-colr ICC]: ICC side data missing or mismatched\n");
            failures++;
        } else {
            printf("[PASS] T55-3 multi-colr ICC profile preserved\n");
        }
        av_frame_free(&f);
        avcodec_free_context(&ctx);
        av_packet_free(&jp2);
        av_packet_free(&raw);
        av_buffer_unref(&profile);
    }

    if (failures) {
        fprintf(stderr, "T55 FAILED: %d failure(s)\n", failures);
        return 1;
    }
    puts("T55 PASS: all decoder audit regressions passed");
    return 0;
}
