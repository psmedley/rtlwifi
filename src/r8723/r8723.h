/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8723.h - Realtek RTL8723AE (PCI 10EC:8723) back end: registers, descriptors, and internal interfaces.
 *
 * Derived from Linux rtlwifi (drivers/net/wireless/realtek/rtlwifi/rtl8723ae/: hw.c, phy.c, rf.c, trx.c,
 * trx.h, reg.h, def.h, pwrseq.h, table.c; rtl8723com/: fw_common.c, phy_common.c; Copyright(c) 2009-2012
 * Realtek Corporation, GPL-2.0) and structured identically to src/rtw/.
 */
#ifndef R8723_H
#define R8723_H

/* ---- MAC / PCIe registers (rtl8723ae/reg.h, hw.c) ------------------------------------------------- */
#define R23_SYS_FUNC_EN      0x0002
#define R23_APS_FSMCO        0x0004
#define R23_SYS_CLKR         0x0008
#define R23_9346CR           0x000A
#define R23_RSV_CTRL         0x001C
#define R23_RF_CTRL          0x001F
#define R23_AFE_XTAL_CTRL    0x0024
#define R23_AFE_PLL_CTRL     0x0028
#define R23_EFUSE_CTRL       0x0030
#define R23_EFUSE_TEST       0x0034
#define R23_GPIO_MUXCFG      0x0040
#define R23_LEDCFG0          0x004C
#define R23_LEDCFG2          0x004E
#define R23_MULTI_FUNC_CTRL  0x0068
#define R23_MCUFWDL          0x0080
#define R23_EFUSE_ACCESS     0x00CF
#define R23_SYS_CFG          0x00F0
#define R23_CR               0x0100
#define R23_MSR              0x0102
#define R23_PBP              0x0104
#define R23_TRXDMA_CTRL      0x010C
#define R23_TRXFF_BNDY       0x0114
#define R23_MCUTST_1         0x01C0
#define R23_HMETFR           0x01CC
#define R23_LLT_INIT         0x01E0
#define R23_RQPN             0x0200
#define R23_TDECTRL          0x0208
#define R23_RQPN_NPQ         0x0214
#define R23_PCIE_CTRL_REG    0x0300          /* TX doorbell (word), +1 DMA stop, +2 bit4, +3 = 0x74     */
#define R23_INT_MIG          0x0304
#define R23_BCNQ_DESA        0x0308
#define R23_HQ_DESA          0x0310
#define R23_MGQ_DESA         0x0318
#define R23_VOQ_DESA         0x0320
#define R23_VIQ_DESA         0x0328
#define R23_BEQ_DESA         0x0330
#define R23_BKQ_DESA         0x0338
#define R23_RX_DESA          0x0340
#define R23_HISR             0x03A0          /* PCIe HISR / HISRE / HIMR / HIMRE (hw.c 1235, 1318)      */
#define R23_HISRE            0x03A4
#define R23_HIMR             0x03A8
#define R23_HIMRE            0x03AC
#define R23_FWHW_TXQ_CTRL    0x0420
#define R23_HWSEQ_CTRL       0x0423
#define R23_BCNQ_BDNY        0x0424
#define R23_MGQ_BDNY         0x0425
#define R23_RL               0x042A
#define R23_DARFRC           0x0430
#define R23_RARFRC           0x0438
#define R23_RRSR             0x0440
#define R23_ARFR0            0x0444
#define R23_AGGLEN_LMT       0x0458
#define R23_AMPDU_MIN_SPACE  0x045C
#define R23_FAST_EDCA_CTRL   0x0460
#define R23_INIRTS_RATE_SEL  0x0480
#define R23_BAR_MODE_CTRL    0x04CC
#define R23_EDCA_VO_PARAM    0x0500
#define R23_EDCA_VI_PARAM    0x0504
#define R23_EDCA_BE_PARAM    0x0508
#define R23_EDCA_BK_PARAM    0x050C
#define R23_BCNTCFG          0x0510
#define R23_PIFS             0x0512
#define R23_SIFS_CTX         0x0514
#define R23_SIFS_TRX         0x0516
#define R23_SLOT             0x051B
#define R23_TXPAUSE          0x0522
#define R23_TBTT_PROHIBIT    0x0540
#define R23_NAV_PROT_LEN     0x0546
#define R23_BCN_CTRL         0x0550
#define R23_BCN_INTERVAL     0x0554
#define R23_ATIMWND          0x055A
#define R23_BCN_MAX_ERR      0x055D
#define R23_AGGR_BREAK_TIME  0x051A
#define R23_APSD_CTRL        0x0600
#define R23_BWOPMODE         0x0603
#define R23_TCR              0x0604
#define R23_RCR              0x0608
#define R23_RX_DRVINFO_SZ    0x060F
#define R23_MACID            0x0610
#define R23_BSSID            0x0618
#define R23_MAR              0x0620
#define R23_SPEC_SIFS        0x0428
#define R23_MAC_SPEC_SIFS    0x063A
#define R23_ACKTO            0x0640
#define R23_CAMCMD           0x0670
#define R23_CAMWRITE         0x0674
#define R23_SECCFG           0x0680
#define R23_RXFLTMAP0        0x06A0
#define R23_RXFLTMAP1        0x06A2
#define R23_RXFLTMAP2        0x06A4
#define R23_BCN_PSR_RPT      0x06A8

