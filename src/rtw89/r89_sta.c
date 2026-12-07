/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89_sta.c - Station operations of wlan/hw.h for Realtek RTL8852AE:
 *             Port 0 VIF setup, dual-band scan (2.4 & 5 GHz), join/leave
 *             (20/40/80 MHz HT/VHT), Security CAM keys (CCMP-128), rate
 *             ladder, frame TX, and 10 s beacon/data link supervision.
 *
 * Derived from Linux drivers/net/wireless/realtek/rtw89/mac.c, cam.c, core.c.
 */
#include "r89.h"

UCHAR  g89_ctlrate     = 0;
UCHAR  g89_txrate      = 8;
UCHAR  g89_txrate_auto = 1;
USHORT g89_keys_p      = 0, g89_keys_g = 0, g89_keys_dup = 0, g89_scan_n = 0;

/* CCMP 48-bit PN + Security CAM tracking inside ADDR_CAM (7 slots) */
static USHORT g_pn[3];
static UCHAR  g_ptk_last[16];
static UCHAR  g_ptk_ok;
static UCHAR  g_sec_valid_mask;
static UCHAR  g_sec_ent[7];
static UCHAR  g_sec_keyid[7];
static UCHAR  g_cur_bssid[6];
static UCHAR  g_cur_net_type;
static USHORT g_cur_aid;
static ULONG  g_next_chk;

/* Rate ladder (legacy indices 0..11 match R89_RATE_CCK1..OFDM54 directly!) */
static const UCHAR       g_ra_rate[7] = { 9, 8, 7, 6, 4, 3, 0 };
static const signed char g_ra_thr[6]  = { -55, -65, -72, -77, -82, -86 };
static UCHAR  g_ra_idx = 1;
static USHORT g_ra_cnt = 0;

/* Dual-band scan list (2.4 GHz ch 1..13 + 5 GHz UNII-1/2/3) */
static const UCHAR g89_chlist[] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
    36, 40, 44, 48, 52, 56, 60, 64,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140,
    149, 153, 157, 161, 165
};

static USHORT r89_ctl_rate(void)
{
    if (g89_ctlrate)
        return (USHORT)g89_ctlrate;
    return (g89_cur_ch > 14) ? R89_RATE_OFDM6 : R89_RATE_CCK1;
}

static USHORT r89_adapt_rate(void)
{
    short r;
    UCHAR t;

    if (!g89_txrate_auto)
        return (USHORT)g89_txrate;

    if ((g_ra_cnt++ & 31U) == 0) {
        r = sta_rssi();
        for (t = 0; t < 6; t++) {
            if (r >= g_ra_thr[t])
                break;
        }
        if (t < g_ra_idx) {
            if (r >= g_ra_thr[t] + 3)
                g_ra_idx = t;
        } else if (t > g_ra_idx) {
            if (r < g_ra_thr[g_ra_idx] - 3)
                g_ra_idx = t;
        }
    }
    if (g89_cur_ch > 14 && g_ra_idx > 4)
        return R89_RATE_OFDM6;
    return (USHORT)g_ra_rate[g_ra_idx];
}

static USHORT r89_rate_for(UCHAR FAR *b, USHORT bl, USHORT flags)
{
    if (flags & HWTX_EAPOL)
        return r89_ctl_rate();
    if (bl >= 8 && b[0] == 0xAA && b[1] == 0xAA) {
        if (b[6] == 0x08 && b[7] == 0x06) return r89_ctl_rate();
        if (b[6] == 0x88 && b[7] == 0x8E) return r89_ctl_rate();
        if (bl > 32 && b[6] == 0x08 && b[7] == 0x00 && b[17] == 17 &&
            ((b[28] == 0 && (b[29] == 67 || b[29] == 68)) ||
             (b[30] == 0 && (b[31] == 67 || b[31] == 68))))
            return r89_ctl_rate();
    }
    return r89_adapt_rate();
}

/* ---- Port 0 & VIF lifecycle ---- */

