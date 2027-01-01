/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8192s.h - Internal interface of the Realtek RTL8191SE / RTL8192SE (10EC:8171/8172/8173/8174/8192)
 * PCIe 802.11n back end.
 *
 * Register offsets, bitfields, descriptor layouts, and firmware protocol follow Linux rtlwifi
 * drivers/net/wireless/realtek/rtlwifi/rtl8192se/{reg.h,def.h,fw.h,hw.c,phy.c,rf.c,trx.c,sw.c}
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#ifndef R8192S_H
#define R8192S_H

/* ---- MMIO accessors (BAR1 = 16 KB; no write-readback per rtl8192se/sw.c) --------------------------- */
#define r92s_r8(o)            mmio_rd8((ULONG)(o))
#define r92s_w8(o, v)         mmio_wr8((ULONG)(o), (UCHAR)(v))
#define r92s_r16(o)           mmio_rd16((ULONG)(o))
#define r92s_w16(o, v)        mmio_wr16((ULONG)(o), (USHORT)(v))
#define r92s_r32(o)           mmio_rd((ULONG)(o))
#define r92s_w32(o, v)        mmio_wr((ULONG)(o), (ULONG)(v))

/* ---- System & MAC registers (rtl8192se/reg.h) ----------------------------------------------------- */
#define R92S_SYS_ISO_CTRL     0x0000
#define R92S_SYS_FUNC_EN      0x0002
#define R92S_PMC_FSM          0x0004
#define R92S_SYS_CLKR         0x0008
#define R92S_EPROM_CMD        0x000A
#define R92S_AFE_MISC         0x0010
#define R92S_SPS1_CTRL        0x0018
#define R92S_RF_CTRL          0x001F
#define R92S_LDOA15_CTRL      0x0020
#define R92S_LDOV12D_CTRL     0x0021
#define R92S_AFE_XTAL_CTRL    0x0026
#define R92S_AFE_PLL_CTRL     0x0028
#define R92S_EFUSE_CTRL       0x0030
#define R92S_EFUSE_TEST       0x0034
#define R92S_DBG_PORT         0x003A

/* Command / TRX control */
#define R92S_CMDR             0x0040
#define R92S_TXPAUSE          0x0042
#define R92S_LBKMD_SEL        0x0043
#define R92S_TCR              0x0044
#define R92S_RCR              0x0048
#define R92S_MSR              0x004C
#define R92S_SYSF_CFG         0x004D
#define R92S_RX_PKT_LIMIT     0x004E

/* MACID / BSSID / Multicast */
#define R92S_MACIDR0          0x0050
#define R92S_BSSIDR           0x0058
#define R92S_MAR              0x0060

/* Timing */
#define R92S_SLOT_TIME        0x0089
#define R92S_SIFS_CCK         0x008C
#define R92S_SIFS_OFDM        0x008E
#define R92S_ACK_TIMEOUT      0x0091
#define R92S_BCN_INTERVAL     0x0094
#define R92S_ATIMWND          0x0096
#define R92S_BCN_ERR_THRESH   0x009C
#define R92S_MLT              0x009D

/* FIFO / RXDMA */
#define R92S_RQPN             0x00A0
#define R92S_PBP              0x00B5
#define R92S_RXDRVINFO_SZ     0x00B6
#define R92S_RXDMA            0x00BD
#define R92S_FW_RSVD_PG_CTRL  0x00D8
#define R92S_TXDESC_MSK       0x00DC
#define R92S_RXFILTERMAP      0x0116

/* Adaptive / Rate / EDCA / WMAC */
#define R92S_INIMCS_SEL       0x0160
#define R92S_INIRTSMCS_SEL    0x0180
#define R92S_RRSR             0x0181
#define R92S_ARFR0            0x0184
#define R92S_AGGLEN_LMT_H     0x01A7
#define R92S_AGGLEN_LMT_L     0x01A8
#define R92S_DARFRC           0x01B0
#define R92S_RARFRC           0x01B8
#define R92S_EDCAPARA_VO      0x01D0
#define R92S_EDCAPARA_VI      0x01D4
#define R92S_EDCAPARA_BE      0x01D8
#define R92S_EDCAPARA_BK      0x01DC
#define R92S_RETRY_LIMIT      0x01F4
#define R92S_SG_RATE          0x01F6

