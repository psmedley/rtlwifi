/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89_phy.c - eFuse reader, streaming FW-element BB/RF/NCTL loader, channel &
 *             bandwidth switching (2.4/5 GHz, 20/40/80 MHz), TX power, and
 *             RCK calibration for Realtek RTL8852AE.
 *
 * Derived from Linux drivers/net/wireless/realtek/rtw89/efuse.c, phy.c,
 * rtw8852a.c, and rtw8852a_rfk.c.
 */
#include "r89.h"

#define R89_EFUSE_PHY_SZ    1216U
#define R89_EFUSE_LOG_SZ    1536U
#define R89_EFUSE_SEC_CTRL  4U
#define R89_EFUSE_XTAL_OFF  0x2B9U
#define R89_EFUSE_RFE_OFF   0x2CAU
#define R89_EFUSE_MAC_OFF   0x400U

/* PHY table conditional opcodes (from Linux rtw89/phy.h) */
#define PHY_HEADLINE_VALID  0x0FUL
#define PHY_COND_CHECK      0x04UL
#define PHY_COND_IF         0x08UL
#define PHY_COND_ELIF       0x09UL
#define PHY_COND_ELSE       0x0AUL
#define PHY_COND_END        0x0BUL
#define PHY_COND_DONT_CARE  0xFFU

UCHAR  g89_rfe_type    = 0x01;
UCHAR  g89_xtal_k      = 0x40;
UCHAR  g89_cur_ch      = 1;
UCHAR  g89_cur_bw      = R89_BW_20;
UCHAR  g89_cur_central = 1;
USHORT g89_ef_ok       = 0;

static UCHAR g89_efuse_phy[R89_EFUSE_PHY_SZ];
static UCHAR g89_efuse_log[R89_EFUSE_LOG_SZ];

/* Streaming chunk buffer for FW element BB/RF/NCTL {addr,data} pairs */
#define R89_ELM_CHUNK_REGS  64U
static UCHAR g89_elm_buf[R89_ELM_CHUNK_REGS * 8U];

static ULONG r89_u32le(const UCHAR *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8)
         | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

/* ---- eFuse physical dump & logical decode ---- */

static int r89_efuse_read_byte(USHORT addr, UCHAR *val)
{
    ULONG ctl = ((ULONG)addr << B_AX_EF_ADDR_SH) & B_AX_EF_ADDR_MASK;
    ULONG i;
    r89_w32(R_AX_EFUSE_CTRL, ctl & ~B_AX_EF_RDY);
    for (i = 0; i < 50000UL; i++) {
        ctl = r89_r32(R_AX_EFUSE_CTRL);
        if (ctl & B_AX_EF_RDY) {
            *val = (UCHAR)(ctl & 0xFFUL);
            return 0;
        }
        dd_udelay(1);
    }
    return -1;
}