void r89_port_update(UCHAR net_type, USHORT bcn_intv)
{
    /* Port 0 function switch (disable -> reconfig -> enable) */
    if (r89_r32_mask(R_AX_PORT_CFG_P0, B_AX_PORT_FUNC_EN)) {
        r89_w32_clr(R_AX_TBTT_PROHIB_P0, 0x000000FFUL);
        r89_w32_mask(R_AX_TBTT_PROHIB_P0, 0x0000FF00UL, 1UL);
        r89_w32_clr(R_AX_PORT_CFG_P0, B_AX_PORT_FUNC_EN);
        dd_msleep(2);
    }

    r89_w32_mask(R_AX_PORT_CFG_P0, B_AX_NET_TYPE_MASK, (ULONG)(net_type & 3U));
    if (net_type != 0)
        r89_w32_set(R_AX_PORT_CFG_P0, B_AX_TBTT_PROHIB_EN | B_AX_BRK_SETUP);
    else
        r89_w32_clr(R_AX_PORT_CFG_P0, B_AX_TBTT_PROHIB_EN | B_AX_BRK_SETUP);

    if (net_type == 2) { /* INFRA */
        r89_w32_set(R_AX_PORT_CFG_P0, B_AX_RX_BSSID_FIT_EN | B_AX_TSF_UDT_EN);
    } else {
        r89_w32_clr(R_AX_PORT_CFG_P0, B_AX_RX_BSSID_FIT_EN | B_AX_TSF_UDT_EN);
    }
    r89_w32_clr(R_AX_PORT_CFG_P0, B_AX_BCNTX_EN);
    r89_w32_mask(R_AX_BCN_SPACE_CFG_P0, 0x0000FFFFUL, (ULONG)(bcn_intv ? bcn_intv : 100U));
    r89_w32_set(R_AX_PORT_CFG_P0, B_AX_PORT_FUNC_EN);
    dd_msleep(1);
    r89_w32_mask(R_AX_BCNERLYINT_CFG_P0, 0x0000FFFFUL, 160UL);
}

static void r89_cam_push(void)
{
    (void)r89_h2c_addr_cam(0, 1, g_cur_net_type, g_mymac, g_cur_bssid,
                           g_cur_aid, g_sec_valid_mask, g_sec_ent, g_sec_keyid);
}

int r89_vif_init(void)
{
    fmemset(g_cur_bssid, 0, 6);
    g_cur_net_type   = 0; /* NO_LINK */
    g_cur_aid        = 0;
    g_sec_valid_mask = 0;
    fmemset(g_sec_ent,   0, sizeof(g_sec_ent));
    fmemset(g_sec_keyid, 0, sizeof(g_sec_keyid));

    r89_port_update(0, 100);
    r89_mac_dmac_tbl_init(0);
    r89_mac_cmac_tbl_init(0);
    r89_mac_set_macid_pause(0, 0);

    if (r89_h2c_role_maintain(0, 0 /* CREATE */) != 0)
        return -1;
    if (r89_h2c_join_info(0, 1 /* disconn */, 0) != 0)
        return -2;
    r89_cam_push();
    if (r89_h2c_default_cmac_tbl(0) != 0)
        return -3;
    return 0;
}

/* ---- Security CAM keys ---- */

static void pn_reset(void)
{
    USHORT fl = rt_irq_save();
    g_pn[0] = 1; g_pn[1] = g_pn[2] = 0;
    rt_irq_restore(fl);
}

void r89_keys_reset(void)
{
    UCHAR z[16];
    int i;
    fmemset(z, 0, 16);
    if (g89_fw_ok && g_sec_valid_mask) {
        for (i = 0; i < 5; i++) {
            if (g_sec_valid_mask & (UCHAR)(1U << i))
                (void)r89_h2c_sec_cam((UCHAR)i, R89_SEC_NONE, z);
        }
    }
    g_sec_valid_mask = 0;
    fmemset(g_sec_ent,   0, sizeof(g_sec_ent));
    fmemset(g_sec_keyid, 0, sizeof(g_sec_keyid));
    g_ptk_ok = 0;
    fmemset(g_ptk_last, 0, 16);
    pn_reset();
    if (g89_fw_ok)
        r89_cam_push();
}

/* SEC CAM layout:
 *  slot 0 = pairwise PTK (key_id 0)
 *  slots 1..4 = group GTK for key_id 0..3 (sec_cam_idx = 1 + (idx & 3)) */