#define R92S_BW_OPMODE        0x0203
#define R92S_NAV_PROT_LEN     0x0234
#define R92S_CFEND_TH         0x0236
#define R92S_AMPDU_MIN_SPACE  0x0237
#define R92S_TXOP_STALL_CTRL  0x0238

/* Security CAM */
#define R92S_RWCAM            0x0240
#define R92S_WCAMI            0x0244
#define R92S_RCAMO            0x0248
#define R92S_SECR             0x0250

/* FW CMD / GPIO / EFUSE clock / Interrupts */
#define R92S_WFM5             0x02C0
#define R92S_FW_RPT_REG       0x02C4
#define R92S_GPIO_IN          0x02EC
#define R92S_GPIO_IO_SEL      0x02EE
#define R92S_MAC_PINMUX_CFG   0x02F1
#define R92S_EFUSE_CLK        0x02F8
#define R92S_INTA_MASK        0x0300
#define R92S_ISR              0x0308
#define R92S_LBUS_MON_ADDR    0x0364
#define R92S_LBUS_ADDR_MASK   0x0368

/* PCIe DMA registers */
#define R92S_TP_POLL          0x0500
#define R92S_PCIF             0x0503
#define R92S_THPDA            0x0514
#define R92S_TMDA             0x0518
#define R92S_TCDA             0x051C
#define R92S_HDA              0x0520
#define R92S_TVODA            0x0524
#define R92S_TVIDA            0x0528
#define R92S_TBEDA            0x052C
#define R92S_TBKDA            0x0530
#define R92S_TBDA             0x0534
#define R92S_RCDA             0x0538
#define R92S_RDQDA            0x053C
#define R92S_DBI_WDATA        0x0540
#define R92S_DBI_RDATA        0x0544
#define R92S_DBI_CTRL         0x0548
#define R92S_MDIO_DATA        0x0550
#define R92S_MDIO_CTRL        0x0554
#define R92S_PCI_RPWM         0x0561
#define R92S_PHY_CCA          0x0803

/* TCR firmware download status bits (byte 0 of R92S_TCR) */
#define R92S_IMEM_CODE_DONE   0x01
#define R92S_IMEM_CHK_RPT     0x02
#define R92S_EMEM_CODE_DONE   0x04
#define R92S_EMEM_CHK_RPT     0x08
#define R92S_DMEM_CODE_DONE   0x10
#define R92S_IMEM_RDY         0x20
#define R92S_BASECHG          0x40
#define R92S_FWRDY            0x80
#define R92S_LOAD_FW_READY    0xFF
#define R92S_TXDMA_INIT_VAL   (R92S_IMEM_CHK_RPT | R92S_EMEM_CHK_RPT)

/* RCR: APP_PHYST_RXFF (bit 25) | APP_PHYST_STAFF (bit 24) | APWRMGT (bit 22) | AMF (bit 20) |
 * ADF (bit 18) | APP_MIC (bit 17) | APP_ICV (bit 16) | FIFO=7 (bits 15:13) | AB | AM | APM
 * (+ AAP when scanning, + CBSSID bit 23 when linked).
 * APP_MIC | APP_ICV keeps the 8-byte CCMP MIC in the RX buffer for wlan/sta.c to strip;
 * APP_FCS (bit 31), ACRC32 (bit 5), and AICV (bit 12) are intentionally cleared. */
#define R92S_RCR_SCAN         0x0357E00FUL
#define R92S_RCR_LINKED       0x03D7E00EUL

