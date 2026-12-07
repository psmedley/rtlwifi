/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89_fw.c - Firmware container/element parser, FWDL downloader, and H2C
 *            command builders for Realtek RTL8852AE.
 *
 * Derived from Linux drivers/net/wireless/realtek/rtw89/fw.c & cam.c.
 *
 * NOTE: r89_fw_parse_cb() is self-contained and compiles cleanly on host
 * Linux with -DR89_HOST_TEST for automated validation against RTL8852AE.FW.
 */
#ifndef R89_HOST_TEST
#include "r89.h"
#endif

static ULONG r89_le32(const UCHAR *p)
{
    return (ULONG)p[0]
         | ((ULONG)p[1] << 8)
         | ((ULONG)p[2] << 16)
         | ((ULONG)p[3] << 24);
}

/*
 * Parse a Realtek rtw89 multi-firmware container (rtw8852a_fw-1.bin) or a
 * raw legacy v0 firmware image using an abstract read callback `rd`.
 *
 * Populates:
 *  - selected NORMAL firmware offset, size, version, and section table
 *  - offsets & sizes of all trailing RTW89_FW_ELEMENT_* blocks (BB, RF, NCTL,
 *    TXPWR, BB_GAIN) so the driver can stream them directly out of g_fwblob.
 */
int r89_fw_parse_cb(r89_blob_read_fn rd, void *ctx, ULONG total_len,
                    UCHAR cv, r89_fw_info_t *out)
{
    UCHAR hdr[32];
    UCHAR ent[16];
    ULONG fw_off = 0, fw_size = total_len;
    ULONG elm_start = 0;
    ULONG pos, bin_off;
    ULONG w0, w1, w3, w6, w7;
    ULONG base_hdr_len;
    int i, fw_nr;
    int found = 0;
    UCHAR best_cv = 0;
    UCHAR sec_num;

    if (!rd || !out || total_len < 64UL)
        return -1;

    /* Zero out */
    {
        UCHAR *z = (UCHAR *)out;
        ULONG k;
        for (k = 0; k < sizeof(*out); k++)
            z[k] = 0;
    }

    if (rd(ctx, 0UL, hdr, 16UL) != 0)
        return -2;

    if (hdr[0] == R89_MFW_SIG) {
        fw_nr = (int)hdr[1];
        if (fw_nr <= 0 || fw_nr > 16)
            return -3;
        if ((ULONG)(16 + fw_nr * 16) > total_len)
            return -4;

        for (i = 0; i < fw_nr; i++) {
            UCHAR e_cv, e_type;
            ULONG e_off, e_sz, e_end;
            if (rd(ctx, (ULONG)(16 + i * 16), ent, 16UL) != 0)
                return -5;
            e_cv   = ent[0];
            e_type = ent[1];
            e_off  = r89_le32(ent + 4);
            e_sz   = r89_le32(ent + 8);
            e_end  = e_off + e_sz;
            if (e_end > total_len || e_sz < 48UL)
                return -6;
            if (e_end > elm_start)
                elm_start = e_end;

            if (e_type == R89_FW_TYPE_NORMAL) {
                /* Exact CV match wins immediately; else pick highest CV <= target,
                 * or fallback to first NORMAL entry if chip CV < all entries. */
                if (e_cv == cv) {
                    fw_off = e_off;
                    fw_size = e_sz;
                    best_cv = e_cv;
                    found = 1;
                } else if (!found || (best_cv != cv && e_cv <= cv && e_cv >= best_cv)) {
                    fw_off = e_off;
                    fw_size = e_sz;
                    best_cv = e_cv;
                    found = 1;
                }
            }
        }
        if (!found)
            return -7;
        out->selected_cv = best_cv;
    } else {
        /* Raw legacy single-FW image */
        fw_off = 0UL;
        fw_size = total_len;
        elm_start = total_len;
        out->selected_cv = cv;
    }

    out->fw_off = fw_off;
    out->fw_size = fw_size;

    /* Parse 32-byte v0 firmware header */
    if (rd(ctx, fw_off, hdr, 32UL) != 0)
        return -8;

    w0 = r89_le32(hdr + 0);
    w1 = r89_le32(hdr + 4);
    w3 = r89_le32(hdr + 12);
    w6 = r89_le32(hdr + 24);
    w7 = r89_le32(hdr + 28);

    /* Sanity check chip ID 0x8852 in w0[31:16] */
    if (((w0 >> 16) & 0xFFFFUL) != 0x8852UL)
        return -9;

    out->ver_maj = (UCHAR)(w1 & 0xFFUL);
    out->ver_min = (UCHAR)((w1 >> 8) & 0xFFUL);
    out->ver_sub = (UCHAR)((w1 >> 16) & 0xFFUL);
    out->ver_idx = (UCHAR)((w1 >> 24) & 0xFFUL);

    sec_num = (UCHAR)((w6 >> 8) & 0xFFUL);
    if (sec_num == 0 || sec_num > R89_FWDL_MAX_SECTIONS)
        return -10;
    out->sec_num = sec_num;

    base_hdr_len = 32UL + (ULONG)sec_num * 16UL;
    if (base_hdr_len > fw_size)
        return -11;

    out->hdr_len = base_hdr_len;
    out->part_size = R89_FWDL_PKT_LEN;

    bin_off = fw_off + base_hdr_len;
    if ((w7 >> 16) & 1UL) {
        /* Dynamic header present (not expected on 8852A v0, handle safely) */
        ULONG total_hdr = (w3 >> 16) & 0xFFUL;
        if (total_hdr > base_hdr_len && total_hdr <= fw_size)
            bin_off = fw_off + total_hdr;
    }

    for (i = 0; i < (int)sec_num; i++) {
        ULONG sw0, sw1, slen;
        UCHAR has_ck;
        if (rd(ctx, fw_off + 32UL + (ULONG)i * 16UL, ent, 16UL) != 0)
            return -12;
        sw0 = r89_le32(ent + 0);
        sw1 = r89_le32(ent + 4);
        slen = sw1 & 0x00FFFFFFUL;
        has_ck = (UCHAR)((sw1 >> 28) & 1UL);
        if (has_ck)
            slen += 8UL;
        if (bin_off + slen > fw_off + fw_size)
            return -13;

        out->sec[i].dladdr    = sw0 & 0x1FFFFFFFUL;
        out->sec[i].blob_off  = bin_off;
        out->sec[i].len       = slen;
        out->sec[i].type      = (UCHAR)((sw1 >> 24) & 0x0FUL);
        out->sec[i].has_cksum = has_ck;
        bin_off += slen;
    }

    if (bin_off != fw_off + fw_size)
        return -14;

    /* Scan trailing RTW89_FW_ELEMENT_* blocks (32B header + 16B aligned) */
    pos = elm_start;
    while (pos + 32UL <= total_len) {
        ULONG eid, esz, step;
        if (rd(ctx, pos, hdr, 32UL) != 0)
            break;
        eid = r89_le32(hdr + 0);
        esz = r89_le32(hdr + 4);
        if (esz == 0 || pos + 32UL + esz > total_len)
            break;

        out->elm_count++;
        switch (eid) {
        case R89_ELM_BB_REG:
            out->bb_reg.off = pos + 32UL;
            out->bb_reg.size = esz;
            break;
        case R89_ELM_RF_RADIO_A:
            out->radio_a.off = pos + 32UL;
            out->radio_a.size = esz;
            break;
        case R89_ELM_RF_RADIO_B:
            out->radio_b.off = pos + 32UL;
            out->radio_b.size = esz;
            break;
        case R89_ELM_RF_NCTL:
            out->rf_nctl.off = pos + 32UL;
            out->rf_nctl.size = esz;
            break;
        case R89_ELM_TXPWR_BY_RATE:
            out->txpwr_byrate.off = pos + 32UL;
            out->txpwr_byrate.size = esz;
            break;
        case R89_ELM_BB_GAIN:
            out->bb_gain.off = pos + 32UL;
            out->bb_gain.size = esz;
            break;
        default:
            break;
        }
        step = 32UL + ((esz + 15UL) & ~15UL);
        pos += step;
    }

    return 0;
}

