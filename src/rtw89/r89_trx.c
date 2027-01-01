/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89_trx.c - PCIe DMA rings (TXBD/TXWD/WP/TXADDR, RXQ, RPQ), interrupt
 *             handling, and frame TX/RX path for Realtek RTL8852AE.
 *
 * Derived from Linux drivers/net/wireless/realtek/rtw89/pci.c & core.c.
 */
#include "r89.h"

/* Ring sizes sized for OS/2's contiguous DMA pool (~235 KB total) */
#define R89_RXQ_LEN         32
#define R89_RXQ_BUFSZ       4096
#define R89_RPQ_LEN         32
#define R89_RPQ_BUFSZ       512
#define R89_TX_DATA_LEN     16
#define R89_TX_DATA_BUFSZ   2048
#define R89_TX_FW_LEN       8
#define R89_TX_FW_BUFSZ     2560
#define R89_TX_DUMMY_LEN    4
#define R89_TXWD_PAGE_SZ    64   /* 24B body + 24B info + 8B WP + 8B addr_info */

/* Descriptor register map for all 13 AX TX channels (rtw89_pci_ch_dma_addr_set) */
typedef struct {
    ULONG num_reg;
    ULONG idx_reg;
    ULONG desa_reg;
    ULONG bdram_reg;
    UCHAR sidx;
    UCHAR max_num;
    UCHAR min_num;
} r89_txch_hw_t;

static const r89_txch_hw_t g89_txch_hw[R89_TXCH_NUM] = {
    /* ACH0..ACH7 */
    { 0x1024UL, 0x1058UL, 0x1110UL, 0x1200UL,  0, 5, 2 },
    { 0x1026UL, 0x105CUL, 0x1118UL, 0x1204UL,  5, 5, 2 },
    { 0x1028UL, 0x1060UL, 0x1120UL, 0x1208UL, 10, 5, 2 },
    { 0x102AUL, 0x1064UL, 0x1128UL, 0x120CUL, 15, 5, 2 },
    { 0x102CUL, 0x1068UL, 0x1130UL, 0x1210UL, 20, 5, 2 },
    { 0x102EUL, 0x106CUL, 0x1138UL, 0x1214UL, 25, 5, 2 },
    { 0x1030UL, 0x1070UL, 0x1140UL, 0x1218UL, 30, 5, 2 },
    { 0x1032UL, 0x1074UL, 0x1148UL, 0x121CUL, 35, 5, 2 },
    /* CH8 (B0 MGMT), CH9 (B0 HI), CH10 (B1 MGMT), CH11 (B1 HI), CH12 (FWCMD) */
    { 0x1034UL, 0x1078UL, 0x1150UL, 0x1220UL, 40, 5, 1 },
    { 0x1036UL, 0x107CUL, 0x1158UL, 0x1224UL, 45, 5, 1 },
    { 0x1338UL, 0x137CUL, 0x1358UL, 0x1320UL, 50, 5, 1 },
    { 0x133AUL, 0x1380UL, 0x1360UL, 0x1324UL, 55, 5, 1 },
    { 0x1038UL, 0x1080UL, 0x1160UL, 0x1228UL, 60, 4, 1 }
};

typedef struct {
    DMA    bd;
    USHORT len;
    USHORT wp;
    USHORT rp;
    DMA    wd[R89_TX_DATA_LEN];
    DMA    buf[R89_TX_DATA_LEN];
    UCHAR  busy[R89_TX_DATA_LEN];
} r89_tx_ring_t;

typedef struct {
    DMA    bd;
    USHORT len;
    USHORT wp;
    USHORT rp;
    USHORT bufsz;
    DMA    buf[R89_RXQ_LEN];
} r89_rx_ring_t;

static r89_tx_ring_t g89_tx[R89_TXCH_NUM];
static r89_rx_ring_t g89_rxq;
static r89_rx_ring_t g89_rpq;
static int           g89_rings_alloc = 0;

static USHORT g89_svc_lock = 0, g89_svc_again = 0, g89_irq_masked = 1, g89_irq_en = 0;
static USHORT g89_rpq_lock = 0;