/* Interrupt bits (R92S_INTA_MASK / R92S_ISR) */
#define R92S_IMR_ROK          0x00000001UL
#define R92S_IMR_VODOK        0x00000002UL
#define R92S_IMR_VIDOK        0x00000004UL
#define R92S_IMR_BEDOK        0x00000008UL
#define R92S_IMR_BKDOK        0x00000010UL
#define R92S_IMR_MGNTDOK      0x00000040UL
#define R92S_IMR_COMDOK       0x00000080UL
#define R92S_IMR_HIGHDOK      0x00000100UL
#define R92S_IMR_RDU          0x00000800UL
#define R92S_IMR_RXFOVW       0x00001000UL
#define R92S_IMR_TXFOVW       0x00008000UL

/* TP_POLL bits (R92S_TP_POLL = 0x500) */
#define R92S_TPPOLL_BKQ       0x0001
#define R92S_TPPOLL_BEQ       0x0002
#define R92S_TPPOLL_VIQ       0x0004
#define R92S_TPPOLL_VOQ       0x0008
#define R92S_TPPOLL_BQ        0x0010
#define R92S_TPPOLL_CQ        0x0020
#define R92S_TPPOLL_MQ        0x0040
#define R92S_TPPOLL_HQ        0x0080

/* Queue select values in TX descriptor dw1[12:8] */
#define R92S_QSLT_BE          0x00
#define R92S_QSLT_MGNT        0x12
#define R92S_QSLT_CMD         0x13

/* Hardware rate codes (rtl8192se/sw.c & rtlwifi/wifi.h) */
#define R92S_RATE_1M          0x00
#define R92S_RATE_6M          0x04
#define R92S_RATE_12M         0x06

/* Descriptor sizes & flags */
#define R92S_TXD_SIZE         64             /* 16 dwords; dw9 (offset 36) = nextdescaddress            */
#define R92S_TXD_HDR          32
#define R92S_RXD_SIZE         32             /* 8 dwords; dw6 (offset 24) = bufferaddress               */
#define R92S_DESC_OWN         0x80000000UL
#define R92S_DESC_EOR         0x40000000UL

#define R92S_TXF_SEC          0x0001         /* CCMP hardware encryption (sec_type = 3)                 */
#define R92S_TXF_BCAST        0x0002

/* RF configurations (matching EEPROM_BOARDTYPE & fw_priv.rf_config) */
#define R92S_RF_1T1R          0
#define R92S_RF_1T2R          1
#define R92S_RF_2T2R          2

/* Silicon cut versions (PMC_FSM[19:16]) */
#define R92S_CUT_A            0
#define R92S_CUT_B            1

/* ---- table types (r8192s_tbl.c) ------------------------------------------------------------------- */
typedef struct { USHORT a; UCHAR v; } r92s_mac_t;
typedef struct { USHORT a; ULONG v; } r92s_bb_t;
typedef struct { USHORT a; ULONG m; ULONG v; } r92s_bbm_t;
typedef struct { UCHAR  a; ULONG v; } r92s_rf_t;

extern const r92s_mac_t g92s_mac_tbl[];
extern const USHORT     g92s_mac_n;
extern const r92s_bb_t  g92s_bb_tbl[];
extern const USHORT     g92s_bb_n;
extern const r92s_bbm_t g92s_bb_1t1r_tbl[];
extern const USHORT     g92s_bb_1t1r_n;
extern const r92s_bbm_t g92s_bb_1t2r_tbl[];
extern const USHORT     g92s_bb_1t2r_n;
extern const r92s_bbm_t g92s_bb_pg_tbl[];
extern const USHORT     g92s_bb_pg_n;
extern const r92s_bb_t  g92s_agc_tbl[];
extern const USHORT     g92s_agc_n;
extern const r92s_rf_t  g92s_rfa_tbl[];
extern const USHORT     g92s_rfa_n;
extern const r92s_rf_t  g92s_rfb_tbl[];
extern const USHORT     g92s_rfb_n;