#ifndef R89_HOST_TEST

static void r89_put32(UCHAR *p, ULONG v)
{
    p[0] = (UCHAR)(v & 0xFFUL);
    p[1] = (UCHAR)((v >> 8) & 0xFFUL);
    p[2] = (UCHAR)((v >> 16) & 0xFFUL);
    p[3] = (UCHAR)((v >> 24) & 0xFFUL);
}

r89_fw_info_t g89_fw;
UCHAR         g89_h2c_seq = 0;
ULONG         g89_h2c_sent = 0;

/* Scratch buffer for FW download chunks & H2C construction */
static UCHAR g89_fw_buf[2048];

static int r89_blob_reader(void *ctx, ULONG off, void *dst, ULONG len)
{
    (void)ctx;
    return blob_read(&g_fwblob, off, (UCHAR *)dst, (USHORT)len);
}

int r89_fw_parse_blob(UCHAR cv)
{
    if (!g_fwblob.done || !g_fwblob.len)
        return -1;
    return r89_fw_parse_cb(r89_blob_reader, (void *)0, g_fwblob.len, cv, &g89_fw);
}

/* ---- WCPU / FWDL ---- */

static void r89_disable_wdt(void)
{
    ULONG v;
    r89_mac_mem_w32(CPU_LOCAL_BASE_ADDR, R_AX_WDT_CTRL, 0UL);
    v = r89_mac_mem_r32(CPU_LOCAL_BASE_ADDR, R_AX_WDT_STATUS);
    v |= B_AX_FS_WDT_INT;
    v &= ~B_AX_FS_WDT_INT_MSK;
    r89_mac_mem_w32(CPU_LOCAL_BASE_ADDR, R_AX_WDT_STATUS, v);
}