USHORT g89_trx_on    = 0;
ULONG  g89_rx_ok     = 0, g89_rx_crc = 0, g89_rx_ppdu = 0, g89_rx_c2h = 0;
ULONG  g89_tx_ok     = 0, g89_tx_err = 0, g89_tx_rpq  = 0, g89_irq_cnt = 0;
ULONG  g89_svc_runs  = 0, g89_hisr_last = 0;
int    g89_last_rssi = -60;

static const ULONG g89_himr00 = B_AX_RXDMA_INT_EN | B_AX_RPQDMA_INT_EN
                              | B_AX_RDU_INT_EN   | B_AX_RPQBD_FULL_INT;

static void r89_put16_p(UCHAR *p, USHORT v)
{
    p[0] = (UCHAR)(v & 0xFFU);
    p[1] = (UCHAR)(v >> 8);
}

static void r89_put32_p(UCHAR *p, ULONG v)
{
    p[0] = (UCHAR)(v & 0xFFUL);
    p[1] = (UCHAR)((v >> 8) & 0xFFUL);
    p[2] = (UCHAR)((v >> 16) & 0xFFUL);
    p[3] = (UCHAR)((v >> 24) & 0xFFUL);
}

static ULONG r89_get32_p(const UCHAR *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8)
         | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static void r89_fill_rxbd(UCHAR *bd, USHORT bufsz, ULONG pa)
{
    r89_put16_p(bd + 0, bufsz);
    r89_put16_p(bd + 2, 0U);
    r89_put32_p(bd + 4, pa);
}

static void r89_init_rx_bds(r89_rx_ring_t *r)
{
    USHORT i;
    for (i = 0; i < r->len; i++) {
        r89_fill_rxbd(DPTR(r->bd) + (ULONG)i * 8UL, r->bufsz, r->buf[i].phys);
        r89_put32_p(DPTR(r->buf[i]), 0UL);
    }
    r->wp = 0;
    r->rp = 0;
}

int r89_trx_alloc(void)
{
    int ch, i;

    if (g89_rings_alloc)
        return 0;

    if (dma_get_al((USHORT)(R89_RXQ_LEN * 8), 16, &g89_rxq.bd))
        return -1;
    fmemset(DPTR(g89_rxq.bd), 0, (USHORT)(R89_RXQ_LEN * 8));
    g89_rxq.len   = R89_RXQ_LEN;
    g89_rxq.bufsz = R89_RXQ_BUFSZ;
    for (i = 0; i < R89_RXQ_LEN; i++) {
        if (dma_get_al(R89_RXQ_BUFSZ, 16, &g89_rxq.buf[i]))
            return -2;
    }

    if (dma_get_al((USHORT)(R89_RPQ_LEN * 8), 16, &g89_rpq.bd))
        return -3;
    fmemset(DPTR(g89_rpq.bd), 0, (USHORT)(R89_RPQ_LEN * 8));
    g89_rpq.len   = R89_RPQ_LEN;
    g89_rpq.bufsz = R89_RPQ_BUFSZ;
    for (i = 0; i < R89_RPQ_LEN; i++) {
        if (dma_get_al(R89_RPQ_BUFSZ, 16, &g89_rpq.buf[i]))
            return -4;
    }

    for (ch = 0; ch < R89_TXCH_NUM; ch++) {
        USHORT n;
        if (ch == R89_TXCH_ACH0 || ch == R89_TXCH_CH8)
            n = R89_TX_DATA_LEN;
        else if (ch == R89_TXCH_CH12)
            n = R89_TX_FW_LEN;
        else
            n = R89_TX_DUMMY_LEN;

        if (dma_get_al((USHORT)(n * 8), 16, &g89_tx[ch].bd))
            return -5;
        fmemset(DPTR(g89_tx[ch].bd), 0, (USHORT)(n * 8));
        g89_tx[ch].len = n;

        if (ch == R89_TXCH_ACH0 || ch == R89_TXCH_CH8) {
            for (i = 0; i < (int)n; i++) {
                if (dma_get_al(R89_TXWD_PAGE_SZ, 16, &g89_tx[ch].wd[i]))
                    return -6;
                if (dma_get_al(R89_TX_DATA_BUFSZ, 16, &g89_tx[ch].buf[i]))
                    return -7;
                g89_tx[ch].busy[i] = 0;
            }
        } else if (ch == R89_TXCH_CH12) {
            for (i = 0; i < (int)n; i++) {
                if (dma_get_al(R89_TX_FW_BUFSZ, 16, &g89_tx[ch].buf[i]))
                    return -8;
                g89_tx[ch].busy[i] = 0;
            }
        }
    }

    g89_rings_alloc = 1;
    return 0;
}

