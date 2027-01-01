/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89_hal.c - Hardware bring-up, power sequences, DLE/HFC/DMAC/CMAC init,
 *             Wi-Fi-only BT coex grant, diagnostics, and hw_ops_t registration
 *             for Realtek RTL8852AE (10EC:8852 & 10EC:A85A).
 *
 * Derived from Linux drivers/net/wireless/realtek/rtw89/mac.c & rtw8852a.c.
 */
#include "r89.h"

UCHAR  g89_cv    = R89_CHIP_CBV;
UCHAR  g89_fw_ok = 0;
USHORT g89_step  = 0;

/* ---- Power-on / Power-off sequence interpreter (PCIe 8852A) ---- */

#define PWR_CMD_WRITE 1
#define PWR_CMD_POLL  2
#define PWR_CMD_END   4

#define PWR_CV_A      0x01U
#define PWR_CV_B      0x02U
#define PWR_CV_ALL    0xFFU

typedef struct {
    USHORT addr;
    UCHAR  cv_msk;
    UCHAR  cmd;
    UCHAR  msk;
    UCHAR  val;
} r89_pwr_step_t;

/* Filtered for PWR_INTF_MSK_PCIE from Linux rtw8852a_pwron[] */
static const r89_pwr_step_t g89_pwron[] = {
    { 0x00C6, PWR_CV_B,   PWR_CMD_WRITE, 0x40, 0x40 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_WRITE, 0x18, 0x00 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_WRITE, 0x80, 0x00 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_WRITE, 0x04, 0x00 },
    { 0x0006, PWR_CV_ALL, PWR_CMD_POLL,  0x02, 0x02 },
    { 0x0006, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x01 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x01 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_POLL,  0x01, 0x00 },
    { 0x0088, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x01 },
    { 0x0088, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x00 },
    { 0x0088, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x01 },
    { 0x0088, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x00 },
    { 0x0088, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x01 },
    { 0x0083, PWR_CV_ALL, PWR_CMD_WRITE, 0x40, 0x00 },
    { 0x0080, PWR_CV_ALL, PWR_CMD_WRITE, 0x20, 0x20 },
    { 0x0024, PWR_CV_ALL, PWR_CMD_WRITE, 0x1F, 0x00 },
    { 0x02A0, PWR_CV_ALL, PWR_CMD_WRITE, 0x02, 0x02 },
    { 0x02A2, PWR_CV_ALL, PWR_CMD_WRITE, 0xE0, 0x00 },
    { 0x0071, PWR_CV_ALL, PWR_CMD_WRITE, 0x10, 0x00 },
    { 0x0010, PWR_CV_A,   PWR_CMD_WRITE, 0x04, 0x04 },
    { 0x02A0, PWR_CV_A,   PWR_CMD_WRITE, 0xC0, 0x00 },
    { 0xFFFF, PWR_CV_ALL, PWR_CMD_END,   0x00, 0x00 }
};

/* Filtered for PWR_INTF_MSK_PCIE from Linux rtw8852a_pwroff[] */
static const r89_pwr_step_t g89_pwroff[] = {
    { 0x02F0, PWR_CV_ALL, PWR_CMD_WRITE, 0xFF, 0x00 },
    { 0x02F1, PWR_CV_ALL, PWR_CMD_WRITE, 0xFF, 0x00 },
    { 0x0006, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x01 },
    { 0x0002, PWR_CV_ALL, PWR_CMD_WRITE, 0x03, 0x00 },
    { 0x0082, PWR_CV_ALL, PWR_CMD_WRITE, 0x03, 0x00 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_WRITE, 0x02, 0x02 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_POLL,  0x02, 0x00 },
    { 0x0091, PWR_CV_ALL, PWR_CMD_WRITE, 0x01, 0x00 },
    { 0x0092, PWR_CV_ALL, PWR_CMD_WRITE, 0x10, 0x10 },
    { 0x0005, PWR_CV_ALL, PWR_CMD_WRITE, 0x04, 0x04 },
    { 0xFFFF, PWR_CV_ALL, PWR_CMD_END,   0x00, 0x00 }
};

static int r89_run_pwr_seq(const r89_pwr_step_t *seq)
{
    UCHAR cv_bit = (UCHAR)(1U << (g89_cv & 7U));
    const r89_pwr_step_t *p;

    for (p = seq; p->cmd != PWR_CMD_END; p++) {
        if ((p->cv_msk & cv_bit) == 0)
            continue;
        if (p->cmd == PWR_CMD_WRITE) {
            UCHAR v = r89_r8((ULONG)p->addr);
            v = (UCHAR)((v & (UCHAR)~p->msk) | (p->val & p->msk));
            r89_w8((ULONG)p->addr, v);
        } else if (p->cmd == PWR_CMD_POLL) {
            ULONG i;
            int ok = 0;
            for (i = 0; i < 2000UL; i++) {
                UCHAR v = r89_r8((ULONG)p->addr);
                if (((v ^ p->val) & p->msk) == 0) {
                    ok = 1;
                    break;
                }
                dd_msleep(1);
            }
            if (!ok)
                return -1;
        }
    }
    return 0;
}

