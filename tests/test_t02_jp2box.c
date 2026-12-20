#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <limits.h>

#define FFMIN(a,b) ((a) > (b) ? (b) : (a))

static uint32_t rb32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t rb64(const uint8_t *p)
{
    return ((uint64_t)rb32(p) << 32) | (uint64_t)rb32(p + 4);
}

static void wb32(uint8_t *p, uint32_t val)
{
    p[0] = (uint8_t)(val >> 24);
    p[1] = (uint8_t)(val >> 16);
    p[2] = (uint8_t)(val >> 8);
    p[3] = (uint8_t)val;
}

static void wb64(uint8_t *p, uint64_t val)
{
    wb32(p, (uint32_t)(val >> 32));
    wb32(p + 4, (uint32_t)val);
}

/*
 * Pure helper function matching exact implementation from nvjpeg2kdec.c
 */
static int find_codestream_ex(const uint8_t *data, size_t size, size_t *out_off, size_t *out_len)
{
    size_t off = 0;

    if (!data || size == 0) {
        *out_off = 0;
        *out_len = 0;
        return -1;
    }

    /* Raw J2K codestream starting with SOC marker (0xFF4F) */
    if (size >= 2 && data[0] == 0xFF && data[1] == 0x4F) {
        *out_off = 0;
        *out_len = size;
        return 0;
    }

    /* Valid JP2 signature check (12 bytes: 0x0000000C 'jP  \r\n\x87\n') */
    if (size < 12 || rb32(data) != 12 || memcmp(data + 4, "jP  ", 4) != 0) {
        *out_off = 0;
        *out_len = size;
        return -1;
    }

    while (off + 8 <= size) {
        size_t rem = size - off;
        uint32_t lbox = rb32(data + off);
        size_t header_len;
        size_t box_len;

        if (lbox == 1) {
            uint64_t xlbox;
            if (rem < 16)
                break;
            xlbox = rb64(data + off + 8);
            if (xlbox < 16 || xlbox > rem)
                break;
            header_len = 16;
            box_len = (size_t)xlbox;
        } else if (lbox == 0) {
            header_len = 8;
            box_len = rem;
        } else if (lbox >= 8) {
            if ((size_t)lbox > rem)
                break;
            header_len = 8;
            box_len = (size_t)lbox;
        } else {
            /* lbox in 2..7 is reserved/invalid by ISO/IEC 15444-1 Annex I */
            break;
        }

        if (memcmp(data + off + 4, "jp2c", 4) == 0) {
            size_t payload_off = off + header_len;
            size_t plen = box_len - header_len;
            if (payload_off <= size && plen > 0) {
                *out_off = payload_off;
                *out_len = plen;
                return 0;
            }
            break;
        }

        if (lbox == 0)
            break; /* Last box in file */

        off += box_len;
    }

    *out_off = 0;
    *out_len = size;
    return -1;
}

static void make_jp2_sig(uint8_t *buf)
{
    wb32(buf, 12);
    memcpy(buf + 4, "jP  ", 4);
    wb32(buf + 8, 0x0D0A870A);
}