static void r89_pci_ctrl_dma_all(int en)
{
    if (en)
        r89_w32_set(R_AX_PCIE_INIT_CFG1, B_AX_TXHCI_EN | B_AX_RXHCI_EN);
    else
        r89_w32_clr(R_AX_PCIE_INIT_CFG1, B_AX_TXHCI_EN | B_AX_RXHCI_EN);
}

static void r89_pci_ctrl_txdma_ch(int en)
{
    if (en) {
        r89_w32_clr(R_AX_PCIE_DMA_STOP1, B_AX_TX_STOP1_ALL);
        r89_w32_clr(R_AX_PCIE_DMA_STOP2, B_AX_TX_STOP2_ALL);
    } else {
        r89_w32_set(R_AX_PCIE_DMA_STOP1, B_AX_TX_STOP1_ALL);
        r89_w32_set(R_AX_PCIE_DMA_STOP2, B_AX_TX_STOP2_ALL);
    }
}

static void r89_pci_clr_idx_all(void)
{
    r89_w32_set(R_AX_TXBD_RWPTR_CLR1, B_AX_TXBD_CLR1_ALL);
    r89_w32_set(R_AX_TXBD_RWPTR_CLR2, B_AX_TXBD_CLR2_ALL);
    r89_w32_set(R_AX_RXBD_RWPTR_CLR, B_AX_CLR_RXQ_IDX | B_AX_CLR_RPQ_IDX);
}

static void r89_pci_reset_trx_rings(void)
{
    int ch, i;
    ULONG v;

    for (ch = 0; ch < R89_TXCH_NUM; ch++) {
        g89_tx[ch].wp = 0;
        g89_tx[ch].rp = 0;
        for (i = 0; i < R89_TX_DATA_LEN; i++)
            g89_tx[ch].busy[i] = 0;

        r89_w16(g89_txch_hw[ch].num_reg, g89_tx[ch].len);
        v = ((ULONG)g89_txch_hw[ch].sidx)
          | ((ULONG)g89_txch_hw[ch].max_num << 8)
          | ((ULONG)g89_txch_hw[ch].min_num << 16);
        r89_w32(g89_txch_hw[ch].bdram_reg, v);
        r89_w32(g89_txch_hw[ch].desa_reg, g89_tx[ch].bd.phys);
        r89_w32(g89_txch_hw[ch].desa_reg + 4UL, 0UL);
    }

    r89_init_rx_bds(&g89_rxq);
    r89_w16(R_AX_RXQ_RXBD_NUM, g89_rxq.len);
    r89_w32(R_AX_RXQ_RXBD_DESA_L, g89_rxq.bd.phys);
    r89_w32(R_AX_RXQ_RXBD_DESA_L + 4UL, 0UL);

    r89_init_rx_bds(&g89_rpq);
    r89_w16(R_AX_RPQ_RXBD_NUM, g89_rpq.len);
    r89_w32(R_AX_RPQ_RXBD_DESA_L, g89_rpq.bd.phys);
    r89_w32(R_AX_RPQ_RXBD_DESA_L + 4UL, 0UL);
}