static void r89_disable_cpu(void)
{
    g89_fw_ok = 0;
    r89_w32_clr(R_AX_PLATFORM_ENABLE, B_AX_WCPU_EN);
    r89_w32_clr(R_AX_WCPU_FW_CTRL,
                B_AX_WCPU_FWDL_EN | B_AX_H2C_PATH_RDY | B_AX_FWDL_PATH_RDY);
    r89_w32_clr(R_AX_SYS_CLK_CTRL, B_AX_CPU_CLK_EN);
    r89_disable_wdt();
    r89_w32_clr(R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
    r89_w32_set(R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
}

static int r89_enable_cpu(void)
{
    ULONG v;
    if (r89_r32(R_AX_PLATFORM_ENABLE) & B_AX_WCPU_EN)
        return -1;

    r89_w32(R_AX_UDM1, 0UL);
    r89_w32(R_AX_UDM2, 0UL);
    r89_w32(R_AX_HALT_H2C_CTRL, 0UL);
    r89_w32(R_AX_HALT_C2H_CTRL, 0UL);
    r89_w32(R_AX_HALT_H2C, 0UL);
    r89_w32(R_AX_HALT_C2H, 0UL);

    r89_w32_set(R_AX_SYS_CLK_CTRL, B_AX_CPU_CLK_EN);

    v = r89_r32(R_AX_WCPU_FW_CTRL);
    v &= ~(B_AX_WCPU_FWDL_EN | B_AX_H2C_PATH_RDY | B_AX_FWDL_PATH_RDY |
           B_AX_WCPU_FWDL_STS_MSK);
    v |= B_AX_WCPU_FWDL_EN;
    r89_w32(R_AX_WCPU_FW_CTRL, v);

    r89_w16_mask(R_AX_BOOT_REASON, B_AX_BOOT_REASON_MASK, 0U);
    r89_w32_set(R_AX_PLATFORM_ENABLE, B_AX_WCPU_EN);
    return 0;
}

static int r89_fwdl_check_path(int h2c_path)
{
    UCHAR bit = h2c_path ? (UCHAR)B_AX_H2C_PATH_RDY : (UCHAR)B_AX_FWDL_PATH_RDY;
    return r89_poll8(R_AX_WCPU_FW_CTRL, bit, bit, 200000UL);
}

static int r89_fw_check_rdy(void)
{
    ULONG i;
    for (i = 0; i < 200000UL; i++) {
        ULONG st = (r89_r32(R_AX_WCPU_FW_CTRL) & B_AX_WCPU_FWDL_STS_MSK)
                   >> B_AX_WCPU_FWDL_STS_SH;
        if (st == R89_FWDL_WCPU_RDY) {
            g89_fw_ok = 1;
            return 0;
        }
        dd_udelay(2);
    }
    return -1;
}

static int r89_fw_dl_once(void)
{
    ULONG hdr_len = g89_fw.hdr_len;
    ULONG w7;
    int s, rc;

    r89_disable_cpu();
    if (r89_enable_cpu() != 0)
        return -1;

    if (r89_fwdl_check_path(1) != 0)
        return -2;

    if (hdr_len + 8UL > sizeof(g89_fw_buf))
        return -3;

    /* Build H2C header (8B) + FW header (hdr_len) */
    fmemset(g89_fw_buf, 0, (USHORT)(hdr_len + 8UL));
    /* hdr0: CAT=1(MAC), CL=3(FWDL), FUNC=0(FWHDR_DL), TYPE=0, SEQ=g89_h2c_seq */
    r89_put32(g89_fw_buf + 0,
              (1UL) | (3UL << 2) | (0UL << 8) | ((ULONG)g89_h2c_seq << 24));
    /* hdr1: TOTAL_LEN = hdr_len + 8 */
    r89_put32(g89_fw_buf + 4, (hdr_len + 8UL) & 0x3FFFUL);

    if (blob_read(&g_fwblob, g89_fw.fw_off, g89_fw_buf + 8, (USHORT)hdr_len) != 0)
        return -4;

    /* Tweak w7[15:0] = part_size (2020) as Linux __rtw89_fw_download_tweak_hdr_v0 does */
    w7 = r89_le32(g89_fw_buf + 8 + 28);
    w7 = (w7 & ~0xFFFFUL) | (g89_fw.part_size & 0xFFFFUL);
    r89_put32(g89_fw_buf + 8 + 28, w7);

    rc = r89_tx_fwcmd(g89_fw_buf, (USHORT)(hdr_len + 8UL), 0);
    if (rc != 0)
        return -5;

    if (r89_fwdl_check_path(0) != 0)
        return -6;

    r89_w32(R_AX_HALT_H2C_CTRL, 0UL);
    r89_w32(R_AX_HALT_C2H_CTRL, 0UL);

    /* Stream each FW section in chunks of part_size (2020 bytes) */
    for (s = 0; s < (int)g89_fw.sec_num; s++) {
        ULONG off = g89_fw.sec[s].blob_off;
        ULONG rem = g89_fw.sec[s].len;
        while (rem > 0UL) {
            ULONG chunk = (rem > g89_fw.part_size) ? g89_fw.part_size : rem;
            if (blob_read(&g_fwblob, off, g89_fw_buf, (USHORT)chunk) != 0)
                return -7;
            rc = r89_tx_fwcmd(g89_fw_buf, (USHORT)chunk, 1);
            if (rc != 0)
                return -8;
            off += chunk;
            rem -= chunk;
        }
    }

    g89_h2c_seq = 0;
    dd_msleep(5);

    if (r89_fw_check_rdy() != 0)
        return -9;

    return 0;
}

int r89_fw_download(void)
{
    int retry, rc = -1;
    for (retry = 0; retry < 3; retry++) {
        rc = r89_fw_dl_once();
        if (rc == 0)
            return 0;
        dd_msleep(10);
    }
    return rc;
}

/* ---- H2C command sender & builders ---- */

int r89_h2c_send(UCHAR cat, UCHAR cl, UCHAR func,
                 int rack, int dack, const UCHAR *body, USHORT body_len)
{
    ULONG hdr0, hdr1;
    USHORT total = (USHORT)(body_len + 8U);

    if (!g89_fw_ok)
        return -1;
    if (total > sizeof(g89_fw_buf))
        return -2;

    if ((g89_h2c_seq & 3U) == 0)
        rack = 1;

    hdr0 = ((ULONG)(cat & 0x03U))
         | ((ULONG)(cl & 0x3FU) << 2)
         | ((ULONG)func << 8)
         | ((ULONG)g89_h2c_seq << 24);
    hdr1 = ((ULONG)total & 0x3FFFUL)
         | (rack ? 0x00004000UL : 0UL)
         | (dack ? 0x00008000UL : 0UL);

    r89_put32(g89_fw_buf + 0, hdr0);
    r89_put32(g89_fw_buf + 4, hdr1);
    if (body_len && body)
        fmemcpy(g89_fw_buf + 8, (UCHAR *)body, body_len);

    g89_h2c_seq++;
    g89_h2c_sent++;
    return r89_tx_fwcmd(g89_fw_buf, total, 0);
}

int r89_h2c_role_maintain(UCHAR mac_id, UCHAR upd_mode)
{
    UCHAR p[4];
    ULONG w0;
    /* self_role=0 (CLIENT), wifi_role=1 (STATION), band=0, port=0 */
    w0 = (ULONG)mac_id
       | (0UL << 8)
       | ((ULONG)(upd_mode & 7U) << 10)
       | (1UL << 13)
       | (0UL << 17)
       | (0UL << 19);
    r89_put32(p, w0);
    return r89_h2c_send(1, 8, 4, 0, 1, p, 4);
}

int r89_h2c_join_info(UCHAR mac_id, int disconn, UCHAR net_type)
{
    UCHAR p[4];
    ULONG w0;
    /* wmm=0, tgr=0, ishesta=0, port=0, wifi_role=1(STA), self_role=0(CLIENT) */
    w0 = (ULONG)mac_id
       | ((disconn ? 1UL : 0UL) << 8)
       | (0UL << 9)
       | (0UL << 21)
       | ((ULONG)(net_type & 3U) << 24)
       | (1UL << 26)
       | (0UL << 30);
    r89_put32(p, w0);
    return r89_h2c_send(1, 8, 0, 0, 1, p, 4);
}

static UCHAR r89_addr_hash(const UCHAR *mac)
{
    return (UCHAR)(mac[0] ^ mac[1] ^ mac[2] ^ mac[3] ^ mac[4] ^ mac[5]);
}

int r89_h2c_addr_cam(UCHAR mac_id, int valid, UCHAR net_type,
                     const UCHAR *sma, const UCHAR *bssid, USHORT aid,
                     UCHAR sec_valid_mask, const UCHAR *sec_ent,
                     const UCHAR *sec_keyid)
{
    UCHAR p[60]; /* struct rtw89_h2c_addr_cam_v0 = 15 dwords */
    UCHAR sma_hash, tma_hash;
    UCHAR se[7], sk[7];
    ULONG w;
    int i;

    fmemset(p, 0, sizeof(p));
    for (i = 0; i < 7; i++) {
        se[i] = sec_ent   ? sec_ent[i]   : 0;
        sk[i] = sec_keyid ? sec_keyid[i] : 0;
    }

    sma_hash = r89_addr_hash(sma);
    tma_hash = r89_addr_hash(bssid);

    /* w1: idx=0, offset=0, len=0x40 (ADDR_CAM_ENT_SIZE) */
    r89_put32(p + 4, (0UL) | (0UL << 8) | (0x40UL << 16));

    /* w2: valid, net_type, bcn_hit_cond=0, hit_rule=2 (A1&A3/BSSID),
     * bb_sel=0, addr_mask=0, mask_sel=0, sma_hash, tma_hash */
    w = (valid ? 1UL : 0UL)
      | ((ULONG)(net_type & 3U) << 1)
      | (0UL << 3)
      | (2UL << 5)
      | ((ULONG)sma_hash << 16)
      | ((ULONG)tma_hash << 24);
    r89_put32(p + 8, w);

    /* w3: bssid_cam_idx = 0 */
    r89_put32(p + 12, 0UL);

    /* w4: sma[0..3] */
    r89_put32(p + 16,
              (ULONG)sma[0] | ((ULONG)sma[1] << 8) |
              ((ULONG)sma[2] << 16) | ((ULONG)sma[3] << 24));
    /* w5: sma[4..5], tma[0..1] */
    r89_put32(p + 20,
              (ULONG)sma[4] | ((ULONG)sma[5] << 8) |
              ((ULONG)bssid[0] << 16) | ((ULONG)bssid[1] << 24));
    /* w6: tma[2..5] */
    r89_put32(p + 24,
              (ULONG)bssid[2] | ((ULONG)bssid[3] << 8) |
              ((ULONG)bssid[4] << 16) | ((ULONG)bssid[5] << 24));

    /* w8: macid, port_int=0, tsf_sync=0, tgt_ind=1(host), frm_tgt_ind=1(host) */
    w = (ULONG)mac_id | (1UL << 24) | (1UL << 27);
    r89_put32(p + 32, w);

    /* w9: aid12, sec_ent_mode=0 (NORMAL), sec_ent0..6_keyid */
    w = ((ULONG)(aid & 0x0FFFU))
      | ((ULONG)(sk[0] & 3U) << 18)
      | ((ULONG)(sk[1] & 3U) << 20)
      | ((ULONG)(sk[2] & 3U) << 22)
      | ((ULONG)(sk[3] & 3U) << 24)
      | ((ULONG)(sk[4] & 3U) << 26)
      | ((ULONG)(sk[5] & 3U) << 28)
      | ((ULONG)(sk[6] & 3U) << 30);
    r89_put32(p + 36, w);

    /* w10: sec_ent_valid[7:0], sec_ent[0..2] */
    w = (ULONG)sec_valid_mask
      | ((ULONG)se[0] << 8)
      | ((ULONG)se[1] << 16)
      | ((ULONG)se[2] << 24);
    r89_put32(p + 40, w);

    /* w11: sec_ent[3..6] */
    w = (ULONG)se[3]
      | ((ULONG)se[4] << 8)
      | ((ULONG)se[5] << 16)
      | ((ULONG)se[6] << 24);
    r89_put32(p + 44, w);

    /* w12: bssid_cam idx=0, offset=0, len=8 (BSSID_CAM_ENT_SIZE) */
    r89_put32(p + 48, (0UL) | (0UL << 8) | (8UL << 16));

    /* w13: bssid_valid, bb_sel=0, bssid_mask=0x3F (match all 6B), bssid[0..1] */
    w = (valid ? 1UL : 0UL)
      | (0x3FUL << 2)
      | ((ULONG)bssid[0] << 16)
      | ((ULONG)bssid[1] << 24);
    r89_put32(p + 52, w);

    /* w14: bssid[2..5] */
    r89_put32(p + 56,
              (ULONG)bssid[2] | ((ULONG)bssid[3] << 8) |
              ((ULONG)bssid[4] << 16) | ((ULONG)bssid[5] << 24));

    return r89_h2c_send(1, 6, 0, 0, 1, p, 60);
}

/* H2C_CMC_TBL_LEN = 68 bytes (1 ctrl dword + 8 val dwords + 8 mask dwords) */
static void cmc_set(UCHAR *tbl, int dw, ULONG mask, ULONG val)
{
    ULONG cur_v = r89_le32(tbl + (dw + 1) * 4);
    ULONG cur_m = r89_le32(tbl + (dw + 9) * 4);
    ULONG sh = 0, m = mask;
    while (m && (m & 1UL) == 0) {
        m >>= 1;
        sh++;
    }
    cur_v = (cur_v & ~mask) | ((val << sh) & mask);
    cur_m |= mask;
    r89_put32(tbl + (dw + 1) * 4, cur_v);
    r89_put32(tbl + (dw + 9) * 4, cur_m);
}

int r89_h2c_default_cmac_tbl(UCHAR mac_id)
{
    UCHAR tbl[68];
    fmemset(tbl, 0, sizeof(tbl));
    /* c0: macid | op(1) */
    r89_put32(tbl, ((ULONG)(mac_id & 0x7FU)) | 0x80UL);
    /* Verified against Linux rtw89/fw.h SET_CMC_TBL_* (dw = dword offset - 1):
     *  table+5 (dw=4): TXPWR_MODE = GENMASK(11,9)
     *  table+6 (dw=5): NTX_PATH_EN = GENMASK(19,16), PATH_MAP_A = GENMASK(21,20),
     *                  PATH_MAP_B = GENMASK(23,22), ANTSEL_A..D = GENMASK(31,28) */
    cmc_set(tbl, 4, 0x00000E00UL, 0UL);   /* TXPWR_MODE = 0 */
    cmc_set(tbl, 5, 0x000F0000UL, 3UL);   /* NTX_PATH_EN = path A+B */
    cmc_set(tbl, 5, 0x00300000UL, 0UL);   /* PATH_MAP_A = 0 */
    cmc_set(tbl, 5, 0x00C00000UL, 1UL);   /* PATH_MAP_B = 1 */
    cmc_set(tbl, 5, 0xF0000000UL, 0UL);   /* ANTSEL_A..D = 0 */
    return r89_h2c_send(1, 5, 2, 0, 1, tbl, 68);
}

int r89_h2c_assoc_cmac_tbl(UCHAR mac_id, int is_5g)
{
    UCHAR tbl[68];
    ULONG lowest = is_5g ? (ULONG)R89_RATE_OFDM6 : (ULONG)R89_RATE_CCK1;
    fmemset(tbl, 0, sizeof(tbl));
    r89_put32(tbl, ((ULONG)(mac_id & 0x7FU)) | 0x80UL);
    /* table+1 (dw=0): DISRTSFB=BIT(25), DISDATAFB=BIT(26) */
    cmc_set(tbl, 0, 0x02000000UL, 1UL);
    cmc_set(tbl, 0, 0x04000000UL, 1UL);
    /* table+2 (dw=1): RTS_TXCNT_LMT_SEL=BIT(11), RTS_RTY_LOWEST_RATE=GENMASK(31,28) */
    cmc_set(tbl, 1, 0x00000800UL, 0UL);
    cmc_set(tbl, 1, 0xF0000000UL, lowest);
    /* table+3 (dw=2): DATA_TXCNT_LMT_SEL=BIT(6) */
    cmc_set(tbl, 2, 0x00000040UL, 0UL);
    /* table+5 (dw=4): MULTI_PORT_ID=GENMASK(2,0) */
    cmc_set(tbl, 4, 0x00000007UL, 0UL);
    /* table+7 (dw=6): ULDL=BIT(17) = 1 (STA) */
    cmc_set(tbl, 6, 0x00020000UL, 1UL);
    return r89_h2c_send(1, 5, 2, 0, 1, tbl, 68);
}

int r89_h2c_sec_cam(UCHAR idx, UCHAR type, const UCHAR *key16)
{
    UCHAR cmd[24];
    int i;
    fmemset(cmd, 0, sizeof(cmd));
    /* dw0: idx[7:0], offset[15:8]=0, len[23:16]=20 (RTW89_SEC_CAM_LEN) */
    r89_put32(cmd + 0, (ULONG)idx | (0UL << 8) | (20UL << 16));
    /* dw1: type[3:0], ext_key[4]=0, spp_mode[5]=0 */
    r89_put32(cmd + 4, (ULONG)(type & 0x0FU));
    if (key16) {
        for (i = 0; i < 4; i++) {
            const UCHAR *k = key16 + i * 4;
            ULONG kv = (ULONG)k[0]
                     | ((ULONG)k[1] << 8)
                     | ((ULONG)k[2] << 16)
                     | ((ULONG)k[3] << 24);
            r89_put32(cmd + 8 + i * 4, kv);
        }
    }
    return r89_h2c_send(1, 10, 1, 1, 0, cmd, 24);
}

#endif /* !R89_HOST_TEST */