int r89_efuse_read(UCHAR *mac_out)
{
    USHORT addr, phy_idx, log_idx;
    int i, ok = 0;

    /* Select Wi-Fi eFuse bank (0) */
    r89_w32_mask(R_AX_EFUSE_CTRL_1, B_AX_EF_CELL_SEL_MASK, 0UL);

    fmemset(g89_efuse_phy, 0xFF, R89_EFUSE_PHY_SZ);
    for (addr = 0; addr < R89_EFUSE_PHY_SZ; addr++) {
        if (r89_efuse_read_byte(addr, &g89_efuse_phy[addr]) != 0)
            return -1;
    }

    /* Decode logical map (identical to Linux rtw89_dump_logical_efuse_map) */
    fmemset(g89_efuse_log, 0xFF, R89_EFUSE_LOG_SZ);
    phy_idx = R89_EFUSE_SEC_CTRL;
    while (phy_idx + 1U < R89_EFUSE_PHY_SZ - R89_EFUSE_SEC_CTRL) {
        UCHAR hdr1 = g89_efuse_phy[phy_idx];
        UCHAR hdr2;
        USHORT blk_idx;
        UCHAR word_en;
        if (hdr1 == 0xFFU)
            break;
        hdr2 = g89_efuse_phy[phy_idx + 1U];
        if (hdr2 == 0xFFU)
            break;
        phy_idx = (USHORT)(phy_idx + 2U);
        blk_idx = (USHORT)(((hdr2 & 0xF0U) >> 4) | ((hdr1 & 0x0FU) << 4));
        word_en = (UCHAR)(hdr2 & 0x0FU);
        for (i = 0; i < 4; i++) {
            if (word_en & (UCHAR)(1U << i))
                continue;
            if (phy_idx + 2U > R89_EFUSE_PHY_SZ)
                break;
            log_idx = (USHORT)((blk_idx << 3) + (i << 1));
            if (log_idx + 1U < R89_EFUSE_LOG_SZ) {
                g89_efuse_log[log_idx]      = g89_efuse_phy[phy_idx];
                g89_efuse_log[log_idx + 1U] = g89_efuse_phy[phy_idx + 1U];
            }
            phy_idx = (USHORT)(phy_idx + 2U);
        }
    }

    if (g89_efuse_log[R89_EFUSE_RFE_OFF] != 0xFFU)
        g89_rfe_type = g89_efuse_log[R89_EFUSE_RFE_OFF];
    if (g89_efuse_log[R89_EFUSE_XTAL_OFF] != 0xFFU)
        g89_xtal_k = g89_efuse_log[R89_EFUSE_XTAL_OFF];

    if (mac_out) {
        const UCHAR *m = &g89_efuse_log[R89_EFUSE_MAC_OFF];
        for (i = 0; i < 6; i++) {
            if (m[i] != 0xFFU && m[i] != 0x00U)
                ok = 1;
        }
        if (ok && (m[0] & 1U) == 0) {
            fmemcpy(mac_out, (UCHAR *)m, 6);
            g89_ef_ok = 1;
        } else {
            g89_ef_ok = 0;
            mac_out[0] = 0x02; mac_out[1] = 0x00; mac_out[2] = 0x88;
            mac_out[3] = 0x52; mac_out[4] = 0xAE; mac_out[5] = 0x01;
        }
    }
    return 0;
}

void r89_xtal_init(void)
{
    ULONG cap = (ULONG)(g89_xtal_k & 0x7FU);
    r89_w32_mask(R_AX_XTAL_ON_CTRL0, B_AX_XTAL_SC_XI_MASK, cap);
    r89_w32_mask(R_AX_XTAL_ON_CTRL0, B_AX_XTAL_SC_XO_MASK, cap);
}

/* ---- Streaming FW-element PHY table loader (BB_REG, RADIO_A/B, RF_NCTL) ---- */

static int r89_elm_read_reg(const r89_elm_loc_t *elm, ULONG idx,
                            ULONG *addr_out, ULONG *data_out)
{
    UCHAR tmp[8];
    if (blob_read(&g_fwblob, elm->off + idx * 8UL, tmp, 8U) != 0)
        return -1;
    *addr_out = r89_u32le(tmp + 0);
    *data_out = r89_u32le(tmp + 4);
    return 0;
}

static ULONG phy_target(ULONG addr)   { return addr & 0x0FFFFFFFUL; }
static ULONG phy_cond(ULONG addr)     { return (addr >> 28) & 0x0FUL; }
static UCHAR phy_cond_rfe(ULONG addr) { return (UCHAR)((addr >> 16) & 0xFFUL); }
static UCHAR phy_cond_cv(ULONG addr)  { return (UCHAR)(addr & 0xFFUL); }
static ULONG phy_compare(UCHAR rfe, UCHAR cv)
{
    return ((ULONG)rfe << 16) | (ULONG)cv;
}