int r89_pci_mac_pre_init(void)
{
    ULONG lbc;

    if (r89_trx_alloc() != 0)
        return -1;

    r89_w32_clr(R_AX_PCIE_EXP_CTRL, B_AX_SIC_FORCE_CLKREQ);

    lbc = r89_r32(R_AX_LBC_WATCHDOG);
    lbc = (lbc & ~B_AX_LBC_TIMER_MASK) | (2UL << 4) | B_AX_LBC_FLAG | B_AX_LBC_EN;
    r89_w32(R_AX_LBC_WATCHDOG, lbc);

    r89_w32_set(R_AX_PCIE_DBG_CTRL, B_AX_ASFF_FULL_NO_STK | B_AX_EN_STUCK_DBG);
    r89_w32_set(R_AX_PCIE_EXP_CTRL, B_AX_EN_CHKDSC_NO_RX);
    r89_w32_set(R_AX_PCIE_INIT_CFG1, B_AX_PCIE_TXRST_KEEP | B_AX_PCIE_RXRST_KEEP);

    r89_w32_set(R_AX_PCIE_DMA_STOP1, B_AX_STOP_WPDMA);
    r89_pci_ctrl_dma_all(0);

    (void)r89_poll32(R_AX_PCIE_DMA_BUSY1,
                     DMA_BUSY1_CHECK | B_AX_RXQ_BUSY | B_AX_RPQ_BUSY,
                     0UL, 2000UL);
    (void)r89_poll32(R_AX_PCIE_DMA_BUSY2, B_AX_CH10_11_BUSY, 0UL, 2000UL);

    r89_pci_clr_idx_all();

    if (g89_cv == R89_CHIP_CBV)
        r89_w32_set(R_AX_PCIE_INIT_CFG1, B_AX_TX_TRUNC_MODE | B_AX_RX_TRUNC_MODE);
    r89_w32_clr(R_AX_PCIE_INIT_CFG1, B_AX_RXBD_MODE);
    r89_w32_mask(R_AX_PCIE_INIT_CFG1, B_AX_PCIE_MAX_TXDMA_M, 5UL);
    r89_w32_mask(R_AX_PCIE_INIT_CFG1, B_AX_PCIE_MAX_RXDMA_M, 1UL);
    r89_w32_set(R_AX_PCIE_INIT_CFG1, B_AX_LATENCY_CONTROL);
    r89_w32_mask(R_AX_PCIE_EXP_CTRL, B_AX_MAX_TAG_NUM_MASK, 7UL);
    r89_w32_mask(R_AX_PCIE_INIT_CFG2, B_AX_WD_ITVL_IDLE, 1UL);
    r89_w32_mask(R_AX_PCIE_INIT_CFG2, B_AX_WD_ITVL_ACT, 1UL);
    r89_w32_set(R_AX_TX_ADDR_INFO_MODE, B_AX_HOST_ADDR_8B_SEL);
    r89_w32_clr(R_AX_PKTIN_SETTING, B_AX_WD_ADDR_INFO_LEN);

    r89_pci_reset_trx_rings();

    r89_w32_set(R_AX_PCIE_INIT_CFG1, B_AX_RST_BDRAM);
    if (r89_poll32(R_AX_PCIE_INIT_CFG1, B_AX_RST_BDRAM, 0UL, 2000UL) != 0)
        return -2;

    r89_pci_ctrl_txdma_ch(0);
    r89_w32_clr(R_AX_PCIE_DMA_STOP1, B_AX_STOP_CH12);
    r89_pci_ctrl_dma_all(1);
    return 0;
}

int r89_pci_mac_post_init(void)
{
    r89_w32_set(R_AX_LTR_CTRL_0, B_AX_APP_LTR_ACT);
    r89_w32_set(R_AX_TX_ADDR_INFO_MODE, B_AX_HOST_ADDR_8B_SEL);
    r89_w32_clr(R_AX_PKTIN_SETTING, B_AX_WD_ADDR_INFO_LEN);
    r89_pci_ctrl_txdma_ch(1);
    r89_w32_clr(R_AX_PCIE_DMA_STOP1, B_AX_STOP_WPDMA | B_AX_STOP_PCIEIO);
    return 0;
}

void r89_pci_deinit(void)
{
    r89_pci_disable_intr();
    r89_w32_set(R_AX_LTR_CTRL_0, B_AX_APP_LTR_IDLE);
    r89_pci_ctrl_dma_all(0);
    r89_pci_clr_idx_all();
}

void r89_pci_enable_intr(void)
{
    r89_w32(R_AX_HISR0, 0xFFFFFFFFUL);
    r89_w32(R_AX_PCIE_HISR00, 0xFFFFFFFFUL);
    r89_w32(R_AX_PCIE_HISR10, 0xFFFFFFFFUL);
    g89_irq_masked = 0;
    g89_irq_en = 1;
    r89_w32(R_AX_HIMR0, 0UL);
    r89_w32(R_AX_PCIE_HIMR10, 0UL);
    r89_w32(R_AX_PCIE_HIMR00, g89_himr00);
}

void r89_pci_disable_intr(void)
{
    g89_irq_en = 0;
    g89_irq_masked = 1;
    r89_w32(R_AX_HIMR0, 0UL);
    r89_w32(R_AX_PCIE_HIMR00, 0UL);
    r89_w32(R_AX_PCIE_HIMR10, 0UL);
}