static int r89_pwr_on(void)
{
    ULONG pwr_st = (r89_r32(R_AX_IC_PWR_STATE) & B_AX_WLMAC_PWR_STE_MSK)
                   >> B_AX_WLMAC_PWR_STE_SH;
    if (pwr_st == MAC_AX_MAC_ON) {
        (void)r89_run_pwr_seq(g89_pwroff);
        dd_msleep(5);
    }
    if (r89_run_pwr_seq(g89_pwron) != 0) {
        (void)r89_run_pwr_seq(g89_pwroff);
        dd_msleep(5);
        if (r89_run_pwr_seq(g89_pwron) != 0)
            return -1;
    }
    return 0;
}

static void r89_pwr_off(void)
{
    (void)r89_run_pwr_seq(g89_pwroff);
}

/* ---- DLE (WDE + PLE) and HFC init (DLFW and SCC modes) ---- */

static void r89_set_qta(ULONG reg, USHORT mn, USHORT mx)
{
    r89_w32(reg, ((ULONG)mn & 0x0FFFUL) | (((ULONG)mx & 0x0FFFUL) << 16));
}

static int r89_dle_init(int scc_mode)
{
    ULONG v;

    /* Disable WDE/PLE, enable WDE/PLE clocks */
    r89_w32_clr(R_AX_DMAC_FUNC_EN, B_AX_DLE_WDE_EN | B_AX_DLE_PLE_EN);
    r89_w32_set(R_AX_DMAC_CLK_EN,  B_AX_DLE_WDE_EN | B_AX_DLE_PLE_EN);

    if (!scc_mode) {
        /* DLFW mode: wde_size4 {64B, 0, 4096}, ple_size4 {128B, 64, 1472} */
        /* bound = (0 + 4096) * 64 / 8192 = 32 */
        v = r89_r32(R_AX_WDE_PKTBUF_CFG);
        v = (v & ~0x1FFF3F03UL) | (0UL) | (0UL << 8) | (0UL << 16);
        r89_w32(R_AX_WDE_PKTBUF_CFG, v);

        v = r89_r32(R_AX_PLE_PKTBUF_CFG);
        v = (v & ~0x1FFF3F03UL) | (1UL) | (32UL << 8) | (64UL << 16);
        r89_w32(R_AX_PLE_PKTBUF_CFG, v);

        /* WDE quotas: ext_wde_min_qt_wcpu from SCC wde_qt0.wcpu = 196 */
        r89_set_qta(R_AX_WDE_QTA0_CFG, 0, 0);
        r89_set_qta(R_AX_WDE_QTA1_CFG, 196, 0);
        r89_set_qta(R_AX_WDE_QTA3_CFG, 0, 0);
        r89_set_qta(R_AX_WDE_QTA4_CFG, 0, 0);

        /* PLE quotas (ple_qt13) */
        r89_set_qta(R_AX_PLE_QTA0_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA1_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA2_CFG,  16, 16);
        r89_set_qta(R_AX_PLE_QTA3_CFG,  48, 48);
        r89_set_qta(R_AX_PLE_QTA4_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA5_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA6_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA7_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA8_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA9_CFG,  0, 0);
        r89_set_qta(R_AX_PLE_QTA10_CFG, 0, 0);
    } else {
        /* SCC PCIe mode: wde_size0 {64B, 4095, 1}, ple_size0 {128B, 1520, 16} */
        /* bound = (4095 + 1) * 64 / 8192 = 32 */
        v = r89_r32(R_AX_WDE_PKTBUF_CFG);
        v = (v & ~0x1FFF3F03UL) | (0UL) | (0UL << 8) | (4095UL << 16);
        r89_w32(R_AX_WDE_PKTBUF_CFG, v);

        v = r89_r32(R_AX_PLE_PKTBUF_CFG);
        v = (v & ~0x1FFF3F03UL) | (1UL) | (32UL << 8) | (1520UL << 16);
        r89_w32(R_AX_PLE_PKTBUF_CFG, v);

        /* WDE quotas (wde_qt0) */
        r89_set_qta(R_AX_WDE_QTA0_CFG, 3792, 3792);
        r89_set_qta(R_AX_WDE_QTA1_CFG, 196,  196);
        r89_set_qta(R_AX_WDE_QTA3_CFG, 0,    0);
        r89_set_qta(R_AX_WDE_QTA4_CFG, 107,  107);

        /* PLE quotas (min=ple_qt4, max=ple_qt5) */
        r89_set_qta(R_AX_PLE_QTA0_CFG,  264, 264);
        r89_set_qta(R_AX_PLE_QTA1_CFG,  0,   0);
        r89_set_qta(R_AX_PLE_QTA2_CFG,  16,  32);
        r89_set_qta(R_AX_PLE_QTA3_CFG,  20,  20);
        r89_set_qta(R_AX_PLE_QTA4_CFG,  26,  64);
        r89_set_qta(R_AX_PLE_QTA5_CFG,  13,  13);
        r89_set_qta(R_AX_PLE_QTA6_CFG,  356, 1101);
        r89_set_qta(R_AX_PLE_QTA7_CFG,  0,   0);
        r89_set_qta(R_AX_PLE_QTA8_CFG,  32,  64);
        r89_set_qta(R_AX_PLE_QTA9_CFG,  40,  128);
        r89_set_qta(R_AX_PLE_QTA10_CFG, 8,   120);
    }

    r89_w32_set(R_AX_DMAC_FUNC_EN, B_AX_DLE_WDE_EN | B_AX_DLE_PLE_EN);
    if (r89_poll32(R_AX_WDE_INI_STATUS, WDE_MGN_INI_RDY, WDE_MGN_INI_RDY, 5000UL) != 0)
        return -1;
    if (r89_poll32(R_AX_PLE_INI_STATUS, PLE_MGN_INI_RDY, PLE_MGN_INI_RDY, 5000UL) != 0)
        return -2;
    return 0;
}

