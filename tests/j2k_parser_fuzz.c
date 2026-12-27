#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <limits.h>
#ifdef _WIN32
#include <windows.h>
#endif
#define MAX_COMPONENTS 4
typedef struct AVRational { int num, den; } AVRational;
static void av_reduce(int *dn, int *dd, int64_t n, int64_t d, int64_t max){ 
    int64_t a=n<0?-n:n,b=d<0?-d:d; while(b){int64_t t=a%b;a=b;b=t;} if(a){n/=a;d/=a;}
    while ((n>max||d>max) && n>1 && d>1){ n/=2; d/=2; } *dn=(int)n; *dd=(int)d; }
typedef struct NVJPEG2KStreamSignature {
    uint32_t width, height, ncomp; uint16_t rsiz; uint8_t precision[MAX_COMPONENTS], sgn[MAX_COMPONENTS],
    sub_x[MAX_COMPONENTS], sub_y[MAX_COMPONENTS]; uint8_t bad_off, bad_jp2, has_nlt3, nlt_type_mask, valid;
} NVJPEG2KStreamSignature;
typedef struct AVCodecContext AVCodecContext; typedef struct AVFrame AVFrame;
typedef struct { const uint8_t *data; int size; } AVPacket;
typedef struct { uint8_t *data; } AVFrameSideData;
enum { AV_FRAME_DATA_ICC_PROFILE = 1 };
static AVFrameSideData g_sd;
static const AVFrameSideData *av_frame_get_side_data(const AVFrame *f, int t)
{ (void)f; (void)t; return g_sd.data ? &g_sd : NULL; }
static int ff_frame_new_side_data(AVCodecContext *c, AVFrame *f, int t, size_t sz, AVFrameSideData **sd){
    free(g_sd.data); g_sd.data = malloc(sz); *sd = &g_sd; return 0; }
#include "parser_extract.inc"

static uint8_t *put32(uint8_t *p, uint32_t v){ p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v; return p+4; }
static uint8_t *put16(uint8_t *p, uint32_t v){ p[0]=v>>8;p[1]=v; return p+2; }
static uint8_t *box(uint8_t *p, const char *t, const uint8_t *pl, size_t n){ p=put32(p,(uint32_t)(n+8)); memcpy(p,t,4); p+=4; if(n) memcpy(p,pl,n); return p+n; }

static size_t build_seed(uint8_t *out, int variant)
{
    uint8_t *p = out, tmp[2048], *q;
    /* signature box */
    p = box(p, "jP  ", (const uint8_t*)"\x0d\x0a\x87\x0a", 4);
    p = box(p, "ftyp", (const uint8_t*)"jp2 \0\0\0\0jp2 ", 12);
    /* jp2h */
    uint8_t hdr[1024]; uint8_t *h = hdr;
    q = tmp; q=put32(q,64); q=put32(q,64); q=put16(q,3); *q++=7; *q++=7; *q++=0; *q++=0; h = box(h,"ihdr",tmp,q-tmp);
    /* colr meth 2 with fake ICC profile of 140 bytes */
    uint8_t icc[140]; memset(icc,0,sizeof icc); put32(icc,140); memcpy(icc+36,"acsp",4); put32(icc+128,1);
    q = tmp; *q++=2; *q++=0; *q++=0; memcpy(q,icc,140); q+=140; h = box(h,"colr",tmp,q-tmp);
    /* cdef */
    q = tmp; q=put16(q,3); for(int i=0;i<3;i++){ q=put16(q,i); q=put16(q,0); q=put16(q,i+1);} h = box(h,"cdef",tmp,q-tmp);
    /* res with resc */
    uint8_t rescb[10]; put16(rescb,72);put16(rescb+2,1);put16(rescb+4,72);put16(rescb+6,1); rescb[8]=0;rescb[9]=0;
    uint8_t resbuf[64]; uint8_t *r = box(resbuf,"resc",rescb,10); h = box(h,"res ",resbuf,r-resbuf);
    p = box(p,"jp2h",hdr,h-hdr);
    /* codestream */
    uint8_t cs[512]; uint8_t *c = cs;
    *c++=0xFF;*c++=0x4F;
    *c++=0xFF;*c++=0x51; c=put16(c,38+9); c=put16(c, variant?0x0003:0); c=put32(c,1998);c=put32(c,1080);c=put32(c,0);c=put32(c,0);
    c=put32(c,1998);c=put32(c,1080);c=put32(c,0);c=put32(c,0); c=put16(c,3);
    for(int i=0;i<3;i++){ *c++=11; *c++=1; *c++=1; }
    *c++=0xFF;*c++=0x52; c=put16(c,12); *c++=0; *c++=0; c=put16(c,1); *c++=1; *c++=5;*c++=3;*c++=3;*c++=0; *c++=0;
    *c++=0xFF;*c++=0x76; c=put16(c,6); c=put16(c,0); *c++=12; *c++=3;
    *c++=0xFF;*c++=0x90; /* SOT stops */
    p = box(p,"jp2c",cs,c-cs);
    return p-out;
}

