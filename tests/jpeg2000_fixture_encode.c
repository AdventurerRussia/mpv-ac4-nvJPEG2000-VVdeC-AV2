/* Generate an odd-size, three-component lossless JPEG 2000 fixture. */
#include <stdio.h>
#include <stdlib.h>
#include <openjpeg.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static void report_error(const char *message, void *unused)
{
    (void)unused;
    fputs(message, stderr);
}

int main(int argc, char **argv)
{
    if (argc != 7) {
        fputs("usage: jpeg2000_fixture_encode OUTPUT WIDTH HEIGHT DEPTH CHROMA_DX CHROMA_DY\n", stderr);
        return 2;
    }
    unsigned int width = strtoul(argv[2], NULL, 10);
    unsigned int height = strtoul(argv[3], NULL, 10);
    unsigned int depth = strtoul(argv[4], NULL, 10);
    unsigned int chroma_dx = strtoul(argv[5], NULL, 10);
    unsigned int chroma_dy = strtoul(argv[6], NULL, 10);
    if (width < 16 || width > 4096 || height < 16 || height > 4096 ||
        depth < 1 || depth > 16 || chroma_dx < 1 || chroma_dx > 2 ||
        chroma_dy < 1 || chroma_dy > 2)
        return 2;
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0)
        return 2;
#endif

    opj_image_cmptparm_t components[3] = {0};
    for (unsigned int i = 0; i < 3; i++) {
        unsigned int dx = i == 0 ? 1 : chroma_dx;
        unsigned int dy = i == 0 ? 1 : chroma_dy;
        components[i].dx = dx;
        components[i].dy = dy;
        components[i].w = (width + dx - 1) / dx;
        components[i].h = (height + dy - 1) / dy;
        components[i].prec = depth;
    }
    opj_image_t *image = opj_image_create(3, components, OPJ_CLRSPC_UNSPECIFIED);
    opj_codec_t *codec = NULL;
    opj_stream_t *stream = NULL;
    int result = 1;
    if (!image)
        goto done;
    image->x1 = width;
    image->y1 = height;
    for (unsigned int i = 0; i < 3; i++) {
        size_t samples = (size_t)components[i].w * components[i].h;
        for (size_t j = 0; j < samples; j++) {
            int low = getchar();
            int high = depth > 8 ? getchar() : 0;
            if (low == EOF || high == EOF) {
                fputs("truncated fixture pixels\n", stderr);
                goto done;
            }
            image->comps[i].data[j] = low | (high << 8);
        }
    }
    if (getchar() != EOF || ferror(stdin)) {
        fputs("unexpected fixture pixel count\n", stderr);
        goto done;
    }
    opj_cparameters_t params;
    opj_set_default_encoder_parameters(&params);
    params.numresolution = 4;
    params.tcp_numlayers = 1;
    params.cp_disto_alloc = 1;
    params.tcp_rates[0] = 0;
    params.tcp_mct = 0;
    codec = opj_create_compress(OPJ_CODEC_J2K);
    stream = opj_stream_create_default_file_stream(argv[1], OPJ_FALSE);
    if (!codec || !stream)
        goto done;
    opj_set_error_handler(codec, report_error, NULL);
    if (opj_setup_encoder(codec, &params, image) &&
        opj_start_compress(codec, image, stream) &&
        opj_encode(codec, stream) && opj_end_compress(codec, stream))
        result = 0;

done:
    if (stream)
        opj_stream_destroy(stream);
    if (codec)
        opj_destroy_codec(codec);
    if (image)
        opj_image_destroy(image);
    return result;
}