/* RCR: APP_MIC | APP_ICV | APP_PHYST_RXFF | HTC_LOC_CTRL | AMF | ACF | ADF | AB | AM | APM
 * (+ AAP scan / CBSSID linked). APP_MIC | APP_ICV keeps the 8-byte CCMP MIC in the RX buffer so
 * wlan/sta.c does not truncate the payload when stripping it; without APP_FCS (sta.c expects no FCS). */
#define R23_RCR_SCAN         0x7000780FUL
#define R23_RCR_LINKED       0x700078CEUL

/* PCIe interrupt bits (REG_HIMR = 0x3A8, REG_HIMRE = 0x3AC) */
#define R23_IMR_ROK          0x00000001UL
#define R23_IMR_RDU          0x00000002UL
#define R23_IMR_VODOK        0x00000004UL
#define R23_IMR_VIDOK        0x00000008UL
#define R23_IMR_BEDOK        0x00000010UL
#define R23_IMR_BKDOK        0x00000020UL
#define R23_IMR_MGNTDOK      0x00000040UL
#define R23_IMR_HIGHDOK      0x00000080UL
#define R23_IMR_C2HCMD       0x00000400UL
#define R23_IMR_HISRE_IND    0x00000800UL
#define R23_IMRE_RXFOVW      0x00000100UL
#define R23_IMRE_TXFOVW      0x00000200UL

/* ---- DMA descriptors (rtl8723ae/trx.h) ------------------------------------------------------------ */
/* TX: 64-byte ring entry (16 dwords); header length = 32 bytes (USB_HWDESC_HEADER_LEN = 32);
 *     dw7 = tx_buffer_size, dw8 = tx_buffer_address, dw10 = next_desc_address.
 * RX: 32-byte ring entry (8 dwords); dw0 = OWN | EOR | bufsize, dw6 = buffer_address. */
#define R23_TXD_SIZE         64
#define R23_TXD_HDR          32
#define R23_RXD_SIZE         32
#define R23_DESC_OWN         0x80000000UL
#define R23_DESC_EOR         0x40000000UL

#define R23_QSLT_BE          0x00
#define R23_QSLT_MGNT        0x12
#define R23_TXQ_BIT_BE       0x0002
#define R23_TXQ_BIT_MGNT     0x0040

#define R23_RATE_1M          0x00
#define R23_RATE_6M          0x04

/* ---- r8723_io.c ----------------------------------------------------------------------------------- */
#define r23_r8(a)            mmio_rd8((ULONG)(USHORT)(a))
#define r23_r16(a)           mmio_rd16((ULONG)(USHORT)(a))
#define r23_r32(a)           mmio_rd((ULONG)(USHORT)(a))
#define r23_w8(a, v)         mmio_wr8((ULONG)(USHORT)(a), (UCHAR)(v))
#define r23_w16(a, v)        mmio_wr16((ULONG)(USHORT)(a), (USHORT)(v))
#define r23_w32(a, v)        mmio_wr((ULONG)(USHORT)(a), (ULONG)(v))

void   r8723_mdelay(USHORT ms);
void   r8723_bb_set(USHORT reg, ULONG mask, ULONG data);
ULONG  r8723_bb_get(USHORT reg, ULONG mask);
void   r8723_rf_write(UCHAR reg, ULONG data);
ULONG  r8723_rf_read(UCHAR reg);