typedef struct FuzzSeed { uint8_t *data; size_t size; } FuzzSeed;

static int parse_exact(const uint8_t *data, size_t size)
{
    uint8_t *exact = malloc(size ? size : 1);
    int rsiz, mct, bad_off, bad_jp2, has_nlt3, cs_size;
    AVRational sar;
    NVJPEG2KStreamSignature sig;
    AVPacket pkt;
    if (!exact)
        return -1;
    memcpy(exact, data, size);
    parse_hints(exact, (int)size, &rsiz, &mct, &bad_off, &bad_jp2,
                &sar, &has_nlt3, &sig);
    pkt = (AVPacket){ exact, (int)size };
    attach_jp2_icc_profile(NULL, NULL, &pkt);
    (void)find_codestream(exact, (int)size, &cs_size);
    free(g_sd.data);
    g_sd.data = NULL;
    free(exact);
    return 0;
}

static int load_seed(const char *path, FuzzSeed *seed)
{
    FILE *file = fopen(path, "rb");
    long length;
    size_t read_size;
    if (!file)
        return -1;
    if (fseek(file, 0, SEEK_END) || (length = ftell(file)) < 0 || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return -1;
    }
    read_size = (size_t)length;
    if (read_size > 65536)
        read_size = 65536; /* Parser hints are in the bounded file header. */
    seed->data = malloc(read_size ? read_size : 1);
    if (!seed->data) {
        fclose(file);
        return -1;
    }
    seed->size = fread(seed->data, 1, read_size, file);
    fclose(file);
    return seed->size ? 0 : -1;
}