/* Select matching RFE/CV headline from an element (identical to Linux rtw89_phy_sel_headline) */
static int r89_elm_sel_headline(const r89_elm_loc_t *elm, ULONG n_regs,
                                ULONG *hl_size_out, ULONG *cfg_target_out)
{
    ULONG hl_sz = 0, i, addr, data, cmp;
    UCHAR cv_max = 0;
    int matched = 0;
    ULONG matched_target = 0;

    for (i = 0; i < n_regs && i < 64UL; i++) {
        if (r89_elm_read_reg(elm, i, &addr, &data) != 0)
            return -1;
        if (phy_cond(addr) != PHY_HEADLINE_VALID)
            break;
    }
    hl_sz = i;
    *hl_size_out = hl_sz;
    if (hl_sz == 0) {
        *cfg_target_out = 0UL;
        return 0;
    }

    /* Case 1: exact RFE & CV match */
    cmp = phy_compare(g89_rfe_type, g89_cv);
    for (i = 0; i < hl_sz; i++) {
        (void)r89_elm_read_reg(elm, i, &addr, &data);
        if (phy_target(addr) == cmp) {
            *cfg_target_out = cmp;
            return 0;
        }
    }

    /* Case 2: RFE match, CV don't care */
    cmp = phy_compare(g89_rfe_type, PHY_COND_DONT_CARE);
    for (i = 0; i < hl_sz; i++) {
        (void)r89_elm_read_reg(elm, i, &addr, &data);
        if (phy_target(addr) == cmp) {
            *cfg_target_out = cmp;
            return 0;
        }
    }

    /* Case 3: RFE match, highest CV */
    for (i = 0; i < hl_sz; i++) {
        (void)r89_elm_read_reg(elm, i, &addr, &data);
        if (phy_cond_rfe(addr) == g89_rfe_type) {
            UCHAR cvp = phy_cond_cv(addr);
            if (!matched || cvp >= cv_max) {
                cv_max = cvp;
                matched_target = phy_target(addr);
                matched = 1;
            }
        }
    }
    if (matched) {
        *cfg_target_out = matched_target;
        return 0;
    }

    /* Case 4: RFE don't care, highest CV */
    cv_max = 0;
    for (i = 0; i < hl_sz; i++) {
        (void)r89_elm_read_reg(elm, i, &addr, &data);
        if (phy_cond_rfe(addr) == PHY_COND_DONT_CARE) {
            UCHAR cvp = phy_cond_cv(addr);
            if (!matched || cvp >= cv_max) {
                cv_max = cvp;
                matched_target = phy_target(addr);
                matched = 1;
            }
        }
    }
    if (matched) {
        *cfg_target_out = matched_target;
        return 0;
    }

    /* Fallback: first headline entry */
    (void)r89_elm_read_reg(elm, 0, &addr, &data);
    *cfg_target_out = phy_target(addr);
    return 0;
}

static void r89_apply_bb_entry(ULONG addr, ULONG data)
{
    if (addr == 0xFEUL)      dd_msleep(50);
    else if (addr == 0xFDUL) dd_msleep(5);
    else if (addr == 0xFCUL) dd_msleep(1);
    else if (addr == 0xFBUL) dd_udelay(50);
    else if (addr == 0xFAUL) dd_udelay(5);
    else if (addr == 0xF9UL) dd_udelay(1);
    else if (data != 0xDEADBEEFUL)
        r89_bb_w32(addr, data);
}

static void r89_apply_rf_entry(int path, ULONG addr, ULONG data)
{
    if (addr == 0xFEUL) {
        dd_msleep(50);
        return;
    }
    r89_rf_w(path, addr, R89_RFREG_MASK, data);
}

/* Stream an element table out of g_fwblob in 64-entry chunks */
static void r89_load_elm_table(const r89_elm_loc_t *elm, int is_rf, int rf_path)
{
    ULONG n_regs, hl_sz = 0, cfg_target = 0;
    ULONG target = 0;
    ULONG idx;
    int is_matched = 1, target_found = 0;

    if (!elm || elm->size < 8UL)
        return;
    n_regs = elm->size >> 3;
    if (r89_elm_sel_headline(elm, n_regs, &hl_sz, &cfg_target) != 0)
        return;

    idx = hl_sz;
    while (idx < n_regs) {
        ULONG cnt = n_regs - idx;
        ULONG k;
        if (cnt > R89_ELM_CHUNK_REGS)
            cnt = R89_ELM_CHUNK_REGS;
        if (blob_read(&g_fwblob, elm->off + idx * 8UL, g89_elm_buf, (USHORT)(cnt * 8UL)) != 0)
            return;

        for (k = 0; k < cnt; k++) {
            ULONG addr = r89_u32le(g89_elm_buf + k * 8UL);
            ULONG data = r89_u32le(g89_elm_buf + k * 8UL + 4UL);
            ULONG cond = phy_cond(addr);

            switch (cond) {
            case PHY_COND_IF:
            case PHY_COND_ELIF:
                target = phy_target(addr);
                break;
            case PHY_COND_ELSE:
                is_matched = 0;
                if (!target_found)
                    return;
                break;
            case PHY_COND_END:
                is_matched = 1;
                target_found = 0;
                break;
            case PHY_COND_CHECK:
                if (target_found) {
                    is_matched = 0;
                } else if (target == cfg_target) {
                    is_matched = 1;
                    target_found = 1;
                } else {
                    is_matched = 0;
                    target_found = 0;
                }
                break;
            default:
                if (is_matched) {
                    if (is_rf)
                        r89_apply_rf_entry(rf_path, addr, data);
                    else
                        r89_apply_bb_entry(addr, data);
                }
                break;
            }
        }
        idx += cnt;
    }
}

