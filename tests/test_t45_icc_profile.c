#include "jpeg2000_api_helpers.h"
#include "libavutil/intreadwrite.h"

static AVBufferRef *load_profile(void)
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
    CHECK(AV_RB32(profile->data) == profile->size);
    CHECK(!memcmp(profile->data + 36, "acsp", 4));
    CHECK(AV_RB32(profile->data + 128) > 0);
    puts("T45: loaded complete Windows sRGB ICC profile");
    return profile;
}

/* Construct a regular JP2 file with an ICC color specification box and an
 * existing, independently decoded 320x240 RGB JPEG 2000 codestream. */
static AVPacket *make_jp2(const AVPacket *codestream, const AVBufferRef *profile)
{
    static const uint8_t signature[] = {0,0,0,12,'j','P',' ',' ',13,10,135,10};
    static const uint8_t file_type[] = {0,0,0,20,'f','t','y','p','j','p','2',' ',
                                         0,0,0,0,'j','p','2',' '};
    static const uint8_t image_header[] = {0,0,0,22,'i','h','d','r',
                                           0,0,0,240,0,0,1,64,0,3,7,7,0,0};
    size_t header_size = 8 + sizeof(image_header) + 11 + profile->size;
    AVPacket *packet = av_packet_alloc();
    CHECK(packet && av_new_packet(packet, sizeof(signature) + sizeof(file_type) +
                                  header_size + 8 + codestream->size) == 0);
    uint8_t *p = packet->data;
    memcpy(p, signature, sizeof(signature)); p += sizeof(signature);
    memcpy(p, file_type, sizeof(file_type)); p += sizeof(file_type);
    AV_WB32(p, header_size); memcpy(p + 4, "jp2h", 4); p += 8;
    memcpy(p, image_header, sizeof(image_header)); p += sizeof(image_header);
    AV_WB32(p, 11 + profile->size); memcpy(p + 4, "colr", 4);
    p[8] = 2; p[9] = 0; p[10] = 0; p += 11;
    memcpy(p, profile->data, profile->size); p += profile->size;
    AV_WB32(p, codestream->size + 8); memcpy(p + 4, "jp2c", 4); p += 8;
    memcpy(p, codestream->data, codestream->size); p += codestream->size;
    CHECK(p == packet->data + packet->size);
    return packet;
}

int main(void)
{
    AVBufferRef *profile = load_profile();
    AVPacket *raw = read_first_packet(SAMPLE_DIR "f_rgb24.j2k");
    AVPacket *jp2 = make_jp2(raw, profile);
    AVCodecContext *ctx = open_decoder(0);
    AVFrame *with_profile = decode_one(ctx, jp2);
    AVFrameSideData *icc = av_frame_get_side_data(with_profile, AV_FRAME_DATA_ICC_PROFILE);
    int preserved = icc && icc->size == profile->size &&
                    !memcmp(icc->data, profile->data, profile->size);
    CHECK(with_profile->width == 320 && with_profile->height == 240);
    AVFrame *without_profile = decode_one(ctx, raw);
    CHECK(!av_frame_get_side_data(without_profile, AV_FRAME_DATA_ICC_PROFILE));
    CHECK(without_profile->width == 320 && without_profile->height == 240);
    av_frame_free(&with_profile);
    av_frame_free(&without_profile);
    avcodec_free_context(&ctx);
    av_packet_free(&jp2);
    av_packet_free(&raw);
    av_buffer_unref(&profile);
    if (!preserved) {
        fputs("T45 FAIL: JP2 ICC profile was not preserved as AV_FRAME_DATA_ICC_PROFILE\n", stderr);
        return 1;
    }
    puts("T45 PASS: complete ICC profile preserved byte-for-byte and isolated from next raw frame");
    return 0;
}