int r89_hw_key_set(UCHAR FAR *key, USHORT klen, USHORT pairwise, UCHAR idx)
{
    static UCHAR k[16];
    UCHAR slot, kid;
    USHORT i;

    if (klen != 16)
        return -1;
    fmemcpy(k, key, 16);

    if (pairwise) {
        g89_keys_p++;
        if (g_ptk_ok && fmemeq(g_ptk_last, k, 16)) {
            g89_keys_dup++;
            return 0;
        }
        slot = 0;
        kid  = 0;
        if (r89_h2c_sec_cam(slot, R89_SEC_CCMP128, k) != 0)
            return -2;
        g_sec_ent[slot]   = slot;
        g_sec_keyid[slot] = kid;
        g_sec_valid_mask |= (UCHAR)(1U << slot);
        r89_cam_push();
        pn_reset();
        for (i = 0; i < 16; i++)
            g_ptk_last[i] = k[i];
        g_ptk_ok = 1;
    } else {
        g89_keys_g++;
        kid  = (UCHAR)(idx & 3U);
        slot = (UCHAR)(1U + kid);
        if (r89_h2c_sec_cam(slot, R89_SEC_CCMP128, k) != 0)
            return -2;
        g_sec_ent[slot]   = slot;
        g_sec_keyid[slot] = kid;
        g_sec_valid_mask |= (UCHAR)(1U << slot);
        r89_cam_push();
    }
    return 0;
}

int r89_hw_key_clear(USHORT pairwise, UCHAR idx)
{
    static UCHAR z[16];
    UCHAR slot = pairwise ? 0U : (UCHAR)(1U + (idx & 3U));
    fmemset(z, 0, 16);
    if (g89_fw_ok)
        (void)r89_h2c_sec_cam(slot, R89_SEC_NONE, z);
    g_sec_valid_mask &= (UCHAR)~(1U << slot);
    g_sec_ent[slot]   = 0;
    g_sec_keyid[slot] = 0;
    if (pairwise)
        g_ptk_ok = 0;
    if (g89_fw_ok)
        r89_cam_push();
    return 0;
}

/* ---- Frame TX ---- */

int r89_hw_mgmt_tx(UCHAR FAR *f, USHORT len)
{
    int is_bmc;
    if (len < 24)
        return -1;
    is_bmc = (f[4] & 1U) ? 1 : 0;
    return r89_tx_submit(R89_TXCH_CH8, R89_QSEL_B0_MGMT,
                         r89_ctl_rate(), R89_BW_20, 1, is_bmc,
                         R89_SEC_NONE, 0,
                         f, 24, (const UCHAR *)0, f + 24, (USHORT)(len - 24));
}

int r89_hw_data_tx(UCHAR FAR *hdr, USHORT hlen, UCHAR FAR *body, USHORT blen, USHORT flags)
{
    static UCHAR iv[8];
    USHORT rate = r89_rate_for(body, blen, flags);
    int is_bmc = (hdr[4] & 1U) ? 1 : 0;
    int rc;

    if (flags & HWTX_PROTECT) {
        iv[0] = (UCHAR)g_pn[0];  iv[1] = (UCHAR)(g_pn[0] >> 8);
        iv[2] = 0;               iv[3] = 0x20; /* ExtIV, key id 0 */
        iv[4] = (UCHAR)g_pn[1];  iv[5] = (UCHAR)(g_pn[1] >> 8);
        iv[6] = (UCHAR)g_pn[2];  iv[7] = (UCHAR)(g_pn[2] >> 8);
        rc = r89_tx_submit(R89_TXCH_ACH0, R89_QSEL_BE_0,
                           rate, R89_BW_20, 1, is_bmc,
                           R89_SEC_CCMP128, 0 /* PTK slot 0 */,
                           hdr, hlen, iv, body, blen);
        if (rc == 0 && ++g_pn[0] == 0 && ++g_pn[1] == 0)
            g_pn[2]++;
    } else {
        rc = r89_tx_submit(R89_TXCH_ACH0, R89_QSEL_BE_0,
                           rate, R89_BW_20, 1, is_bmc,
                           R89_SEC_NONE, 0,
                           hdr, hlen, (const UCHAR *)0, body, blen);
    }
    return rc;
}

/* ---- Scan ---- */

static void r89_tx_probe(UCHAR ch)
{
    static UCHAR f[64];
    static const UCHAR r24[8] = { 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24 };
    static const UCHAR x24[4] = { 0x30, 0x48, 0x60, 0x6C };
    static const UCHAR r5[8]  = { 0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C };
    USHORT i, n;

    fmemset(f, 0, sizeof(f));
    f[0] = 0x40; /* Probe Request */
    for (i = 0; i < 6; i++) {
        f[4 + i]  = 0xFF;
        f[10 + i] = g_mymac[i];
        f[16 + i] = 0xFF;
    }
    n = 24;
    f[n++] = 0; f[n++] = 0;
    f[n++] = 1; f[n++] = 8;
    for (i = 0; i < 8; i++) f[n++] = (ch > 14) ? r5[i] : r24[i];
    if (ch <= 14) {
        f[n++] = 50; f[n++] = 4;
        for (i = 0; i < 4; i++) f[n++] = x24[i];
        f[n++] = 3; f[n++] = 1; f[n++] = ch;
    }
    (void)r89_hw_mgmt_tx(f, n);
}