/* ---- CH12 FWCMD / FWDL submission ---- */

void r89_reclaim_fwcmd(void)
{
    r89_tx_ring_t *r = &g89_tx[R89_TXCH_CH12];
    ULONG idx = r89_r32(g89_txch_hw[R89_TXCH_CH12].idx_reg);
    USHORT hw_rp;

    if (idx == 0xFFFFFFFFUL)
        return;
    hw_rp = (USHORT)((idx >> 16) & 0x0FFFU);
    if (hw_rp >= r->len)
        return;
    while (r->rp != hw_rp) {
        r->busy[r->rp] = 0;
        r->rp = (USHORT)((r->rp + 1U) % r->len);
    }
}

int r89_tx_fwcmd(const UCHAR *buf, USHORT len, int is_fwdl)
{
    r89_tx_ring_t *r = &g89_tx[R89_TXCH_CH12];
    UCHAR *dst;
    UCHAR *txbd;
    ULONG d0, d2;
    USHORT total = (USHORT)(24U + len);
    USHORT next_wp;
    ULONG wait;

    if (total > R89_TX_FW_BUFSZ)
        return -1;

    for (wait = 0; wait < 20000UL; wait++) {
        r89_reclaim_fwcmd();
        next_wp = (USHORT)((r->wp + 1U) % r->len);
        if (next_wp != r->rp)
            break;
        dd_udelay(5);
    }
    if (next_wp == r->rp)
        return -2;

    dst = DPTR(r->buf[r->wp]);
    fmemset(dst, 0, 24);
    d0 = ((ULONG)R89_TXCH_CH12 << 16) | (is_fwdl ? (1UL << 20) : 0UL);
    d2 = (ULONG)len & 0x3FFFUL;
    r89_put32_p(dst + 0, d0);
    r89_put32_p(dst + 8, d2);
    fmemcpy(dst + 24, (UCHAR *)buf, len);

    txbd = DPTR(r->bd) + (ULONG)r->wp * 8UL;
    r89_put16_p(txbd + 0, total);
    r89_put16_p(txbd + 2, 0x4000U);
    r89_put32_p(txbd + 4, r->buf[r->wp].phys);

    r->busy[r->wp] = 1;
    r->wp = next_wp;
    r89_w16(g89_txch_hw[R89_TXCH_CH12].idx_reg, r->wp);

    if (is_fwdl) {
        for (wait = 0; wait < 5000UL; wait++) {
            r89_reclaim_fwcmd();
            if (r->rp == r->wp)
                break;
            dd_udelay(2);
        }
    }
    return 0;
}

/* ---- Data & Management TX (ACH0 / CH8) ---- */

static void r89_reclaim_txbd(int ch)
{
    r89_tx_ring_t *r = &g89_tx[ch];
    ULONG idx = r89_r32(g89_txch_hw[ch].idx_reg);
    USHORT hw_rp;

    if (idx == 0xFFFFFFFFUL)
        return;
    hw_rp = (USHORT)((idx >> 16) & 0x0FFFU);
    if (hw_rp < r->len)
        r->rp = hw_rp;
}