static void r89_hfc_init(int en_all)
{
    static const USHORT ch_min[12] = { 128,128,128,128,128,128,128,128,32,128,32,128 };
    static const UCHAR  ch_grp[12] = {   0,  0,  0,  0,  1,  1,  1,  1, 0,  0, 1,  1 };
    ULONG v;
    int ch;

    r89_w32_clr(R_AX_HCI_FC_CTRL, B_AX_HCI_FC_EN | B_AX_HCI_FC_CH12_EN);

    if (!en_all) {
        /* DLFW pre-init: only CH12 H2C pre-cost = 40 */
        r89_w32(R_AX_CH_PAGE_CTRL, 40UL << 16);
        r89_w32_mask(R_AX_HCI_FC_CTRL, B_AX_HCI_FC_CH12_FC_M, 0UL);
        r89_w32_set(R_AX_HCI_FC_CTRL, B_AX_HCI_FC_CH12_EN);
        return;
    }

    /* Full SCC PCIe HFC config */
    for (ch = 0; ch < 12; ch++) {
        v = ((ULONG)ch_min[ch]) | (1896UL << 16) | (ch_grp[ch] ? 0x80000000UL : 0UL);
        r89_w32(R_AX_ACH0_PAGE_CTRL + (ULONG)ch * 4UL, v);
    }
    r89_w32(R_AX_PUB_PAGE_CTRL1, 1896UL | (1896UL << 16));
    r89_w32(R_AX_WP_PAGE_CTRL2,  0UL);
    r89_w32(R_AX_CH_PAGE_CTRL,   2UL | (40UL << 16));
    r89_w32(R_AX_PUB_PAGE_CTRL2, 3792UL);
    r89_w32(R_AX_WP_PAGE_CTRL1,  0UL);

    /* mode=0 (POH), ch011_full_cond=1, others=0 */
    v = r89_r32(R_AX_HCI_FC_CTRL);
    v &= ~(B_AX_HCI_FC_MODE_MASK | B_AX_HCI_FC_WD_FC_MASK |
           B_AX_HCI_FC_CH12_FC_M | B_AX_HCI_FC_WP07_MASK |
           B_AX_HCI_FC_WP811_MASK);
    v |= (1UL << 4);
    r89_w32(R_AX_HCI_FC_CTRL, v);
    r89_w32_set(R_AX_HCI_FC_CTRL, B_AX_HCI_FC_EN | B_AX_HCI_FC_CH12_EN);
    dd_udelay(10);
}

/* ---- DMAC / CMAC / System init ---- */

static int r89_dmac_pre_init(void)
{
    r89_w32_set(R_AX_HCI_FUNC_EN, B_AX_HCI_TXDMA_EN | B_AX_HCI_RXDMA_EN);
    r89_w32(R_AX_DMAC_FUNC_EN,
            B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN | B_AX_DISPATCHER_EN | B_AX_PKT_BUF_EN);
    r89_w32(R_AX_DMAC_CLK_EN, B_AX_DISPATCHER_EN);
    if (r89_dle_init(0) != 0)
        return -1;
    r89_hfc_init(0);
    return 0;
}

static void r89_enable_bb_rf(int en)
{
    if (en) {
        r89_w8_set(R_AX_SYS_FUNC_EN, (UCHAR)(B_AX_FEN_BBRSTB | B_AX_FEN_BB_GLB_RSTN));
        r89_w32_set(R_AX_WLRF_CTRL,
                    B_AX_WLRF1_CTRL_7 | B_AX_WLRF1_CTRL_1 |
                    B_AX_WLRF_CTRL_7  | B_AX_WLRF_CTRL_1);
        r89_w8_set(R_AX_PHYREG_SET, PHYREG_SET_ALL_CYCLE);
    } else {
        r89_w8_clr(R_AX_SYS_FUNC_EN, (UCHAR)(B_AX_FEN_BBRSTB | B_AX_FEN_BB_GLB_RSTN));
        r89_w32_clr(R_AX_WLRF_CTRL,
                    B_AX_WLRF1_CTRL_7 | B_AX_WLRF1_CTRL_1 |
                    B_AX_WLRF_CTRL_7  | B_AX_WLRF_CTRL_1);
        r89_w8_clr(R_AX_PHYREG_SET, PHYREG_SET_ALL_CYCLE);
    }
}