int r89_hw_scan(void)
{
    USHORT i;
    UCHAR ch;

    if (!g_hw_ready)
        return -1;
    g89_scan_n++;
    if (g_joined)
        return 0;

    /* Accept beacons from all BSSIDs during scan (clear B_AX_A_BCN_CHK_EN) */
    r89_w32_clr(R_AX_RX_FLTR_OPT, 0x00000080UL);

    for (i = 0; i < sizeof(g89_chlist); i++) {
        ULONG t0;
        ch = g89_chlist[i];
        r89_set_channel_full(ch, ch, R89_BW_20);
        r89_hw_service();
        if (!(ch >= 52 && ch <= 144)) {
            dd_msleep(5);
            r89_tx_probe(ch);
        }
        t0 = dd_ms();
        while ((long)(dd_ms() - t0) < (long)((ch >= 52 && ch <= 144) ? 170 : 110)) {
            r89_hw_service();
            dd_msleep(4);
        }
    }
    sta_age();
    return 0;
}

/* ---- Join / Leave / Link supervision ---- */

int r89_hw_chan_ht40(UCHAR ch)  { (void)ch; return 1; }
int r89_hw_chan_vht80(UCHAR ch) { return (ch >= 36 && ch <= 161) ? 1 : 0; }

int r89_hw_join_prepare(struct net_s *n)
{
    if (!g_hw_ready)
        return -1;
    r89_keys_reset();
    fmemcpy(g_cur_bssid, n->bssid, 6);
    g_cur_net_type = 0;
    g_cur_aid = 0;
    r89_cam_push();
    r89_w32_clr(R_AX_RX_FLTR_OPT, 0x00000080UL);
    r89_set_channel_full(n->ch, n->ch, R89_BW_20);
    g_ra_idx = 1;
    g_ra_cnt = 0;
    dd_msleep(10);
    return 0;
}

int r89_hw_join_complete(void)
{
    g_cur_net_type = 2; /* RTW89_NET_TYPE_INFRA */
    g_cur_aid = g_jaid;
    fmemcpy(g_cur_bssid, g_jbssid, 6);

    r89_port_update(2, g_jbcn);
    (void)r89_h2c_role_maintain(0, 4 /* CON_DISCONN */);
    (void)r89_h2c_join_info(0, 0 /* connected */, 2);
    r89_cam_push();
    (void)r89_h2c_assoc_cmac_tbl(0, (g89_cur_ch > 14) ? 1 : 0);

    g_jnss = 2;
    if (g_j80) {
        r89_set_channel_full(g89_cur_ch, g_jcf0, R89_BW_80);
    } else if (g_j40) {
        UCHAR cen = (UCHAR)((g_jsco == 1) ? (g89_cur_ch + 2) : (g89_cur_ch - 2));
        r89_set_channel_full(g89_cur_ch, cen, R89_BW_40);
    }

    g_next_chk = dd_ms() + 1000UL;
    return 0;
}

void r89_hw_leave(void)
{
    if (!g_hw_ready)
        return;
    g_cur_net_type = 0;
    g_cur_aid = 0;
    fmemset(g_cur_bssid, 0, 6);
    (void)r89_h2c_join_info(0, 1 /* disconn */, 0);
    (void)r89_h2c_role_maintain(0, 4 /* CON_DISCONN */);
    r89_port_update(0, 100);
    r89_keys_reset();
    r89_w32_clr(R_AX_RX_FLTR_OPT, 0x00000080UL);
}

void r89_sta_reset(void)
{
    g_ptk_ok = 0;
    pn_reset();
    g_ra_idx = 1;
    g_ra_cnt = 0;
}

void r89_link_tick(void)
{
    ULONG now = dd_ms();
    USHORT k, seen = 0;

    if ((long)(now - g_next_chk) < 0L)
        return;
    g_next_chk = now + 1000UL;
    if (!g_joined)
        return;
    for (k = 0; k < g_nnet; k++) {
        if (fmemeq(g_net[k].bssid, g_jbssid, 6)) {
            if ((long)(now - g_net[k].seen) < 10000L)
                seen = 1;
            break;
        }
    }
    if ((long)(now - g_ap_seen) < 10000L)
        seen = 1;
    if (!seen)
        sta_lost();
}