void r89_reclaim_rpq(void)
{
    ULONG idx;
    USHORT hw_rp, fl;
    USHORT processed = 0;

    fl = rt_irq_save();
    if (rt_lock_try(&g89_rpq_lock, (USHORT)(rt_cpu_id() + 1))) {
        rt_irq_restore(fl);
        return;
    }

    idx = r89_r32(R_AX_RPQ_RXBD_IDX);
    hw_rp = (USHORT)((idx >> 16) & 0x0FFFU);
    if (idx == 0xFFFFFFFFUL || hw_rp >= g89_rpq.len) {
        rt_lock_release(&g89_rpq_lock);
        rt_irq_restore(fl);
        return;
    }

    while (g89_rpq.wp != hw_rp && processed < g89_rpq.len) {
        UCHAR *buf = DPTR(g89_rpq.buf[g89_rpq.wp]);
        ULONG info = r89_get32_p(buf);
        USHORT wsz = (USHORT)(info & 0x3FFFUL);
        if (wsz >= 24U && wsz <= g89_rpq.bufsz) {
            ULONG rxd0 = r89_get32_p(buf + 4);
            USHORT pkt_sz = (USHORT)(rxd0 & 0x3FFFUL);
            USHORT shift  = (USHORT)(((rxd0 >> 14) & 3UL) << 1);
            USHORT drv_sz = (USHORT)(((rxd0 >> 28) & 7UL) << 3);
            USHORT rxd_len = (rxd0 & 0x80000000UL) ? 32U : 16U;
            USHORT off = (USHORT)(4U + rxd_len + shift + drv_sz);
            USHORT end = (USHORT)(off + pkt_sz);
            if (end > wsz)
                end = wsz;
            while (off + 4U <= end) {
                ULONG rpp = r89_get32_p(buf + off);
                USHORT seq = (USHORT)((rpp >> 16) & 0x7FFFUL);
                UCHAR  qsel = (UCHAR)((rpp >> 8) & 0x1FUL);
                int ch = (qsel == R89_QSEL_B0_MGMT) ? R89_TXCH_CH8 : R89_TXCH_ACH0;
                if (seq < g89_tx[ch].len)
                    g89_tx[ch].busy[seq] = 0;
                g89_tx_rpq++;
                off = (USHORT)(off + 4U);
            }
        }
        r89_put32_p(buf, 0UL);
        r89_fill_rxbd(DPTR(g89_rpq.bd) + (ULONG)g89_rpq.wp * 8UL,
                      g89_rpq.bufsz, g89_rpq.buf[g89_rpq.wp].phys);
        g89_rpq.wp = (USHORT)((g89_rpq.wp + 1U) % g89_rpq.len);
        processed++;
    }
    if (processed)
        r89_w16(R_AX_RPQ_RXBD_IDX, g89_rpq.wp);

    rt_lock_release(&g89_rpq_lock);
    rt_irq_restore(fl);
}

/* Room on the data channel: the write pointer has not caught up with the hardware's read pointer. Advisory. */
int r89_tx_room(void)
{
    r89_tx_ring_t *r = &g89_tx[R89_TXCH_ACH0];

    if (!r->len)
        return 1;
    r89_reclaim_txbd((int)R89_TXCH_ACH0);
    return (((r->wp + 1U) % r->len) != r->rp) ? 1 : 0;
}

int r89_tx_submit(UCHAR ch_dma, UCHAR qsel, USHORT rate, UCHAR bw,
                  int use_rate, int is_bmc, int sec_type, UCHAR sec_cam_idx,
                  const UCHAR *hdr, USHORT hlen, const UCHAR *iv8,
                  const UCHAR *body, USHORT blen)
{
    r89_tx_ring_t *r;
    UCHAR *wd, *txbd, *fbuf;
    USHORT slot, next_wp, frame_len;
    ULONG b0, b2, b3;
    ULONG i0, i1, i2, i4;
    int is_mgmt = (ch_dma == R89_TXCH_CH8);

    if (ch_dma != R89_TXCH_ACH0 && ch_dma != R89_TXCH_CH8)
        return -1;
    frame_len = (USHORT)(hlen + (iv8 ? 8U : 0U) + blen);
    if (frame_len == 0 || frame_len > R89_TX_DATA_BUFSZ)
        return -2;

    r89_reclaim_rpq();
    r89_reclaim_txbd((int)ch_dma);

    r = &g89_tx[ch_dma];
    next_wp = (USHORT)((r->wp + 1U) % r->len);
    if (next_wp == r->rp) {
        g89_tx_err++;
        return -2; /* busy */
    }

    slot = r->wp;
    fbuf = DPTR(r->buf[slot]);
    if (hlen)
        fmemcpy(fbuf, (UCHAR *)hdr, hlen);
    if (iv8)
        fmemcpy(fbuf + hlen, (UCHAR *)iv8, 8);
    if (blen)
        fmemcpy(fbuf + hlen + (iv8 ? 8U : 0U), (UCHAR *)body, blen);

    wd = DPTR(r->wd[slot]);
    fmemset(wd, 0, R89_TXWD_PAGE_SZ);

    b0 = (1UL << 22)
       | ((ULONG)ch_dma << 16)
       | ((ULONG)((hlen >> 1) & 0x1FU) << 11)
       | (1UL << 7)
       | (is_mgmt ? ((1UL << 2) | 1UL) : 0UL);
    b2 = ((ULONG)qsel << 17) | ((ULONG)frame_len & 0x3FFFUL);
    b3 = 0UL;
    if (!is_mgmt && hlen >= 24U) {
        USHORT seq = (USHORT)((((USHORT)hdr[22] | ((USHORT)hdr[23] << 8)) >> 4) & 0x0FFFU);
        b3 = (ULONG)seq;
    }

    i0 = (use_rate ? (1UL << 30) : 0UL)
       | ((ULONG)(bw & 3U) << 28)
       | ((ULONG)(rate & 0x1FFU) << 16)
       | (is_mgmt ? (1UL << 10) : 0UL);
    i1 = ((ULONG)(g89_cur_ch > 14 ? R89_RATE_OFDM6 : R89_RATE_CCK1) << 16);
    i2 = 0UL;
    if (sec_type != R89_SEC_NONE) {
        i2 = ((ULONG)(sec_type & 0x0FU) << 9)
           | (1UL << 8)
           | ((ULONG)sec_cam_idx);
    }
    i4 = (1UL << 31) | (!is_bmc ? (1UL << 27) : 0UL);

    r89_put32_p(wd + 0,  b0);
    r89_put32_p(wd + 8,  b2);
    r89_put32_p(wd + 12, b3);
    r89_put32_p(wd + 24, i0);
    r89_put32_p(wd + 28, i1);
    r89_put32_p(wd + 32, i2);
    r89_put32_p(wd + 40, i4);

    r89_put16_p(wd + 48, (USHORT)(slot | 0x8000U));
    r89_put16_p(wd + 56, frame_len);
    r89_put16_p(wd + 58, 0x8001U);
    r89_put32_p(wd + 60, r->buf[slot].phys);

    txbd = DPTR(r->bd) + (ULONG)slot * 8UL;
    r89_put16_p(txbd + 0, R89_TXWD_PAGE_SZ);
    r89_put16_p(txbd + 2, 0x4000U);
    r89_put32_p(txbd + 4, r->wd[slot].phys);

    r->busy[slot] = 1;
    r->wp = next_wp;
    r89_w16(g89_txch_hw[ch_dma].idx_reg, r->wp);
    g89_tx_ok++;
    return 0;
}