static void r89_sys_init(void)
{
    r89_w32(R_AX_DMAC_FUNC_EN,
            B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN | B_AX_MAC_SEC_EN |
            B_AX_DISPATCHER_EN | B_AX_DLE_CPUIO_EN | B_AX_PKT_IN_EN |
            B_AX_DMAC_TBL_EN | B_AX_PKT_BUF_EN | B_AX_STA_SCH_EN |
            B_AX_TXPKT_CTRL_EN | B_AX_WD_RLS_EN | B_AX_MPDU_PROC_EN |
            B_AX_DMAC_CRPRT);
    r89_w32(R_AX_DMAC_CLK_EN,
            B_AX_MAC_SEC_EN | B_AX_DISPATCHER_EN | B_AX_DLE_CPUIO_EN |
            B_AX_PKT_IN_EN | B_AX_STA_SCH_EN | B_AX_TXPKT_CTRL_EN |
            B_AX_WD_RLS_EN | B_AX_BBRPT_CLK_EN);
    r89_w32_set(R_AX_CK_EN, B_AX_CMAC_CK_ALL);
    r89_w32_set(R_AX_CMAC_FUNC_EN, B_AX_CMAC_FUNC_ALL);
    r89_w32_set(R_AX_SPS_DIG_ON_CTRL0, B_AX_OCP_L1_MASK);
}

static int r89_dmac_init(void)
{
    ULONG v;

    if (r89_dle_init(1) != 0)
        return -1;
    r89_hfc_init(1);

    /* STA scheduler init */
    r89_w8_set(R_AX_SS_CTRL, (UCHAR)B_AX_SS_EN);
    if (r89_poll32(R_AX_SS_CTRL, B_AX_SS_INIT_DONE_1, B_AX_SS_INIT_DONE_1, 5000UL) != 0)
        return -2;
    r89_w32_set(R_AX_SS_CTRL, B_AX_SS_WARM_INIT_FLG);
    r89_w32_clr(R_AX_SS_CTRL, B_AX_SS_NONEMPTY_EN);

    /* MPDU proc init */
    r89_w32(R_AX_ACTION_FWD0,    0x02A95A95UL);
    r89_w32(R_AX_TF_FWD,         0x0000AA55UL);
    r89_w32_set(R_AX_MPDU_PROC,  B_AX_APPEND_FCS | B_AX_A_ICV_ERR);
    r89_w32(R_AX_CUT_AMSDU_CTRL, 0x010E05F0UL);

    /* Security engine init (8852A: full enc/dec, clear TX_PARTIAL_MODE) */
    v = r89_r32(R_AX_SEC_ENG_CTRL);
    v |= (B_AX_CLK_EN_CGCMP | B_AX_CLK_EN_WAPI | B_AX_CLK_EN_WEP_TKIP |
          B_AX_SEC_TX_ENC | B_AX_SEC_RX_DEC | B_AX_MC_DEC | B_AX_BC_DEC);
    v &= ~B_AX_TX_PARTIAL_MODE;
    r89_w32(R_AX_SEC_ENG_CTRL, v);
    r89_w32_set(R_AX_SEC_MPDU_PROC, B_AX_APPEND_ICV | B_AX_APPEND_MIC);

    /* Host WDRLS (RPQ release report) */
    r89_w32_mask(R_AX_WDRLS_CFG, B_AX_WDRLS_MODE_MASK, 2UL); /* POH */
    r89_w32_set(R_AX_RLSRPT0_CFG0, B_AX_RLSRPT0_FLTR_MASK);
    r89_w32_mask(R_AX_RLSRPT0_CFG1, B_AX_RLSRPT0_AGGNUM_M, 30UL);
    r89_w32_mask(R_AX_RLSRPT0_CFG1, B_AX_RLSRPT0_TO_MASK,  255UL);
    return 0;
}