/* ---- BB reset, sethw, NCTL, TX power ---- */

void r89_bb_reset_all(void)
{
    r89_bb_mask(R_RSTB_ASYNC, 0x00000002UL, 1UL);
    r89_bb_mask(R_RSTB_ASYNC, 0x00000002UL, 0UL);
    r89_bb_mask(R_RSTB_ASYNC, 0x00000002UL, 1UL);
}

static void r89_bb_reset_en(int en)
{
    r89_bb_mask(R_RSTB_ASYNC, 0x00000002UL, en ? 1UL : 0UL);
}

void r89_bb_reset(void)
{
    r89_bb_set(R_P0_TXPW_RSTB, 0x40000000UL);
    r89_bb_set(R_P0_TSSI_TRK,  0x40000000UL);
    r89_bb_set(R_P1_TXPW_RSTB, 0x40000000UL);
    r89_bb_set(R_P1_TSSI_TRK,  0x40000000UL);
    r89_bb_reset_all();
    r89_bb_clr(R_P0_TXPW_RSTB, 0x40000000UL);
    r89_bb_clr(R_P0_TSSI_TRK,  0x40000000UL);
    r89_bb_clr(R_P1_TXPW_RSTB, 0x40000000UL);
    r89_bb_clr(R_P1_TSSI_TRK,  0x40000000UL);
}

static void r89_bbrst_for_rfk(void)
{
    r89_bb_set(R_P0_TSSI_TRK, 0x40000000UL);
    r89_bb_set(R_P1_TSSI_TRK, 0x40000000UL);
    r89_bb_reset_all();
    r89_bb_clr(R_P0_TSSI_TRK, 0x40000000UL);
    r89_bb_clr(R_P1_TSSI_TRK, 0x40000000UL);
    dd_udelay(1);
}

void r89_bb_sethw(void)
{
    ULONG addr;

    r89_bb_clr(R_P0_EN_SOUND_WO_NDP, 0x00000002UL);
    r89_bb_clr(R_P1_EN_SOUND_WO_NDP, 0x00000002UL);

    if (g89_cv <= R89_CHIP_CCV) {
        r89_bb_set(R_RSTB_WATCH_DOG, 0x00000001UL);
        r89_bb_w32(R_BRK_ASYNC_RST_EN_1, 0x864FA000UL);
        r89_bb_w32(R_BRK_ASYNC_RST_EN_2, 0x0000043FUL);
        r89_bb_w32(R_BRK_ASYNC_RST_EN_3, 0x00007FFFUL);
        r89_bb_set(R_SPOOF_ASYNC_RST, 0x00008000UL);
        r89_bb_set(R_P0_TXPW_RSTB, 0x40000000UL);
        r89_bb_set(R_P1_TXPW_RSTB, 0x40000000UL);
        r89_bb_set(R_PLCP_HISTOGRAM, 0x000F0000UL);
    }

    r89_bb_mask(R_CFO_TRK0, 0x00007C00UL, 0x1FUL);
    r89_bb_mask(R_CFO_TRK1, 0x00007C00UL, 0x0CUL);
    r89_bb_mask(R_MAC_SEL,  0x0000001CUL, 0x00UL);
    r89_bb_clr(R_NDP_BRK0, 0x00000001UL);
    r89_bb_set(R_NDP_BRK1, 0x00000001UL);

    for (addr = R_AX_PWR_MACID_LMT_0; addr <= R_AX_PWR_MACID_LMT_127; addr += 4UL)
        r89_w32(addr, 0UL);
}

void r89_init_txpwr_unit(void)
{
    r89_w32(R_AX_PWR_UL_CTRL2,   0x07763333UL);
    r89_w32(R_AX_PWR_COEXT_CTRL, 0x01EBF004UL);
    r89_w32(R_AX_PWR_UL_CTRL0,   0x0002F8FFUL);
}