/* ---- RXQ drain ---- */

static void r89_parse_ppdu(const UCHAR *payload, USHORT plen, int mac_info_vld)
{
    USHORT off = 0;
    if (mac_info_vld) {
        ULONG mw0, mw1;
        USHORT usr_num, plcp_len, mac_len;
        if (plen < 8U)
            return;
        mw0 = r89_get32_p(payload);
        mw1 = r89_get32_p(payload + 4);
        usr_num = (USHORT)(mw0 & 0x0FUL);
        plcp_len = (USHORT)((mw1 >> 16) & 0xFFUL);
        mac_len = (USHORT)(8U + usr_num * 4U + ((plcp_len + 7U) & ~7U));
        mac_len = (USHORT)((mac_len + 7U) & ~7U);
        if (mac_len >= plen)
            return;
        off = mac_len;
    }
    if (off + 8U <= plen) {
        ULONG pw0 = r89_get32_p(payload + off);
        if (pw0 & 0x80UL) {
            UCHAR rssi_avg = (UCHAR)((pw0 >> 24) & 0xFFUL);
            int dbm = (int)(rssi_avg >> 1) - 110;
            if (dbm > -110 && dbm < 0)
                g89_last_rssi = dbm;
        }
    }
}

void r89_rx_drain(int budget)
{
    ULONG idx = r89_r32(R_AX_RXQ_RXBD_IDX);
    USHORT hw_rp = (USHORT)((idx >> 16) & 0x0FFFU);
    int done = 0;

    if (idx == 0xFFFFFFFFUL || hw_rp >= g89_rxq.len)
        return;

    while (g89_rxq.wp != hw_rp && done < budget) {
        UCHAR *buf = DPTR(g89_rxq.buf[g89_rxq.wp]);
        ULONG bd_info = r89_get32_p(buf);
        USHORT wsz = (USHORT)(bd_info & 0x3FFFUL);
        int fs = (bd_info & 0x8000UL) ? 1 : 0;
        int ls = (bd_info & 0x4000UL) ? 1 : 0;

        if (fs && ls && wsz >= 20U && wsz <= g89_rxq.bufsz) {
            ULONG d0 = r89_get32_p(buf + 4);
            ULONG d2 = r89_get32_p(buf + 12);
            ULONG d3 = r89_get32_p(buf + 16);
            USHORT pkt_sz = (USHORT)(d0 & 0x3FFFUL);
            USHORT shift  = (USHORT)(((d0 >> 14) & 3UL) << 1);
            UCHAR  ptype  = (UCHAR)((d0 >> 24) & 0x0FUL);
            USHORT drv_sz = (USHORT)(((d0 >> 28) & 7UL) << 3);
            USHORT rxd_len = (d0 & 0x80000000UL) ? 32U : 16U;
            USHORT off = (USHORT)(4U + rxd_len + shift + drv_sz);

            if (off + pkt_sz <= wsz) {
                if (ptype == R89_RX_TYPE_WIFI) {
                    if (d3 & 0x00000600UL) { /* CRC32_ERR | ICV_ERR */
                        g89_rx_crc++;
                    } else if (pkt_sz >= 14U) {
                        UCHAR *f = buf + off;
                        USHORT flen = pkt_sz;
                        USHORT rxf = 0;
                        if ((d3 & 0x00000004UL) && (f[1] & 0x40U))
                            rxf |= RXF_DECRYPTED;
                        if (flen > 18U)
                            flen = (USHORT)(flen - 4U);
                        g89_rx_ok++;
                        sta_rx_frame(f, flen, g89_cur_ch, (short)g89_last_rssi, rxf, d2);
                    }
                } else if (ptype == R89_RX_TYPE_PPDU_STAT) {
                    g89_rx_ppdu++;
                    r89_parse_ppdu(buf + off, pkt_sz, (d0 & 0x00800000UL) ? 1 : 0);
                } else if (ptype == R89_RX_TYPE_C2H) {
                    g89_rx_c2h++;
                }
            }
        }

        r89_put32_p(buf, 0UL);
        r89_fill_rxbd(DPTR(g89_rxq.bd) + (ULONG)g89_rxq.wp * 8UL,
                      g89_rxq.bufsz, g89_rxq.buf[g89_rxq.wp].phys);
        g89_rxq.wp = (USHORT)((g89_rxq.wp + 1U) % g89_rxq.len);
        done++;
    }

    if (done)
        r89_w16(R_AX_RXQ_RXBD_IDX, g89_rxq.wp);
}