int main(int argc, char **argv)
{
    long iters = 200000;
    int argi = 1, corpus_count = 0;
    FuzzSeed *corpus = NULL;
    uint32_t s = 0xC0FFEE;
    long sig_hits = 0, sar_hits = 0;
    #define R() (s = s*1664525u+1013904223u, s>>8)

    if (argc > 1 && !strcmp(argv[1], "--probe-boundary")) {
        static const uint8_t malformed[] = { 0xFF, 0x4F, 0xFF, 0x52, 0xFF, 0xFF };
#ifdef _WIN32
        SYSTEM_INFO info;
        DWORD old_protection;
        GetSystemInfo(&info);
        uint8_t *pages = VirtualAlloc(NULL, (SIZE_T)info.dwPageSize * 2,
                                      MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!pages || !VirtualProtect(pages + info.dwPageSize, info.dwPageSize,
                                      PAGE_NOACCESS, &old_protection)) {
            if (pages) VirtualFree(pages, 0, MEM_RELEASE);
            fprintf(stderr, "could not allocate guard-page boundary probe\n");
            return 3;
        }
        uint8_t *guarded = pages + info.dwPageSize - sizeof(malformed);
        memcpy(guarded, malformed, sizeof(malformed));
        int rsiz, mct, bad_off, bad_jp2, has_nlt3;
        int cs_size;
        AVRational sar;
        NVJPEG2KStreamSignature sig;
        parse_hints(guarded, (int)sizeof(malformed), &rsiz, &mct, &bad_off,
                    &bad_jp2, &sar, &has_nlt3, &sig);
        (void)find_codestream(guarded, (int)sizeof(malformed), &cs_size);
        VirtualFree(pages, 0, MEM_RELEASE);
        puts("guard-page boundary probe completed");
        return 0;
#else
        if (parse_exact(malformed, sizeof(malformed)))
            return 2;
        puts("boundary probe completed");
        return 0;
#endif
    }
    if (argc > 1) {
        char *end = NULL;
        long parsed = strtol(argv[1], &end, 10);
        if (!end || *end || parsed <= 0) {
            fprintf(stderr, "invalid iteration count: %s\n", argv[1]);
            return 2;
        }
        iters = parsed;
        argi = 2;
    }
    corpus_count = argc - argi;
    if (corpus_count > 0) {
        corpus = calloc((size_t)corpus_count, sizeof(*corpus));
        if (!corpus)
            return 2;
        for (int i = 0; i < corpus_count; i++) {
            if (load_seed(argv[argi + i], &corpus[i])) {
                fprintf(stderr, "could not load corpus seed: %s\n", argv[argi + i]);
                return 2;
            }
        }
    }

    for (long it = 0; it < iters; it++) {
        uint8_t synthetic[4096], *buf, *source;
        size_t source_size;
        if (corpus_count && R() % (uint32_t)(corpus_count + 1)) {
            FuzzSeed *selected = &corpus[R() % (uint32_t)corpus_count];
            source = selected->data;
            source_size = selected->size;
        } else {
            source_size = build_seed(synthetic, (int)(it & 1));
            source = synthetic;
        }
        if (!source_size || source_size > INT_MAX)
            continue;
        buf = malloc(source_size);
        if (!buf)
            return 2;
        memcpy(buf, source, source_size);
        size_t n = source_size;
        int mutations = 1 + R() % 6;
        for (int m = 0; m < mutations; m++) {
            switch (R() % 5) {
            case 0: buf[R() % n] = (uint8_t)R(); break;
            case 1: buf[R() % n] ^= (uint8_t)(1u << (R() % 8)); break;
            case 2: {
                size_t pos = R() % n;
                if (pos + 4 <= n) {
                    uint32_t value = (R() & 1) ? 0xFFFFFFFFu : (R() & 0xFF);
                    put32(buf + pos, value);
                }
                break;
            }
            case 3: n = 1 + R() % n; break;
            case 4: {
                size_t pos = R() % n;
                if (pos + 2 <= n)
                    put16(buf + pos, R() & 1 ? 0xFFFF : (R() & 0xFFF));
                break;
            }
            }
        }
        /* Exact-size allocation lets AddressSanitizer detect parser over-reads. */
        uint8_t *exact = malloc(n ? n : 1);
        int rsiz, mct, bad_off, bad_jp2, has_nlt3, cs_size;
        AVRational sar;
        NVJPEG2KStreamSignature sig;
        AVPacket pkt;
        if (!exact) {
            free(buf);
            return 2;
        }
        memcpy(exact, buf, n);
        parse_hints(exact, (int)n, &rsiz, &mct, &bad_off, &bad_jp2,
                    &sar, &has_nlt3, &sig);
        if (sig.valid) sig_hits++;
        if (sar.num > 0) sar_hits++;
        pkt = (AVPacket){ exact, (int)n };
        attach_jp2_icc_profile(NULL, NULL, &pkt);
        (void)find_codestream(exact, (int)n, &cs_size);
        free(g_sd.data);
        g_sd.data = NULL;
        free(exact);
        free(buf);
    }
    for (int i = 0; i < corpus_count; i++)
        free(corpus[i].data);
    free(corpus);
    printf("fuzz done: %ld iterations, %d real seeds, sig_valid=%ld sar_set=%ld\n",
           iters, corpus_count, sig_hits, sar_hits);
    return 0;
}