static ULONG r89_cal_txpwr_ref(int ref)
{
    int pwr_s10_3 = (ref << 1) + (0x27 << 3);
    int bb_cw = pwr_s10_3 & 7;
    int rf_cw = (pwr_s10_3 >> 3) & 0x3F;
    ULONG pwr_cw, tssi_ofst_cw;

    if (rf_cw < 15) rf_cw = 15;
    if (rf_cw > 63) rf_cw = 63;
    pwr_cw = ((ULONG)rf_cw << 3) | (ULONG)bb_cw;
    tssi_ofst_cw = (ULONG)(0x12C + (ref << 1) - (16 << 3));
    return (tssi_ofst_cw << 18) | (pwr_cw << 9) | ((ULONG)ref & 0x1FFUL);
}

void r89_set_txpwr_ctrl(void)
{
    ULONG val;
    r89_w32_mask(R_AX_PWR_RATE_CTRL, 0x0FFFFC00UL, 0UL);
    val = r89_cal_txpwr_ref(0);
    r89_bb_mask(0x5804UL, 0x07FFFFFFUL, val);
    r89_bb_mask(0x7804UL, 0x07FFFFFFUL, val);
    r89_bb_mask(0x5808UL, 0x07FFFFFFUL, val);
    r89_bb_mask(0x7808UL, 0x07FFFFFFUL, val);
}

void r89_set_txpwr(UCHAR ch)
{
    /* Conservative, uniform 15.0 dBm (60 * 0.25 dBm = 0x3C) across all 11
     * by-rate table dwords (CCK/OFDM/HT/VHT/HE 1SS-2SS). Safe for all regions. */
    ULONG pwr = (ch <= 14) ? 0x3C3C3C3CUL : 0x38383838UL;
    int i;
    for (i = 0; i < 11; i++)
        r89_w32(R_AX_PWR_BY_RATE_0 + (ULONG)i * 4UL, pwr);
}

static void r89_preinit_rf_nctl(void)
{
    ULONG i;
    r89_bb_set(R_IOQ_IQK_DPK,   0x00000003UL);
    r89_bb_set(R_GNT_BT_WGT_EN, 0x00000001UL);
    r89_bb_set(R_P0_PATH_RST,   0x08000000UL);
    r89_bb_set(R_P1_PATH_RST,   0x08000000UL);
    r89_bb_w32(R_NCTL_CFG,      0x00000008UL);

    for (i = 0; i < 200UL; i++) {
        r89_bb_w32(0x8080UL, 0x4UL);
        dd_udelay(1);
        if (r89_bb_r32(0x8080UL) == 0x4UL)
            break;
        dd_udelay(10);
    }
}

void r89_phy_init_bb_rf(void)
{
    /* 1. BB register table from FW element 2 */
    r89_load_elm_table(&g89_fw.bb_reg, 0, 0);
    r89_init_txpwr_unit();
    r89_bb_reset();
    r89_bb_sethw();

    /* 2. RF Radio A & B tables from FW elements 4 & 5 */
    r89_load_elm_table(&g89_fw.radio_a, 1, 0);
    r89_load_elm_table(&g89_fw.radio_b, 1, 1);

    /* 3. RF NCTL table from FW element 8 */
    r89_preinit_rf_nctl();
    r89_load_elm_table(&g89_fw.rf_nctl, 0, 0);
}

/* ---- RCK calibration (from rtw8852a_rfk.c) ---- */

static void r89_rck_path(int path)
{
    ULONG rf5, rck_val, i;
    rf5 = r89_rf_r(path, RR_RSV1, R89_RFREG_MASK);
    r89_rf_w(path, RR_RSV1, 0x00001UL, 0UL);
    r89_rf_w(path, RR_MOD,  0xF0000UL, 3UL);
    r89_rf_w(path, RR_RCKC, R89_RFREG_MASK, 0x00240UL);
    for (i = 0; i < 20UL; i++) {
        if (r89_rf_r(path, RR_RCKS, 0x00008UL))
            break;
        dd_udelay(2);
    }
    rck_val = r89_rf_r(path, RR_RCKC, 0x07C00UL);
    r89_rf_w(path, RR_RCKC, R89_RFREG_MASK, rck_val);
    r89_rf_w(path, RR_RCKO, 0x03E00UL, 4UL);
    r89_rf_w(path, RR_RFC,  0x00002UL, 1UL);
    r89_rf_w(path, RR_RFC,  0x00002UL, 0UL);
    r89_rf_w(path, RR_RSV1, R89_RFREG_MASK, rf5);
}

void r89_rck(void)
{
    r89_rck_path(0);
    r89_rck_path(1);
}

/* ---- Channel & Bandwidth Switching (2.4 / 5 GHz, 20 / 40 / 80 MHz) ---- */