static int r89_cmac_init(void)
{
    ULONG v;

    /* Scheduler init */
    r89_w32_mask(R_AX_PREBKF_CFG_1, B_AX_SIFS_MACTXEN_T1_M, 0x47UL);
    r89_w32_clr(R_AX_CCA_CFG_0, B_AX_BTCCA_EN);
    r89_w32_mask(R_AX_PREBKF_CFG_0, B_AX_PREBKF_TIME_MASK, 0x18UL); /* 24us */

    /* ADDR_CAM reset */
    v = r89_r32(R_AX_ADDR_CAM_CTRL);
    v |= (0x7FUL << 16) | B_AX_ADDR_CAM_CLR | B_AX_ADDR_CAM_EN;
    r89_w32(R_AX_ADDR_CAM_CTRL, v);
    if (r89_poll32(R_AX_ADDR_CAM_CTRL, B_AX_ADDR_CAM_CLR, 0UL, 5000UL) != 0)
        return -1;

    /* RX filter init */
    r89_w32(R_AX_MGNT_FLTR, RX_FLTR_FRAME_TO_HOST);
    r89_w32(R_AX_CTRL_FLTR, RX_FLTR_FRAME_TO_HOST);
    r89_w32(R_AX_DATA_FLTR, RX_FLTR_FRAME_TO_HOST);
    r89_w32(R_AX_RX_FLTR_OPT, R89_DEFAULT_RX_FLTR);
    /* PLCP header filter (VHT SU SIGB CRC chk cleared in rmac_init below) */
    r89_w16(R_AX_PLCP_HDR_FLTR, 0x006FU);

    /* CCA control + 8852A dis_resp_chk patch */
    v = r89_r32(R_AX_CCA_CONTROL);
    v |= 0x00F30F3DUL;
    v &= ~0x000C7042UL;
    r89_w32(R_AX_CCA_CONTROL, v);
    r89_w32_clr(R_AX_RSP_CHK_SIG,    0x00000007UL);
    r89_w32_clr(R_AX_TRXPTCL_RESP_0, 0x0000003FUL);

    /* NAV control */
    r89_w32_set(R_AX_WMAC_NAV_CTL, 0x00000007UL);
    r89_w32_mask(R_AX_WMAC_NAV_CTL, 0x0000FF00UL, 25UL);

    /* Spatial reuse */
    r89_w8_clr(R_AX_RX_SR_CTRL, 0x01U);
    r89_w8_set(R_AX_BSSID_SRC_CTRL, 0x01U);

    /* TMAC */
    r89_w32_clr(R_AX_MAC_LOOPBACK, 0x00000001UL);
    r89_w32_mask(R_AX_TCR0, 0x000000FFUL, 8UL);
    r89_w32_mask(R_AX_TXD_FIFO_CTRL, 0x0000007FUL, 48UL);
    r89_w32_mask(R_AX_TXD_FIFO_CTRL, 0x00007F00UL, 16UL);

    /* TRXPTCL (8852A SIFS CCK=10, OFDM=16) */
    r89_w32_mask(R_AX_TRXPTCL_RESP_0, 0x0000FF00UL, 10UL);
    r89_w32_mask(R_AX_TRXPTCL_RESP_0, 0x00FF0000UL, 16UL);
    r89_w32_set(R_AX_RXTRIG_TEST_USER_2, 0x00000001UL);
    r89_w32_mask(R_AX_TRXPTCL_RRSR_CTL_0, 0x00000001UL, 0UL);
    r89_w32_mask(R_AX_TRXPTCL_RRSR_CTL_0, 0x00000006UL, 2UL);

    /* RMAC: BA CAM reset + SSN sel + deadlock protect + RCR + max MPDU len */
    r89_w32_mask(R_AX_RESPBA_CAM_CTRL, 0x00000030UL, 3UL);
    (void)r89_poll32(R_AX_RESPBA_CAM_CTRL, 0x00000030UL, 0UL, 2000UL);
    r89_w8_set(R_AX_RESPBA_CAM_CTRL, 0x04U);
    r89_w16_mask(R_AX_DLK_PROTECT_CTL, 0x00FFU, 15U);
    r89_w16_mask(R_AX_DLK_PROTECT_CTL, 0xFF00U, (g89_cv == R89_CHIP_CBV) ? 0U : 32U);
    r89_w8_mask(R_AX_RCR, 0x0FU, 1U);
    if (g89_cv == R89_CHIP_CBV)
        r89_w16_set(R_AX_RCR, 0x1000U);
    /* rx_max_len = min(127*128, 11966) / 512 = 23 */
    r89_w32_mask(R_AX_RX_FLTR_OPT, B_AX_RX_MPDU_MAX_LEN_M, 23UL);

    /* CMAC common */
    r89_w32(R_AX_TX_SUB_CARRIER_VAL, 0UL);
    r89_w32_mask(R_AX_PTCL_RRSR1, B_AX_RRSR_RATE_EN_MASK, 3UL);

    /* PTCL */
    v = r89_r32(R_AX_SIFS_SETTING);
    v = (v & ~0x0000FFC0UL) | (1UL << 6) | (1UL << 10) | 0x00000001UL;
    r89_w32(R_AX_SIFS_SETTING, v);
    r89_w32_mask(R_AX_PTCL_FSM_MON, 0x0000003FUL, 2UL);
    r89_w32_clr(R_AX_PTCL_FSM_MON,  0x00000040UL);
    r89_w8_set(R_AX_PTCL_COMMON_SET0, 0x03U);
    r89_w8_clr(R_AX_PTCL_COMMON_SET0, 0x1CU);
    r89_w8_mask(R_AX_PTCLRPT_FULL_HDL, 0x03U, 2U);
    r89_w32_mask(R_AX_AGG_LEN_VHT_0, 0x000FFFFFUL, 0x3FF80UL);

    return 0;
}