/* ---- r8723_hal.c ---------------------------------------------------------------------------------- */
extern USHORT g8723_step, g8723_pwr_fail, g8723_llt_fail, g8723_fw_tries, g8723_fw_chksum, g8723_fw_ready;
extern USHORT g8723_fw_ver, g8723_fw_sub;
extern ULONG  g8723_mcufwdl;
extern UCHAR  g8723_bcut;                    /* 1 = B-cut silicon (rtl8723fw_B.bin), 0 = A-cut          */

/* ---- r8723_phy.c ---------------------------------------------------------------------------------- */
extern UCHAR  g8723_ef[256];
extern UCHAR  g8723_ef_ok, g8723_thermal, g8723_regd, g8723_ant, g8723_igi, g8723_dig_auto;
extern USHORT g8723_ef_used, g8723_channel;
extern UCHAR  g8723_cck_hipwr;
extern USHORT g8723_iqk_ok;
int    r8723_efuse_load(void);
void   r8723_mac_tables(void);
void   r8723_bb_init(void);
void   r8723_rf_init(void);
void   r8723_set_channel(UCHAR ch);
void   r8723_set_txpower(UCHAR ch);
void   r8723_set_ant(UCHAR main_ant);
void   r8723_iqk(void);
void   r8723_lck(void);
void   r8723_dig_set(UCHAR v);
void   r8723_dig_tick(void);

/* ---- r8723_trx.c ---------------------------------------------------------------------------------- */
int    r8723_trx_alloc(void);
void   r8723_trx_init(void);
void   r8723_trx_desa(void);
void   r8723_irq_enable(void);
void   r8723_irq_disable(void);
int    r8723_tx_room(void);
int    r8723_tx_frame(UCHAR qsel, UCHAR FAR *h, USHORT hl, UCHAR FAR *iv, UCHAR FAR *b, USHORT bl,
                      UCHAR rate, USHORT flags);
#define R23_TXF_BCAST        0x0001
#define R23_TXF_SEC          0x0002
extern USHORT g8723_trx_on;
extern USHORT g8723_rx_frames, g8723_rx_crc, g8723_rx_rdu, g8723_rx_big, g8723_rx_fovw;
extern USHORT g8723_tx_ok[2], g8723_tx_full[2], g8723_tx_fovw;
extern USHORT g8723_svc_runs, g8723_isr_last;
extern ULONG  g8723_hisr_last;
extern UCHAR  g8723_rx_rate;
USHORT r8723_trx_state(USHORT what);

/* ---- r8723_sta.c ---------------------------------------------------------------------------------- */
extern UCHAR  g8723_curch, g8723_ctlrate, g8723_txrate, g8723_txrate_auto;
extern USHORT g8723_keys_p, g8723_keys_g, g8723_keys_dup, g8723_scan_n;
void   r8723_sta_reset(void);
void   r8723_keys_reset(UCHAR secure);
void   r8723_link_tick(void);

/* ---- hw_ops_t implementations (exported via g_r8723_ops in r8723_hal.c) --------------------------- */
USHORT r8723_hw_irq(void);
void   r8723_hw_service(void);
void   r8723_hw_hook(void);
int    r8723_hw_wait(USHORT *flag, USHORT ms);
int    r8723_hw_scan(void);
int    r8723_hw_chan_ht40(UCHAR ch);
int    r8723_hw_chan_vht80(UCHAR ch);
int    r8723_hw_join_prepare(struct net_s *n);
int    r8723_hw_join_complete(void);
void   r8723_hw_leave(void);
int    r8723_hw_mgmt_tx(UCHAR FAR *f, USHORT len);
int    r8723_hw_data_tx(UCHAR FAR *hdr, USHORT hlen, UCHAR FAR *body, USHORT blen, USHORT flags);
int    r8723_hw_key_set(UCHAR FAR *key, USHORT klen, USHORT pairwise, UCHAR idx);
int    r8723_hw_key_clear(USHORT pairwise, UCHAR idx);

/* ---- r8723_tbl.c ---------------------------------------------------------------------------------- */
typedef struct { USHORT a; UCHAR v; } r8723_mac_t;
typedef struct { USHORT a; ULONG v; } r8723_bb_t;
typedef struct { UCHAR  a; ULONG v; } r8723_rf_t;
extern const r8723_mac_t g8723_mac_tbl[];
extern const USHORT      g8723_mac_n;
extern const r8723_bb_t  g8723_bb_tbl[];
extern const USHORT      g8723_bb_n;
extern const r8723_bb_t  g8723_agc_tbl[];
extern const USHORT      g8723_agc_n;
extern const r8723_rf_t  g8723_rf_tbl[];
extern const USHORT      g8723_rf_n;

#endif