static const ULONG g89_sco_barker[14] = {
    0x1CFEAUL, 0x1D0E1UL, 0x1D1D7UL, 0x1D2CDUL, 0x1D3C3UL, 0x1D4B9UL, 0x1D5B0UL,
    0x1D6A6UL, 0x1D79CUL, 0x1D892UL, 0x1D988UL, 0x1DA7FUL, 0x1DB75UL, 0x1DDC4UL
};

static const ULONG g89_sco_cck[14] = {
    0x27DE3UL, 0x27F35UL, 0x28088UL, 0x281DAUL, 0x2832DUL, 0x2847FUL, 0x285D2UL,
    0x28724UL, 0x28877UL, 0x289C9UL, 0x28B1CUL, 0x28C6EUL, 0x28DC1UL, 0x290EDUL
};

static UCHAR r89_get_txsc(UCHAR pri_ch, UCHAR central_ch, UCHAR cbw, UCHAR dbw)
{
    if (cbw == dbw || cbw == R89_BW_20)
        return 0;
    if (cbw == R89_BW_40)
        return (pri_ch > central_ch) ? 1 : 2;
    if (cbw == R89_BW_80) {
        if (dbw == R89_BW_20) {
            if (pri_ch > central_ch)
                return (UCHAR)((pri_ch - central_ch) >> 1);
            return (UCHAR)(((central_ch - pri_ch) >> 1) + 1);
        }
        return (pri_ch > central_ch) ? 9 : 10;
    }
    return 0;
}

static UCHAR r89_get_pri_ch_idx(UCHAR pri_ch, UCHAR central_ch, UCHAR bw)
{
    if (bw == R89_BW_40)
        return (pri_ch > central_ch) ? R89_SC_20_UPPER : R89_SC_20_LOWER;
    if (bw == R89_BW_80) {
        if (pri_ch == (UCHAR)(central_ch - 6)) return R89_SC_20_LOWEST;
        if (pri_ch == (UCHAR)(central_ch - 2)) return R89_SC_20_LOWER;
        if (pri_ch == (UCHAR)(central_ch + 2)) return R89_SC_20_UPPER;
        if (pri_ch == (UCHAR)(central_ch + 6)) return R89_SC_20_UPMOST;
    }
    return R89_SC_DONT_CARE;
}

static UCHAR r89_sco_mapping(UCHAR ch)
{
    if (ch == 1)                return 109;
    if (ch >= 2 && ch <= 6)     return 108;
    if (ch >= 7 && ch <= 10)    return 107;
    if (ch >= 11 && ch <= 14)   return 106;
    if (ch == 36 || ch == 38)   return 51;
    if (ch >= 40 && ch <= 58)   return 50;
    if (ch >= 60 && ch <= 64)   return 49;
    if (ch == 100 || ch == 102) return 48;
    if (ch >= 104 && ch <= 126) return 47;
    if (ch >= 128 && ch <= 151) return 46;
    if (ch >= 153 && ch <= 177) return 45;
    return 0;
}

static void r89_rf_ch_setting(UCHAR central_ch, int path)
{
    ULONG val = r89_rf_r(path, RR_CFGCH, R89_RFREG_MASK);
    val &= ~0x303FFUL;
    val |= (ULONG)central_ch;
    if (central_ch > 14)
        val |= (0x10000UL | 0x00100UL);
    r89_rf_w(path, RR_CFGCH, R89_RFREG_MASK, val);
}

static void r89_rf_bw_setting(UCHAR bw, int path)
{
    static const ULONG adc_sel[2]   = { 0x12D0UL, 0x32D0UL };
    static const ULONG wbadc_sel[2] = { 0x12ECUL, 0x32ECUL };
    ULONG val = r89_rf_r(path, RR_CFGCH, R89_RFREG_MASK);

    val &= ~0x00C00UL; /* bits 11:10 */
    r89_bb_mask(adc_sel[path],   0x6000UL, 0UL);
    r89_bb_mask(wbadc_sel[path], 0x0030UL, 2UL);
    if (bw == R89_BW_20)
        val |= 0x00C00UL;
    else if (bw == R89_BW_40)
        val |= 0x00800UL;
    else
        val |= 0x00400UL;
    r89_rf_w(path, RR_CFGCH, R89_RFREG_MASK, val);
}