/* ---- Wi-Fi-only BT coex grant (no BT coex needed on OS/2) ---- */

static void r89_btc_wifi_only(void)
{
    /* rtw89_mac_cfg_ctrl_path(true): WL controls LTE/coex mux */
    r89_w8_set(R_AX_SYS_SDIO_CTRL + 3UL, 0x04U);
    /* GNT_WL = 1 (SW ctrl + val), GNT_BT = 0 (SW ctrl, val=0) for band 0 & 1 */
    (void)r89_write_lte(R_AX_LTE_SW_CFG_1,
                        0x00000300UL | 0x00003000UL | 0x00004400UL |
                        0x03000000UL | 0x30000000UL | 0x44000000UL);
}

/* ---- Helpers shared with r89_phy.c & r89_sta.c ---- */

int r89_stop_sch_tx(ULONG *saved_tx_en)
{
    *saved_tx_en = (ULONG)r89_r16(R_AX_CTN_TXEN);
    r89_w16(R_AX_CTN_TXEN, 0U);
    return 0;
}

void r89_resume_sch_tx(ULONG saved_tx_en)
{
    r89_w16(R_AX_CTN_TXEN, (USHORT)saved_tx_en);
}

void r89_cfg_ppdu_status(int enable)
{
    if (!enable) {
        r89_w32_clr(R_AX_PPDU_STAT, B_AX_PPDU_STAT_RPT_EN);
        return;
    }
    r89_w32(R_AX_PPDU_STAT,
            B_AX_PPDU_STAT_RPT_EN | B_AX_APP_MAC_INFO_RPT |
            B_AX_APP_PLCP_HDR_RPT | B_AX_PPDU_STAT_CRC32);
    r89_w32_mask(R_AX_HW_RPT_FWD, B_AX_FWD_PPDU_STAT_M, 1UL);
}

void r89_mac_dmac_tbl_init(UCHAR mac_id)
{
    int i;
    for (i = 0; i < 4; i++)
        r89_mac_mem_w32(DMAC_TBL_BASE_ADDR, ((ULONG)mac_id << 4) + ((ULONG)i << 2), 0UL);
}

void r89_mac_cmac_tbl_init(UCHAR mac_id)
{
    ULONG base = CMAC_TBL_BASE_ADDR + (ULONG)mac_id * CCTL_INFO_SIZE;
    r89_w32(R_AX_FILTER_MODEL_ADDR, base);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 0UL,  0x00000004UL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 4UL,  0x400A0004UL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 8UL,  0x00000000UL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 12UL, 0x00000000UL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 16UL, 0x00000000UL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 20UL, 0x0E43000BUL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 24UL, 0x00000000UL);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY + 28UL, 0x000B8109UL);
}

void r89_mac_set_macid_pause(UCHAR mac_id, int pause)
{
    ULONG reg = R_AX_MACID_SLEEP_0 + ((ULONG)(mac_id >> 5) << 2);
    ULONG bit = 1UL << (mac_id & 31U);
    if (pause)
        r89_w32_set(reg, bit);
    else
        r89_w32_clr(reg, bit);
}

/* ---- Top-level hw_ops_t callbacks ---- */

static int r89_hw_pci_match(USHORT ven, USHORT dev, USHORT subven, USHORT subdev)
{
    (void)subven; (void)subdev;
    if (ven == 0x10ECU && (dev == 0x8852U || dev == 0xA85AU)) {
        g_bar_cfg = 0x18;          /* BAR2 (64-bit MMIO) */
        g_bar_len = 0x00100000UL;  /* 1 MB MMIO window   */
        g_hw_nss  = 2;             /* 2x2 MIMO           */
        return 1;
    }
    return 0;
}

static char *r89_hw_name(void)    { return "RTL8852AE"; }
static char *r89_hw_fw_name(void) { return "RTL8852AE.FW"; }
static USHORT r89_boot_fw_files(const char **f1, const char **f2)
{
    *f1 = "RTL8852AE.FW";
    *f2 = NULL;
    return 0;
}

static int r89_hw_fw_is_mine(UCHAR FAR *head, USHORT n)
{
    if (n < 96U)
        return 0;
    if (head[0] == R89_MFW_SIG && head[1] >= 1 && head[1] <= 16) {
        USHORT cid = (USHORT)((USHORT)head[0x52] | ((USHORT)head[0x53] << 8));
        if (cid == 0x8852U)
            return 1;
    }
    if (((USHORT)head[2] | ((USHORT)head[3] << 8)) == 0x8852U)
        return 1;
    return 0;
}