int main(void)
{
    printf("=================================================================\n");
    printf("=== Test T02 Comprehensive Suite: JP2 Box & XLBox Parser      ===\n");
    printf("=================================================================\n");

    int failed = 0;
    size_t off = 0, len = 0;
    int ret = 0;

    /* ------------------------------------------------------------------
     * 2-01: signature + ftyp + jp2h + jp2c (все LBox обычные >= 8)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[256] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 20); memcpy(buf + 16, "ftyp", 4);  /* off 12..31 */
        wb32(buf + 32, 24); memcpy(buf + 36, "jp2h", 4);  /* off 32..55 */
        wb32(buf + 56, 40); memcpy(buf + 60, "jp2c", 4);  /* off 56..95 */
        buf[64] = 0xFF; buf[65] = 0x4F; /* SOC */
        
        ret = find_codestream_ex(buf, 100, &off, &len);
        int ok = (ret == 0 && off == 64 && len == 32);
        printf("[2-01] Standard LBox boxes: ret=%d, off=%zu, len=%zu -> %s\n",
               ret, off, len, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-02: jp2c с LBox=1, XLBox=16+N
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[256] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 1); memcpy(buf + 16, "jp2c", 4);
        wb64(buf + 20, 60); /* 16 byte header + 44 byte payload */
        buf[28] = 0xFF; buf[29] = 0x4F;
        
        ret = find_codestream_ex(buf, 100, &off, &len);
        int ok = (ret == 0 && off == 28 && len == 44);
        printf("[2-02] jp2c with LBox=1, XLBox=60: off=%zu, len=%zu -> %s\n",
               off, len, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-03: ДО jp2c стоит box с LBox=1 (xml/uuid), XLBox=16+k
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[256] = {0};
        make_jp2_sig(buf);
        /* Box with XLBox header: 12..47 (len=36) */
        wb32(buf + 12, 1); memcpy(buf + 16, "xml ", 4);
        wb64(buf + 20, 36);
        /* jp2c starts at 12 + 36 = 48 */
        wb32(buf + 48, 30); memcpy(buf + 52, "jp2c", 4);
        buf[56] = 0xFF; buf[57] = 0x4F;

        ret = find_codestream_ex(buf, 120, &off, &len);
        int ok = (ret == 0 && off == 56 && len == 22);
        printf("[2-03] XLBox preceding jp2c: next box found at off=%zu, len=%zu -> %s\n",
               off, len, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-04: jp2c с LBox=0 (последний box в файле, длина до EOF)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[128] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 0); memcpy(buf + 16, "jp2c", 4); /* payload from 20 to 128 (len 108) */
        buf[20] = 0xFF; buf[21] = 0x4F;

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret == 0 && off == 20 && len == 108);
        printf("[2-04] jp2c with LBox=0 (EOF box): off=%zu, len=%zu -> %s\n",
               off, len, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-05: LBox=0 у не-jp2c box -> итерация останавливается, jp2c дальше не ищется
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[128] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 0); memcpy(buf + 16, "xml ", 4); /* XML box extends to EOF */
        wb32(buf + 40, 20); memcpy(buf + 44, "jp2c", 4);

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret != 0);
        printf("[2-05] Non-jp2c box with LBox=0 stops scan: ret=%d -> %s\n",
               ret, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-06: LBox = 2..7 (невалидные значения) -> безопасный отказ без зацикливания
     * ------------------------------------------------------------------ */
    {
        int all_ok = 1;
        for (uint32_t invalid_lbox = 2; invalid_lbox <= 7; invalid_lbox++) {
            uint8_t buf[64] = {0};
            make_jp2_sig(buf);
            wb32(buf + 12, invalid_lbox); memcpy(buf + 16, "free", 4);
            ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
            if (ret == 0) all_ok = 0;
        }
        printf("[2-06] Reserved LBox values (2..7) rejected: %s\n", all_ok ? "PASS" : "FAIL");
        if (!all_ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-07: XLBox < 16 (невалидный размер 64-битного бокса)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[64] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 1); memcpy(buf + 16, "jp2c", 4);
        wb64(buf + 20, 15); /* Invalid: must be >= 16 */
        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret != 0);
        printf("[2-07] XLBox < 16 rejected: ret=%d -> %s\n", ret, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-08: XLBox = 16 (пустой payload)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[128] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 1); memcpy(buf + 16, "free", 4);
        wb64(buf + 20, 16); /* Empty box: 16 bytes total */
        wb32(buf + 28, 20); memcpy(buf + 32, "jp2c", 4); /* jp2c follows */
        buf[36] = 0xFF; buf[37] = 0x4F;

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret == 0 && off == 36);
        printf("[2-08] Preceding XLBox=16 (0 payload) skipped cleanly: off=%zu -> %s\n",
               off, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-09: XLBox > remaining (включая 2^32, 2^63)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[64] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 1); memcpy(buf + 16, "jp2c", 4);
        wb64(buf + 20, 0x8000000000000000ULL); /* 2^63 */

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret != 0);
        printf("[2-09] Gigantic XLBox > remaining rejected safely: ret=%d -> %s\n",
               ret, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-10: LBox > INT_MAX (например 0xFFFFFFF8)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[64] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 0xFFFFFFF8U); memcpy(buf + 16, "jp2c", 4);

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret != 0);
        printf("[2-10] LBox > INT_MAX rejected without integer overflow: ret=%d -> %s\n",
               ret, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-11: Усеченные заголовки (0..7 байт, 8..15 байт при LBox=1)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[16] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 1); /* Incomplete XLBox: requires 16 bytes (12..27), but only 16 bytes total in file (4 bytes of box) */

        ret = find_codestream_ex(buf, 15, &off, &len);
        int ok = (ret != 0);
        printf("[2-11] Truncated XLBox header rejected: ret=%d -> %s\n",
               ret, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-12: 1000+ box'ов перед jp2c (O(n) сканирование)
     * ------------------------------------------------------------------ */
    {
        size_t nboxes = 1000;
        size_t total_size = 12 + nboxes * 8 + 20;
        uint8_t *large_buf = (uint8_t *)calloc(total_size, 1);
        make_jp2_sig(large_buf);
        size_t cur = 12;
        for (size_t i = 0; i < nboxes; i++) {
            wb32(large_buf + cur, 8);
            memcpy(large_buf + cur + 4, "free", 4);
            cur += 8;
        }
        wb32(large_buf + cur, 20);
        memcpy(large_buf + cur + 4, "jp2c", 4);
        large_buf[cur + 8] = 0xFF; large_buf[cur + 9] = 0x4F;

        ret = find_codestream_ex(large_buf, total_size, &off, &len);
        int ok = (ret == 0 && off == cur + 8);
        printf("[2-12] 1000 boxes scanned efficiently: off=%zu -> %s\n",
               off, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
        free(large_buf);
    }

    /* ------------------------------------------------------------------
     * 2-13: jp2c отсутствует
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[64] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 16); memcpy(buf + 16, "ftyp", 4);
        wb32(buf + 28, 16); memcpy(buf + 32, "jp2h", 4);

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret != 0);
        printf("[2-13] Missing jp2c cleanly reports not found: ret=%d -> %s\n",
               ret, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-14: Raw J2K codestream (starts with SOC 0xFF4F)
     * ------------------------------------------------------------------ */
    {
        uint8_t raw[16] = { 0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x26 };
        ret = find_codestream_ex(raw, sizeof(raw), &off, &len);
        int ok = (ret == 0 && off == 0 && len == sizeof(raw));
        printf("[2-14] Raw J2K stream preserved: off=%zu, len=%zu -> %s\n",
               off, len, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-15: Два jp2c подряд (выбирается первый)
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[128] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 20); memcpy(buf + 16, "jp2c", 4); /* First jp2c, len=12 payload */
        buf[20] = 0xFF; buf[21] = 0x4F;
        wb32(buf + 32, 20); memcpy(buf + 36, "jp2c", 4); /* Second jp2c */

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret == 0 && off == 20 && len == 12);
        printf("[2-15] Multiple jp2c selects first: off=%zu, len=%zu -> %s\n",
               off, len, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-16: Внутри jp2h лежат байты, похожие на "jp2c"
     * Итератор не должен заглядывать внутрь superbox jp2h!
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[128] = {0};
        make_jp2_sig(buf);
        /* jp2h box of size 40 */
        wb32(buf + 12, 40); memcpy(buf + 16, "jp2h", 4);
        /* Put "jp2c" inside jp2h payload at offset 24 */
        wb32(buf + 24, 10); memcpy(buf + 28, "jp2c", 4);
        /* Real jp2c at offset 52 */
        wb32(buf + 52, 20); memcpy(buf + 56, "jp2c", 4);
        buf[60] = 0xFF; buf[61] = 0x4F;

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        int ok = (ret == 0 && off == 60);
        printf("[2-16] Sub-box faux jp2c in jp2h skipped: off=%zu -> %s\n",
               off, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-17: jp2c payload не начинается с 0xFF4F
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[64] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 20); memcpy(buf + 16, "jp2c", 4);
        buf[20] = 0x00; buf[21] = 0x00; /* Invalid payload header */

        ret = find_codestream_ex(buf, sizeof(buf), &off, &len);
        /* find_codestream locates jp2c container; validation is recorded */
        int ok = (ret == 0 && off == 20 && len == 12);
        printf("[2-17] jp2c non-SOC payload container located: off=%zu -> %s\n",
               off, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    /* ------------------------------------------------------------------
     * 2-18: Интеграция с реальной структурой JP2
     * ------------------------------------------------------------------ */
    {
        uint8_t buf[256] = {0};
        make_jp2_sig(buf);
        wb32(buf + 12, 20); memcpy(buf + 16, "ftyp", 4);
        wb32(buf + 32, 32); memcpy(buf + 36, "jp2h", 4);
        wb32(buf + 40, 24); memcpy(buf + 44, "ihdr", 4);
        wb32(buf + 64, 40); memcpy(buf + 68, "jp2c", 4);
        buf[72] = 0xFF; buf[73] = 0x4F; /* SOC */
        buf[74] = 0xFF; buf[75] = 0x51; /* SIZ */

        ret = find_codestream_ex(buf, 120, &off, &len);
        int ok = (ret == 0 && off == 72 && buf[off] == 0xFF && buf[off+1] == 0x4F);
        printf("[2-18] Full JP2 container integration: off=%zu -> %s\n",
               off, ok ? "PASS" : "FAIL");
        if (!ok) failed++;
    }

    printf("=================================================================\n");
    if (failed == 0) {
        printf(">>> ALL T02 AUDIT TESTS COMPLETED SUCCESSFULLY (0 FAILS) <<<\n");
    } else {
        printf(">>> T02 AUDIT FAILED WITH %d FAILURES <<<\n", failed);
    }
    printf("=================================================================\n");

    return failed;
}