/* ---- OS/2 interrupt & service hooks ---- */

USHORT r89_hw_irq(void)
{
    ULONG isr0;

    if (!g89_trx_on || !g89_irq_en || g89_irq_masked)
        return 0;

    isr0 = r89_r32(R_AX_PCIE_HISR00);
    if (isr0 == 0xFFFFFFFFUL || !(isr0 & g89_himr00))
        return 0;

    g89_irq_masked = 1;
    r89_w32(R_AX_PCIE_HIMR00, 0UL);
    g89_irq_cnt++;
    return 1;
}

void r89_hw_service(void)
{
    USHORT id = (USHORT)(rt_cpu_id() + 1);

    if (!g89_trx_on)
        return;

    if (rt_lock_try(&g89_svc_lock, id)) {
        g89_svc_again = 1;
        return;
    }

    do {
        ULONG isr0;

        g89_svc_again = 0;
        g89_svc_runs++;

        isr0 = r89_r32(R_AX_PCIE_HISR00);
        if (isr0 == 0xFFFFFFFFUL)
            break;
        if (isr0) {
            r89_w32(R_AX_PCIE_HISR00, isr0);
            g89_hisr_last = isr0;
        }

        r89_reclaim_rpq();
        r89_reclaim_fwcmd();
        r89_rx_drain(32);
        r89_link_tick();
        sta_rx_tick();
    } while (g89_svc_again);

    rt_lock_release(&g89_svc_lock);
}

void r89_hw_hook(void)
{
    r89_hw_service();
    if (g89_irq_masked && g89_trx_on && g89_irq_en) {
        g89_irq_masked = 0;
        r89_w32(R_AX_PCIE_HIMR00, g89_himr00);
    }
}

int r89_hw_wait(USHORT *flag, USHORT ms)
{
    ULONG t0 = dd_ms();
    while (!*flag) {
        r89_hw_service();
        if (*flag)
            return 0;
        if ((long)(dd_ms() - t0) >= (long)ms)
            return -1;
        dd_msleep(2);
    }
    return 0;
}