static int r89_hw_up(void)
{
    int rc;

    g_hw_ready  = 0;
    g_hw_failed = 0;
    g89_fw_ok   = 0;

    g_hw_state = g89_step = 1;
    if (!g_fwblob.done || !g_fwblob.len) { g_hw_failed = 1; return -1; }

    g_hw_state = g89_step = 2;
    pci_enable();

    g_hw_state = g89_step = 3;
    if (bar_map() != 0) { dd_err("r89 bar_map", g_bar0); g_hw_failed = 1; return -2; }

    g_hw_state = g89_step = 4;
    if (r89_trx_alloc() != 0) { dd_err("r89 trx_alloc", 0); g_hw_failed = 1; return -3; }
    if (g_in_initdone && g_opt_f == 2) {
        g_boot_irq_pend = 1;
    } else {
        g_boot_irq_pend = 0;
        hook_init();
        if (irq_hook() != 0) {
            tstr("[r89: no interrupt: polled]"); tnl();
        }
    }

    g_hw_state = g89_step = 5;
    g89_cv = (UCHAR)((r89_r32(R_AX_SYS_CFG1) & B_AX_CHIP_VER_MASK) >> B_AX_CHIP_VER_SH);
    rc = r89_fw_parse_blob(g89_cv);
    if (rc != 0) { dd_err("r89 fw_parse", (ULONG)(-rc)); g_hw_failed = 1; return -4; }

    g_hw_state = g89_step = 6;
    if (r89_pwr_on() != 0) { dd_err("r89 pwr_on", r89_r32(R_AX_IC_PWR_STATE)); g_hw_failed = 1; return -5; }

    g_hw_state = g89_step = 7;
    if (r89_dmac_pre_init() != 0) { dd_err("r89 dmac_pre", r89_r32(R_AX_WDE_INI_STATUS)); goto fail; }
    if (r89_pci_mac_pre_init() != 0) { dd_err("r89 pci_pre", r89_r32(R_AX_PCIE_INIT_CFG1)); goto fail; }

    g_hw_state = g89_step = 8;
    rc = r89_fw_download();
    if (rc != 0) { dd_err("r89 fw_dl", r89_r32(R_AX_WCPU_FW_CTRL)); goto fail; }

    g_hw_state = g89_step = 9;
    r89_enable_bb_rf(1);
    r89_sys_init();
    if (r89_dmac_init() != 0) { dd_err("r89 dmac_init", r89_r32(R_AX_SS_CTRL)); goto fail; }
    if (r89_cmac_init() != 0) { dd_err("r89 cmac_init", r89_r32(R_AX_ADDR_CAM_CTRL)); goto fail; }
    (void)r89_pci_mac_post_init();

    g_hw_state = g89_step = 10;
    (void)r89_efuse_read(g_hw_mac);
    if (g89_ef_ok)
        os_adopt_hw_mac(g_hw_mac);
    r89_xtal_init();

    g_hw_state = g89_step = 11;
    r89_phy_init_bb_rf();
    r89_btc_wifi_only();
    r89_rck();
    r89_set_txpwr_ctrl();

    g_hw_state = g89_step = 12;
    r89_sta_reset();
    r89_set_channel_full(1, 1, R89_BW_20);
    if (r89_vif_init() != 0) { dd_err("r89 vif_init", g89_h2c_sent); goto fail; }
    r89_cfg_ppdu_status(1);

    g89_trx_on = 1;
    if (!g_boot_irq_pend)
        r89_pci_enable_intr();
    g_hw_state = g89_step = 0x64;
    g_hw_ready = 1;
    return 0;

fail:
    r89_pci_deinit();
    r89_enable_bb_rf(0);
    r89_pwr_off();
    g_hw_failed = 1;
    return -10;
}

static void r89_hw_down(void)
{
    g_hw_ready = 0;
    g89_trx_on = 0;
    r89_pci_deinit();
    r89_enable_bb_rf(0);
    r89_pwr_off();
    g_hw_state = g89_step = 0;
}

static void r89_hw_status(void (*ps)(const char *), void (*ph)(ULONG v, USHORT digits), void (*nl)(void))
{
    ps("R89 step="); ph(g89_step, 2); ps(" cv="); ph(g89_cv, 1);
    ps(" rfe="); ph(g89_rfe_type, 2); ps(" xtal="); ph(g89_xtal_k, 2);
    ps(" ef="); ph(g89_ef_ok, 1); nl();

    ps("FW ver="); ph(g89_fw.ver_maj, 2); ps("."); ph(g89_fw.ver_min, 2);
    ps("."); ph(g89_fw.ver_sub, 2); ps(" ok="); ph(g89_fw_ok, 1);
    ps(" elm="); ph((ULONG)g89_fw.elm_count, 2); ps(" h2c="); ph(g89_h2c_sent, 4); nl();

    ps("PHY ch="); ph(g89_cur_ch, 2); ps(" cen="); ph(g89_cur_central, 2);
    ps(" bw="); ph((g89_cur_bw == R89_BW_80) ? 80UL : (g89_cur_bw == R89_BW_40) ? 40UL : 20UL, 2);
    ps(" rssi=-"); ph((ULONG)(g89_last_rssi < 0 ? -g89_last_rssi : 0), 2); nl();

    if (g_nbarsel) {
        ps("REGS FWCTL="); ph(r89_r32(R_AX_WCPU_FW_CTRL), 8);
        ps(" DMAC="); ph(r89_r32(R_AX_DMAC_FUNC_EN), 8);
        ps(" CMAC="); ph(r89_r32(R_AX_CMAC_FUNC_EN), 8); nl();
        ps("IDX RXQ="); ph(r89_r32(R_AX_RXQ_RXBD_IDX), 8);
        ps(" RPQ="); ph(r89_r32(R_AX_RPQ_RXBD_IDX), 8);
        ps(" ACH0="); ph(r89_r32(R_AX_ACH0_TXBD_IDX), 8);
        ps(" CH8="); ph(r89_r32(R_AX_CH8_TXBD_IDX), 8); nl();
    }

    ps("RX ok="); ph(g89_rx_ok, 4); ps(" ppdu="); ph(g89_rx_ppdu, 4);
    ps(" c2h="); ph(g89_rx_c2h, 4); ps(" crc="); ph(g89_rx_crc, 4);
    ps(" irq="); ph(g89_irq_cnt, 4); ps(" svc="); ph(g89_svc_runs, 4); nl();

    ps("TX ok="); ph(g89_tx_ok, 4); ps(" err="); ph(g89_tx_err, 4);
    ps(" rpq="); ph(g89_tx_rpq, 4); ps(" keys="); ph(g89_keys_p, 2);
    ps("/"); ph(g89_keys_g, 2); ps(" scans="); ph(g89_scan_n, 4); nl();
}