static void r89_spur_elim(UCHAR central_ch)
{
    if (central_ch == 153 || central_ch == 151 || central_ch == 155) {
        ULONG nbi = (central_ch == 155) ? 0x2D0UL : 0x210UL;
        ULONG csi = (central_ch == 153) ? 0x7C0UL :
                    (central_ch == 151) ? 0x040UL : 0x740UL;
        r89_bb_mask(R_P0_NBIIDX, 0x00000FFFUL, nbi);
        r89_bb_mask(R_P1_NBIIDX, 0x00000FFFUL, nbi);
        r89_bb_mask(R_SEG0CSI,   0x000007FFUL, csi);
        r89_bb_mask(R_P0_NBIIDX, 0x00001000UL, 1UL);
        r89_bb_mask(R_P1_NBIIDX, 0x00001000UL, 1UL);
        r89_bb_mask(R_SEG0CSI_EN, 0x00800000UL, 1UL);
    } else {
        r89_bb_mask(R_P0_NBIIDX, 0x00001000UL, 0UL);
        r89_bb_mask(R_P1_NBIIDX, 0x00001000UL, 0UL);
        r89_bb_mask(R_SEG0CSI_EN, 0x00800000UL, 0UL);
    }
}

static void r89_tssi_cont_en(int en)
{
    ULONG v = en ? 0UL : 1UL;
    r89_bb_mask(0x58DCUL, 0x40000000UL, v);
    r89_bb_mask(0x5818UL, 0x40000000UL, v);
    r89_bb_mask(0x78DCUL, 0x40000000UL, v);
    r89_bb_mask(0x7818UL, 0x40000000UL, v);
}

