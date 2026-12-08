/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Host unit test for src/rtw89/r89_fw.c container & FW-element parser against
 * the real bin/firmware/RTL8852AE.FW firmware file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t  UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
#define FAR

#define R89_HOST_TEST 1
#include "../../src/rtw89/r89.h"
#include "../../src/rtw89/r89_fw.c"

typedef struct {
    const unsigned char *buf;
    ULONG len;
} mem_ctx_t;

static int mem_rd(void *vctx, ULONG off, void *dst, ULONG len)
{
    mem_ctx_t *c = (mem_ctx_t *)vctx;
    if (off > c->len || len > c->len - off)
        return -1;
    memcpy(dst, c->buf + off, len);
    return 0;
}

static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        g_fail++; \
    } \
} while (0)

int main(int argc, char **argv)
{
    const char *path = (argc > 1) ? argv[1] : "../../bin/firmware/RTL8852AE.FW";
    FILE *fp = fopen(path, "rb");
    long sz;
    unsigned char *buf;
    mem_ctx_t ctx;
    r89_fw_info_t info;
    unsigned char bad[128];
    int rc;

    if (!fp) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    buf = (unsigned char *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        fprintf(stderr, "read failed\n");
        fclose(fp);
        return 1;
    }
    fclose(fp);

    ctx.buf = buf;
    ctx.len = (ULONG)sz;

    /* 1. B-cut (cv=1) */
    rc = r89_fw_parse_cb(mem_rd, &ctx, ctx.len, R89_CHIP_CBV, &info);
    CHECK(rc == 0, "B-cut parse ok");
    CHECK(info.selected_cv == 1, "B-cut selected_cv == 1");
    CHECK(info.fw_off == 0x50UL, "B-cut fw_off == 0x50");
    CHECK(info.fw_size == 0x5E840UL, "B-cut fw_size == 0x5E840");
    CHECK(info.sec_num == 3, "B-cut sec_num == 3");
    CHECK(info.hdr_len == 32UL + 3UL * 16UL, "B-cut hdr_len == 80");
    CHECK(info.elm_count == 10, "B-cut elm_count == 10");
    CHECK(info.bb_reg.size == 10136UL, "BB_REG size == 10136");
    CHECK(info.radio_a.size == 230952UL, "RADIO_A size == 230952");
    CHECK(info.radio_b.size == 233008UL, "RADIO_B size == 233008");
    CHECK(info.rf_nctl.size == 8288UL, "RF_NCTL size == 8288");
    CHECK(info.txpwr_byrate.size == 216UL, "TXPWR_BY_RATE size == 216");
    CHECK(info.bb_gain.size == 600UL, "BB_GAIN size == 600");

    /* 2. C-cut (cv=2) */
    rc = r89_fw_parse_cb(mem_rd, &ctx, ctx.len, R89_CHIP_CCV, &info);
    CHECK(rc == 0, "C-cut parse ok");
    CHECK(info.selected_cv == 2, "C-cut selected_cv == 2");
    CHECK(info.fw_off == 0x5E890UL, "C-cut fw_off == 0x5E890");
    CHECK(info.fw_size == 0x5E500UL, "C-cut fw_size == 0x5E500");
    CHECK(info.sec_num == 3, "C-cut sec_num == 3");
    CHECK(info.elm_count == 10, "C-cut elm_count == 10");

    /* 3. Newer cut fallback (cv=3 -> picks highest <= cv, which is C-cut cv=2) */
    rc = r89_fw_parse_cb(mem_rd, &ctx, ctx.len, R89_CHIP_CDV, &info);
    CHECK(rc == 0, "D-cut fallback parse ok");
    CHECK(info.selected_cv == 2, "D-cut fallback selects cv=2");

    /* 4. Reject truncated / wrong-chip data */
    {
        r89_fw_info_t bad_info;
        memset(bad, 0, sizeof(bad));
        ctx.buf = bad;
        ctx.len = sizeof(bad);
        rc = r89_fw_parse_cb(mem_rd, &ctx, ctx.len, 1, &bad_info);
        CHECK(rc != 0, "Zero buffer rejected");
    }

    free(buf);
    if (g_fail == 0) {
        printf("PASSED: 0 failures (RTL8852AE.FW ver=%u.%u.%u.%u, sections=%u, elms=%d)\n",
               info.ver_maj, info.ver_min, info.ver_sub, info.ver_idx,
               info.sec_num, info.elm_count);
        return 0;
    }
    return 1;
}