/* ---- r8192s_io.c ---------------------------------------------------------------------------------- */
void   r92s_mdelay(USHORT ms);
void   r92s_bb_set(USHORT reg, ULONG mask, ULONG data);
ULONG  r92s_bb_get(USHORT reg, ULONG mask);
void   r92s_rf_write(UCHAR path, UCHAR reg, ULONG data);
ULONG  r92s_rf_read(UCHAR path, UCHAR reg);

/* ---- r8192s_phy.c --------------------------------------------------------------------------------- */
extern UCHAR  g92s_ef_ok, g92s_ef_autoload, g92s_rf_type, g92s_ic_b, g92s_cck_hipwr;
extern UCHAR  g92s_igi, g92s_dig_auto, g92s_thermal, g92s_xtal, g92s_regd;
extern USHORT g92s_ef_used, g92s_ee_ver, g92s_channel;

int    r8192s_efuse_load(void);
void   r8192s_mac_tables(void);
void   r8192s_bb_init(void);
void   r8192s_rf_init(UCHAR cut);
void   r8192s_set_txpower(UCHAR ch);
void   r8192s_set_channel(UCHAR ch);
void   r8192s_set_bw20(UCHAR cut);
void   r8192s_mrc_enable(int on);
void   r8192s_ephy_init(void);
void   r8192s_dig_set(UCHAR igi);
void   r8192s_dig_tick(void);

/* ---- r8192s_trx.c --------------------------------------------------------------------------------- */
extern volatile USHORT g92s_trx_on;
extern USHORT g92s_rx_frames, g92s_rx_crc, g92s_rx_rdu, g92s_rx_big, g92s_rx_fovw;
extern USHORT g92s_tx_ok[3], g92s_tx_full[3], g92s_tx_fovw, g92s_svc_runs;
extern ULONG  g92s_isr_last;
extern UCHAR  g92s_rx_rate;

int    r8192s_trx_alloc(void);
void   r8192s_trx_init(void);
void   r8192s_trx_desa(void);
int    r8192s_tx_fw_chunk(ULONG phys, USHORT len, UCHAR last_ini);
int    r8192s_tx_room(void);
int    r8192s_tx_frame(UCHAR qsel, UCHAR FAR *h, USHORT hl, UCHAR FAR *iv,
                       UCHAR FAR *b, USHORT bl, UCHAR rate, USHORT flags);
void   r8192s_irq_enable(void);
void   r8192s_irq_disable(void);
USHORT r8192s_hw_irq(void);
void   r8192s_hw_hook(void);
void   r8192s_hw_service(void);
int    r8192s_hw_wait(USHORT *flag, USHORT ms);
USHORT r8192s_trx_state(USHORT what);

/* ---- r8192s_sta.c --------------------------------------------------------------------------------- */
extern UCHAR  g92s_curch, g92s_ctlrate, g92s_txrate, g92s_txrate_auto;
extern USHORT g92s_keys_p, g92s_keys_g, g92s_keys_dup, g92s_scan_n;

void   r8192s_keys_reset(UCHAR secure);
void   r8192s_sta_reset(void);
void   r8192s_link_tick(void);
int    r8192s_hw_scan(void);
int    r8192s_hw_chan_ht40(UCHAR ch);
int    r8192s_hw_chan_vht80(UCHAR ch);
int    r8192s_hw_join_prepare(struct net_s *n);
int    r8192s_hw_join_complete(void);
void   r8192s_hw_leave(void);
int    r8192s_hw_mgmt_tx(UCHAR FAR *f, USHORT len);
int    r8192s_hw_key_set(UCHAR FAR *key, USHORT klen, USHORT pairwise, UCHAR idx);
int    r8192s_hw_key_clear(USHORT pairwise, UCHAR idx);
int    r8192s_hw_data_tx(UCHAR FAR *hdr, USHORT hlen, UCHAR FAR *body, USHORT blen, USHORT flags);

/* ---- r8192s_hal.c --------------------------------------------------------------------------------- */
extern UCHAR  g92s_cut;
extern USHORT g92s_step, g92s_fw_ver, g92s_fw_rawver, g92s_fw_stage;

#endif