static ULONG r89_hexp(const char **pp)
{
    const char *p = *pp;
    ULONG v = 0;
    while (*p == ' ') p++;
    for (; *p; p++) {
        if      (*p >= '0' && *p <= '9') v = (v << 4) | (ULONG)(*p - '0');
        else if (*p >= 'a' && *p <= 'f') v = (v << 4) | (ULONG)(*p - 'a' + 10);
        else if (*p >= 'A' && *p <= 'F') v = (v << 4) | (ULONG)(*p - 'A' + 10);
        else break;
    }
    *pp = p;
    return v;
}

static int r89_hw_cmd(char *c)
{
    const char *p;
    if (c[0] == 'r' && c[1] == '4' && c[2] == ' ') {
        if (bar_map() == 0) {
            ULONG a;
            p = c + 3; a = r89_hexp(&p);
            tstr("[r4 "); th32(a); tcom('='); th32(r89_r32(a)); tcom(']'); tnl();
        }
        return 1;
    }
    if (c[0] == 'w' && c[1] == '4' && c[2] == ' ') {
        if (bar_map() == 0) {
            ULONG a, v;
            p = c + 3; a = r89_hexp(&p); v = r89_hexp(&p);
            r89_w32(a, v);
        }
        return 1;
    }
    if (c[0] == 'r' && c[1] == 'f' && c[2] == ' ') {
        if (g_hw_ready) {
            ULONG path, a;
            p = c + 3; path = r89_hexp(&p); a = r89_hexp(&p);
            tstr("[rf"); th8((UCHAR)path); tcom(' '); th8((UCHAR)a);
            tcom('='); th32(r89_rf_r((int)(path & 1UL), a, R89_RFREG_MASK)); tcom(']'); tnl();
        }
        return 1;
    }
    if (c[0] == 'c' && c[1] == 'h' && c[2] == ' ') {
        if (g_hw_ready && !g_joined) {
            UCHAR ch;
            p = c + 3; ch = (UCHAR)r89_hexp(&p);
            r89_set_channel_full(ch, ch, R89_BW_20);
        }
        return 1;
    }
    if (c[0] == 'r' && c[1] == 'a' && c[2] == 't' && c[3] == 'e') {
        ULONG v;
        p = c + 4; v = r89_hexp(&p);
        if (v == 0xFFUL) g89_txrate_auto = 1;
        else { g89_txrate_auto = 0; g89_txrate = (UCHAR)v; }
        return 1;
    }
    if (c[0] == 'c' && c[1] == 't' && c[2] == 'l') {
        p = c + 3; g89_ctlrate = (UCHAR)r89_hexp(&p);
        return 1;
    }
    if (c[0] == 'd' && c[1] == 'o' && c[2] == 'w' && c[3] == 'n') {
        r89_hw_down();
        return 1;
    }
    return 0;
}

const hw_ops_t g_r89_ops = {
    r89_hw_pci_match,
    r89_hw_name,
    r89_hw_fw_name,
    r89_boot_fw_files,
    r89_hw_fw_is_mine,
    r89_hw_up,
    r89_hw_down,
    r89_hw_service,
    r89_hw_wait,
    r89_hw_irq,
    r89_hw_hook,
    r89_pci_enable_intr,
    r89_hw_status,
    r89_hw_cmd,
    r89_hw_scan,
    r89_hw_chan_vht80,
    r89_hw_chan_ht40,
    r89_hw_join_prepare,
    r89_hw_join_complete,
    r89_hw_leave,
    r89_hw_mgmt_tx,
    r89_hw_key_set,
    r89_hw_key_clear,
    r89_hw_data_tx,
    r89_tx_room
};