void r89_set_channel_full(UCHAR pri_ch, UCHAR central_ch, UCHAR bw)
{
    ULONG saved_tx = 0;
    UCHAR pri_idx = r89_get_pri_ch_idx(pri_ch, central_ch, bw);
    UCHAR txsc20 = 0, txsc40 = 0;
    int is_2g = (central_ch <= 14);

    /* ---- set_channel_help(enter) ---- */
    (void)r89_stop_sch_tx(&saved_tx);
    r89_cfg_ppdu_status(0);
    r89_bb_mask(R_UPD_P0, 0x80000000UL, 0UL);
    r89_tssi_cont_en(0);
    r89_bb_mask(R_ADC_FIFO, 0xFF000000UL, 0x0FUL);
    dd_udelay(40);
    r89_bb_reset_en(0);

    /* ---- set_channel_mac ---- */
    if (bw == R89_BW_80) {
        txsc40 = r89_get_txsc(pri_ch, central_ch, bw, R89_BW_40);
        txsc20 = r89_get_txsc(pri_ch, central_ch, bw, R89_BW_20);
        r89_w8_mask(R_AX_WMAC_RFMOD, B_AX_WMAC_RFMOD_MASK, 2U);
        r89_w32(R_AX_TX_SUB_CARRIER_VAL, (ULONG)txsc20 | ((ULONG)txsc40 << 4));
    } else if (bw == R89_BW_40) {
        txsc20 = r89_get_txsc(pri_ch, central_ch, bw, R89_BW_20);
        r89_w8_mask(R_AX_WMAC_RFMOD, B_AX_WMAC_RFMOD_MASK, 1U);
        r89_w32(R_AX_TX_SUB_CARRIER_VAL, (ULONG)txsc20);
    } else {
        r89_w8_clr(R_AX_WMAC_RFMOD, B_AX_WMAC_RFMOD_MASK);
        r89_w32(R_AX_TX_SUB_CARRIER_VAL, 0UL);
    }

    if (central_ch > 14)
        r89_w8_set(R_AX_TXRATE_CHK, (UCHAR)(B_AX_CHECK_CCK_EN | B_AX_RTS_LIMIT_OFDM6));
    else
        r89_w8_clr(R_AX_TXRATE_CHK, (UCHAR)(B_AX_CHECK_CCK_EN | B_AX_RTS_LIMIT_OFDM6));

    /* ---- set_channel_bb ---- */
    if (is_2g && pri_ch >= 1 && pri_ch <= 14) {
        UCHAR el = (UCHAR)(pri_ch - 1);
        r89_bb_mask(R_RXSCOBC,  0x0007FFFFUL, g89_sco_barker[el]);
        r89_bb_mask(R_RXSCOCCK, 0x0007FFFFUL, g89_sco_cck[el]);
    }

    /* ctrl_ch */
    r89_rf_ch_setting(central_ch, 0);
    r89_bb_mask(R_PATH0_TIA_ERR_G1, 0xC0000000UL, is_2g ? 1UL : 0UL);
    r89_rf_ch_setting(central_ch, 1);
    r89_bb_mask(R_P1_MODE, 0xC0000000UL, is_2g ? 1UL : 0UL);
    r89_bb_mask(R_FC0_BW, 0x0000007FUL, (ULONG)r89_sco_mapping(central_ch));
    r89_bb_mask(R_BANDEDGE, 0x40000000UL, is_2g ? 1UL : 0UL);

    /* CCK TX FIR */
    if (central_ch == 14) {
        r89_bb_mask(R_TXFIR0 + 0x00UL, 0x00FFFFFFUL, 0x3B13FFUL);
        r89_bb_mask(R_TXFIR0 + 0x04UL, 0x00FFFFFFUL, 0x1C42DEUL);
        r89_bb_mask(R_TXFIR0 + 0x08UL, 0x00FFFFFFUL, 0xFDB0ADUL);
        r89_bb_mask(R_TXFIR0 + 0x0CUL, 0x00FFFFFFUL, 0xF60F6EUL);
        r89_bb_mask(R_TXFIR0 + 0x10UL, 0x00FFFFFFUL, 0xFD8F92UL);
        r89_bb_mask(R_TXFIR0 + 0x14UL, 0x00FFFFFFUL, 0x02D011UL);
        r89_bb_mask(R_TXFIR0 + 0x18UL, 0x00FFFFFFUL, 0x01C02CUL);
        r89_bb_mask(R_TXFIR0 + 0x1CUL, 0x00FFFFFFUL, 0xFFF00AUL);
    } else {
        r89_bb_mask(R_TXFIR0 + 0x00UL, 0x00FFFFFFUL, 0x3D23FFUL);
        r89_bb_mask(R_TXFIR0 + 0x04UL, 0x00FFFFFFUL, 0x29B354UL);
        r89_bb_mask(R_TXFIR0 + 0x08UL, 0x00FFFFFFUL, 0x0FC1C8UL);
        r89_bb_mask(R_TXFIR0 + 0x0CUL, 0x00FFFFFFUL, 0xFDB053UL);
        r89_bb_mask(R_TXFIR0 + 0x10UL, 0x00FFFFFFUL, 0xF86F9AUL);
        r89_bb_mask(R_TXFIR0 + 0x14UL, 0x00FFFFFFUL, 0xFAEF92UL);
        r89_bb_mask(R_TXFIR0 + 0x18UL, 0x00FFFFFFUL, 0xFE5FCCUL);
        r89_bb_mask(R_TXFIR0 + 0x1CUL, 0x00FFFFFFUL, 0xFFDFF5UL);
    }

    /* ctrl_bw */
    r89_bb_mask(R_FC0_BW,   0xC0000000UL, (ULONG)bw);
    r89_bb_mask(R_CHBW_MOD, 0x00003000UL, 0UL);
    r89_bb_mask(R_CHBW_MOD, 0x00000F00UL, (ULONG)pri_idx);
    if (bw == R89_BW_40)
        r89_bb_mask(R_RXSC, 0x00000001UL, (pri_idx == R89_SC_20_UPPER) ? 1UL : 0UL);
    r89_rf_bw_setting(bw, 0);
    r89_rf_bw_setting(bw, 1);

    /* CCK CCA enable/disable */
    if (is_2g) {
        r89_bb_mask(R_RXCCA, 0x80000000UL, 0UL);
    } else {
        r89_bb_mask(R_RXCCA, 0x80000000UL, 1UL);
        r89_bbrst_for_rfk();
    }

    r89_spur_elim(central_ch);
    r89_bb_mask(R_MAC_PIN_SEL, 0x00FF0000UL, (ULONG)pri_ch);
    r89_bb_reset_all();

    /* ---- set_channel_help(exit) ---- */
    r89_cfg_ppdu_status(1);
    r89_bb_mask(R_ADC_FIFO, 0xFF000000UL, 0UL);
    r89_bb_mask(R_UPD_P0, 0x80000000UL, 1UL);
    r89_tssi_cont_en(1);
    r89_bb_reset_en(1);
    r89_resume_sch_tx(saved_tx);

    r89_set_txpwr(central_ch);

    g89_cur_ch      = pri_ch;
    g89_cur_central = central_ch;
    g89_cur_bw      = bw;
}
