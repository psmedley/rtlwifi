/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89.h - Realtek RTL8852AE (Wi-Fi 6 / AX, PCIe 10EC:8852 & 10EC:A85A)
 *         internal definitions for OS/2 native driver (RTLWIF32.OS2).
 *
 * Register definitions, bitfields, descriptor layouts, and H2C formats
 * derived from Linux drivers/net/wireless/realtek/rtw89 (GPL-2.0 / BSD-3-Clause,
 * Copyright(c) 2019-2022 Realtek Corporation).
 */
#ifndef R89_H
#define R89_H

#ifndef R89_HOST_TEST
#include "drv.h"
#endif

struct net_s;

/* ---- Chip version (from R_AX_SYS_CFG1 bits 15:12) ---- */
#define R89_CHIP_CAV            0
#define R89_CHIP_CBV            1
#define R89_CHIP_CCV            2
#define R89_CHIP_CDV            3

/* ---- System / Power / Clock / CPU / eFuse registers ---- */
#define R_AX_SYS_FUNC_EN        0x0002UL
#define  B_AX_FEN_BBRSTB        0x01U
#define  B_AX_FEN_BB_GLB_RSTN   0x02U

#define R_AX_SYS_CLK_CTRL       0x0008UL
#define  B_AX_CPU_CLK_EN        0x00004000UL

#define R_AX_EFUSE_CTRL         0x0030UL
#define  B_AX_EF_ADDR_MASK      0x07FF0000UL
#define  B_AX_EF_ADDR_SH        16
#define  B_AX_EF_RDY            0x20000000UL

#define R_AX_EFUSE_CTRL_1       0x0038UL
#define  B_AX_EF_CELL_SEL_MASK  0x00000300UL

#define R_AX_SYS_SDIO_CTRL      0x0070UL
#define R_AX_PLATFORM_ENABLE    0x0088UL
#define  B_AX_PLATFORM_EN       0x00000001UL
#define  B_AX_WCPU_EN           0x00000002UL

#define R_AX_SYS_CFG1           0x00F0UL
#define  B_AX_CHIP_VER_MASK     0x0000F000UL
#define  B_AX_CHIP_VER_SH       12

#define R_AX_HALT_H2C_CTRL      0x0160UL
#define R_AX_HALT_C2H_CTRL      0x0164UL
#define R_AX_HALT_H2C           0x0168UL
#define R_AX_HALT_C2H           0x016CUL
#define R_AX_HIMR0              0x01A0UL
#define R_AX_HISR0              0x01A4UL
#define  B_AX_HALT_C2H_INT_EN   0x00200000UL

#define R_AX_WCPU_FW_CTRL       0x01E0UL
#define  B_AX_WCPU_FWDL_EN      0x00000001UL
#define  B_AX_H2C_PATH_RDY      0x00000002UL
#define  B_AX_FWDL_PATH_RDY     0x00000004UL
#define  B_AX_WCPU_FWDL_STS_MSK 0x000000E0UL
#define  B_AX_WCPU_FWDL_STS_SH  5

#define R_AX_BOOT_REASON        0x01E6UL
#define  B_AX_BOOT_REASON_MASK  0x0007U

#define R_AX_UDM1               0x01F4UL
#define R_AX_UDM2               0x01F8UL

#define R_AX_SPS_DIG_ON_CTRL0   0x0200UL
#define  B_AX_OCP_L1_MASK       0x0000E000UL

#define R_AX_XTAL_ON_CTRL0      0x0280UL
#define  B_AX_XTAL_SC_XI_MASK   0x0001FC00UL
#define  B_AX_XTAL_SC_XO_MASK   0x00FE0000UL

#define R_AX_WLRF_CTRL          0x02F0UL
#define  B_AX_WLRF_CTRL_1       0x00000002UL
#define  B_AX_WLRF_CTRL_7       0x00000080UL
#define  B_AX_WLRF1_CTRL_1      0x00000200UL
#define  B_AX_WLRF1_CTRL_7      0x00008000UL

#define R_AX_IC_PWR_STATE       0x03F0UL
#define  B_AX_WLMAC_PWR_STE_MSK 0x00000300UL
#define  B_AX_WLMAC_PWR_STE_SH  8
#define  MAC_AX_MAC_ON          1U

#define R_AX_FILTER_MODEL_ADDR  0x0C04UL
#define R_AX_INDIR_ACCESS_ENTRY 0x40000UL
#define CPU_LOCAL_BASE_ADDR     0x18003000UL
#define DMAC_TBL_BASE_ADDR      0x18800000UL
#define CMAC_TBL_BASE_ADDR      0x18840000UL
#define CCTL_INFO_SIZE          32UL
#define R_AX_WDT_CTRL           0x0040UL
#define R_AX_WDT_STATUS         0x0044UL
#define  B_AX_FS_WDT_INT        0x00000100UL
#define  B_AX_FS_WDT_INT_MSK    0x00000001UL

/* ---- PCIe DMA / Interrupt registers ---- */
#define R_AX_PCIE_INIT_CFG1     0x1000UL
#define  B_AX_RST_BDRAM         0x00000008UL
#define  B_AX_RX_TRUNC_MODE     0x00000010UL
#define  B_AX_TX_TRUNC_MODE     0x00000020UL
#define  B_AX_PCIE_MAX_TXDMA_M  0x00000700UL
#define  B_AX_TXHCI_EN          0x00000800UL
#define  B_AX_LATENCY_CONTROL   0x00001000UL
#define  B_AX_RXHCI_EN          0x00002000UL
#define  B_AX_PCIE_MAX_RXDMA_M  0x0001C000UL
#define  B_AX_RXBD_MODE         0x00040000UL
#define  B_AX_PCIE_TXRST_KEEP   0x00400000UL
#define  B_AX_PCIE_RXRST_KEEP   0x00800000UL

#define R_AX_PCIE_INIT_CFG2     0x1004UL
#define  B_AX_WD_ITVL_ACT       0x000F0000UL
#define  B_AX_WD_ITVL_IDLE      0x0F000000UL

#define R_AX_PCIE_DMA_STOP1     0x1010UL
#define  B_AX_STOP_RXQ          0x00000001UL
#define  B_AX_STOP_RPQ          0x00000002UL
#define  B_AX_STOP_ACH0         0x00000100UL
#define  B_AX_STOP_CH12         0x00040000UL
#define  B_AX_TX_STOP1_ALL      0x0007FF00UL
#define  B_AX_STOP_WPDMA        0x00080000UL
#define  B_AX_STOP_PCIEIO       0x00100000UL

#define R_AX_TXBD_RWPTR_CLR1    0x1014UL
#define  B_AX_TXBD_CLR1_ALL     0x000007FFUL
#define R_AX_RXBD_RWPTR_CLR     0x1018UL
#define  B_AX_CLR_RXQ_IDX       0x00000001UL
#define  B_AX_CLR_RPQ_IDX       0x00000002UL
#define R_AX_PCIE_DMA_BUSY1     0x101CUL
#define  B_AX_RXQ_BUSY          0x00000001UL
#define  B_AX_RPQ_BUSY          0x00000002UL
#define  DMA_BUSY1_CHECK        0x0007FF00UL

#define R_AX_RXQ_RXBD_NUM       0x1020UL
#define R_AX_RPQ_RXBD_NUM       0x1022UL
#define R_AX_ACH0_TXBD_NUM      0x1024UL
#define R_AX_CH8_TXBD_NUM       0x1034UL
#define R_AX_CH12_TXBD_NUM      0x1038UL
#define R_AX_RXQ_RXBD_IDX       0x1050UL
#define R_AX_RPQ_RXBD_IDX       0x1054UL
#define R_AX_ACH0_TXBD_IDX      0x1058UL
#define R_AX_CH8_TXBD_IDX       0x1078UL
#define R_AX_CH12_TXBD_IDX      0x1080UL

#define R_AX_PCIE_HIMR00        0x10B0UL
#define R_AX_PCIE_HISR00        0x10B4UL
#define  B_AX_RXDMA_INT_EN      0x00000001UL
#define  B_AX_RXP1DMA_INT_EN    0x00000002UL
#define  B_AX_RPQDMA_INT_EN     0x00000004UL
#define  B_AX_TXDMA_STUCK_INT   0x00020000UL
#define  B_AX_RXDMA_STUCK_INT   0x00040000UL
#define  B_AX_RDU_INT_EN        0x00080000UL
#define  B_AX_RPQBD_FULL_INT    0x00100000UL
#define  B_AX_HS0ISR_IND_INT    0x01000000UL

#define R_AX_RXQ_RXBD_DESA_L    0x1100UL
#define R_AX_RPQ_RXBD_DESA_L    0x1108UL
#define R_AX_ACH0_TXBD_DESA_L   0x1110UL
#define R_AX_CH8_TXBD_DESA_L    0x1150UL
#define R_AX_CH12_TXBD_DESA_L   0x1160UL

#define R_AX_PCIE_DBG_CTRL      0x11C0UL
#define  B_AX_EN_STUCK_DBG      0x00000001UL
#define  B_AX_ASFF_FULL_NO_STK  0x00000002UL

#define R_AX_LBC_WATCHDOG       0x11D8UL
#define  B_AX_LBC_EN            0x00000001UL
#define  B_AX_LBC_FLAG          0x00000002UL
#define  B_AX_LBC_TIMER_MASK    0x000000F0UL

#define R_AX_ACH0_BDRAM_CTRL    0x1200UL
#define R_AX_CH8_BDRAM_CTRL     0x1220UL
#define R_AX_CH12_BDRAM_CTRL    0x1228UL
#define R_AX_CH10_BDRAM_CTRL    0x1320UL
#define R_AX_CH11_BDRAM_CTRL    0x1324UL
#define R_AX_CH10_TXBD_NUM      0x1338UL
#define R_AX_CH11_TXBD_NUM      0x133AUL
#define R_AX_CH10_TXBD_IDX      0x1358UL
#define R_AX_CH11_TXBD_IDX      0x135CUL
#define R_AX_CH10_TXBD_DESA_L   0x1310UL /* overridden below via table */

#define R_AX_PCIE_DMA_STOP2     0x1310UL
#define  B_AX_TX_STOP2_ALL      0x00000003UL
#define R_AX_TXBD_RWPTR_CLR2    0x1314UL
#define  B_AX_TXBD_CLR2_ALL     0x00000003UL
#define R_AX_PCIE_DMA_BUSY2     0x131CUL
#define  B_AX_CH10_11_BUSY      0x00000003UL
#define R_AX_PCIE_HIMR10        0x13B0UL
#define R_AX_PCIE_HISR10        0x13B4UL
#define  B_AX_HC10ISR_IND_INT   0x00000100UL
#define R_AX_PCIE_EXP_CTRL      0x13F0UL
#define  B_AX_SIC_FORCE_CLKREQ  0x00000010UL
#define  B_AX_MAX_TAG_NUM_MASK  0x00070000UL
#define  B_AX_EN_CHKDSC_NO_RX   0x00100000UL

/* ---- DMAC / DLE / HFC / SEC / WDRLS registers ---- */
#define R_AX_PHYREG_SET         0x8040UL
#define  PHYREG_SET_ALL_CYCLE   0x08U
#define R_AX_HCI_FUNC_EN        0x8380UL
#define  B_AX_HCI_TXDMA_EN      0x00000001UL
#define  B_AX_HCI_RXDMA_EN      0x00000002UL

#define R_AX_DMAC_FUNC_EN       0x8400UL
#define R_AX_DMAC_CLK_EN        0x8404UL
#define  B_AX_MAC_SEC_EN        0x00010000UL
#define  B_AX_BBRPT_CLK_EN      0x00020000UL
#define  B_AX_DISPATCHER_EN     0x00040000UL
#define  B_AX_DLE_CPUIO_EN      0x00080000UL
#define  B_AX_PKT_IN_EN         0x00100000UL
#define  B_AX_DMAC_TBL_EN       0x00200000UL
#define  B_AX_PKT_BUF_EN        0x00400000UL
#define  B_AX_DLE_PLE_EN        0x00800000UL
#define  B_AX_STA_SCH_EN        0x01000000UL
#define  B_AX_TXPKT_CTRL_EN     0x02000000UL
#define  B_AX_DLE_WDE_EN        0x04000000UL
#define  B_AX_WD_RLS_EN         0x08000000UL
#define  B_AX_MPDU_PROC_EN      0x10000000UL
#define  B_AX_DMAC_FUNC_EN      0x20000000UL
#define  B_AX_MAC_FUNC_EN       0x40000000UL
#define  B_AX_DMAC_CRPRT        0x80000000UL

#define R_AX_LTR_CTRL_0         0x8410UL
#define  B_AX_APP_LTR_IDLE      0x00000010UL
#define  B_AX_APP_LTR_ACT       0x00000020UL

#define R_AX_TX_ADDR_INFO_MODE  0x8810UL
#define  B_AX_HOST_ADDR_8B_SEL  0x00000001UL

#define R_AX_HCI_FC_CTRL        0x8A00UL
#define  B_AX_HCI_FC_EN         0x00000001UL
#define  B_AX_HCI_FC_MODE_MASK  0x00000006UL
#define  B_AX_HCI_FC_CH12_EN    0x00000008UL
#define  B_AX_HCI_FC_WD_FC_MASK 0x00000030UL
#define  B_AX_HCI_FC_WP07_MASK  0x000000C0UL
#define  B_AX_HCI_FC_WP811_MASK 0x00000300UL
#define  B_AX_HCI_FC_CH12_FC_M  0x00000C00UL
#define R_AX_CH_PAGE_CTRL       0x8A04UL
#define R_AX_ACH0_PAGE_CTRL     0x8A10UL
#define R_AX_PUB_PAGE_CTRL1     0x8A90UL
#define R_AX_PUB_PAGE_CTRL2     0x8A94UL
#define R_AX_WP_PAGE_CTRL1      0x8AA0UL
#define R_AX_WP_PAGE_CTRL2      0x8AA4UL

#define R_AX_WDE_PKTBUF_CFG     0x8C08UL
#define R_AX_WDE_QTA0_CFG       0x8C40UL
#define R_AX_WDE_QTA1_CFG       0x8C44UL
#define R_AX_WDE_QTA3_CFG       0x8C4CUL
#define R_AX_WDE_QTA4_CFG       0x8C50UL
#define R_AX_WDE_INI_STATUS     0x8D00UL
#define  WDE_MGN_INI_RDY        0x00000003UL

#define R_AX_PLE_PKTBUF_CFG     0x9008UL
#define R_AX_PLE_QTA0_CFG       0x9040UL
#define R_AX_PLE_QTA1_CFG       0x9044UL
#define R_AX_PLE_QTA2_CFG       0x9048UL
#define R_AX_PLE_QTA3_CFG       0x904CUL
#define R_AX_PLE_QTA4_CFG       0x9050UL
#define R_AX_PLE_QTA5_CFG       0x9054UL
#define R_AX_PLE_QTA6_CFG       0x9058UL
#define R_AX_PLE_QTA7_CFG       0x905CUL
#define R_AX_PLE_QTA8_CFG       0x9060UL
#define R_AX_PLE_QTA9_CFG       0x9064UL
#define R_AX_PLE_QTA10_CFG      0x9068UL
#define R_AX_PLE_INI_STATUS     0x9100UL
#define  PLE_MGN_INI_RDY        0x00000003UL

#define R_AX_WDRLS_CFG          0x9408UL
#define  B_AX_WDRLS_MODE_MASK   0x00000003UL
#define R_AX_RLSRPT0_CFG0       0x9410UL
#define  B_AX_RLSRPT0_FLTR_MASK 0x0F000000UL
#define R_AX_RLSRPT0_CFG1       0x9414UL
#define  B_AX_RLSRPT0_AGGNUM_M  0x000000FFUL
#define  B_AX_RLSRPT0_TO_MASK   0x00FF0000UL

#define R_AX_PKTIN_SETTING      0x9A00UL
#define  B_AX_WD_ADDR_INFO_LEN  0x00000002UL

#define R_AX_MPDU_PROC          0x9C00UL
#define  B_AX_APPEND_FCS        0x00000001UL
#define  B_AX_A_ICV_ERR         0x00000002UL
#define R_AX_ACTION_FWD0        0x9C04UL
#define R_AX_TF_FWD             0x9C14UL
#define R_AX_HW_RPT_FWD         0x9C18UL
#define  B_AX_FWD_PPDU_STAT_M   0x00000003UL
#define R_AX_CUT_AMSDU_CTRL     0x9C40UL

#define R_AX_SEC_ENG_CTRL       0x9D00UL
#define  B_AX_SEC_TX_ENC        0x00000001UL
#define  B_AX_SEC_RX_DEC        0x00000002UL
#define  B_AX_BC_DEC            0x00000004UL
#define  B_AX_MC_DEC            0x00000008UL
#define  B_AX_CLK_EN_WEP_TKIP   0x00000100UL
#define  B_AX_CLK_EN_WAPI       0x00000200UL
#define  B_AX_CLK_EN_CGCMP      0x00000400UL
#define  B_AX_TX_PARTIAL_MODE   0x00000800UL
#define R_AX_SEC_MPDU_PROC      0x9D04UL
#define  B_AX_APPEND_MIC        0x00000001UL
#define  B_AX_APPEND_ICV        0x00000002UL

#define R_AX_SS_CTRL            0x9E10UL
#define  B_AX_SS_EN             0x00000001UL
#define  B_AX_SS_NONEMPTY_EN    0x10000000UL
#define  B_AX_SS_WARM_INIT_FLG  0x20000000UL
#define  B_AX_SS_INIT_DONE_1    0x80000000UL

/* ---- CMAC0 registers ---- */
#define R_AX_CMAC_FUNC_EN       0xC000UL
#define R_AX_CK_EN              0xC004UL
#define  B_AX_CMAC_FUNC_ALL     0xF000003FUL
#define  B_AX_CMAC_CK_ALL       0x4000003FUL

#define R_AX_WMAC_RFMOD         0xC010UL
#define  B_AX_WMAC_RFMOD_MASK   0x03U
#define R_AX_TX_SUB_CARRIER_VAL 0xC088UL
#define R_AX_PTCL_RRSR1         0xC090UL
#define  B_AX_RRSR_RATE_EN_MASK 0x00000300UL
#define R_AX_MACID_SLEEP_0      0xC2C0UL
#define R_AX_PREBKF_CFG_0       0xC338UL
#define  B_AX_PREBKF_TIME_MASK  0x0000001FUL
#define R_AX_PREBKF_CFG_1       0xC33CUL
#define  B_AX_SIFS_MACTXEN_T1_M 0x0000007FUL
#define R_AX_CCA_CFG_0          0xC340UL
#define  B_AX_BTCCA_EN          0x00000020UL
#define R_AX_CTN_TXEN           0xC348UL
#define R_AX_CCA_CONTROL        0xC390UL

#define R_AX_PORT_CFG_P0        0xC400UL
#define  B_AX_PORT_FUNC_EN      0x00000004UL
#define  B_AX_TSF_UDT_EN        0x00000008UL
#define  B_AX_RX_BSSID_FIT_EN   0x00000010UL
#define  B_AX_NET_TYPE_MASK     0x00000C00UL
#define  B_AX_BCNTX_EN          0x00001000UL
#define  B_AX_TBTT_PROHIB_EN    0x00002000UL
#define  B_AX_BRK_SETUP         0x00010000UL
#define R_AX_TBTT_PROHIB_P0     0xC404UL
#define R_AX_BCNERLYINT_CFG_P0  0xC40CUL
#define R_AX_BCN_SPACE_CFG_P0   0xC414UL

#define R_AX_PTCL_COMMON_SET0   0xC600UL
#define R_AX_AGG_LEN_VHT_0      0xC618UL
#define R_AX_SIFS_SETTING       0xC624UL
#define R_AX_TXRATE_CHK         0xC628UL
#define  B_AX_CHECK_CCK_EN      0x01U
#define  B_AX_RTS_LIMIT_OFDM6   0x02U
#define R_AX_PTCLRPT_FULL_HDL   0xC660UL
#define R_AX_PTCL_FSM_MON       0xC6E8UL

#define R_AX_TCR0               0xCA00UL
#define R_AX_TXD_FIFO_CTRL      0xCA1CUL
#define R_AX_RSP_CHK_SIG        0xCC00UL
#define R_AX_TRXPTCL_RESP_0     0xCC04UL
#define R_AX_TRXPTCL_RRSR_CTL_0 0xCC08UL
#define R_AX_MAC_LOOPBACK       0xCC20UL
#define R_AX_WMAC_NAV_CTL       0xCC80UL
#define R_AX_RXTRIG_TEST_USER_2 0xCCB0UL

#define R_AX_RCR                0xCE00UL
#define R_AX_DLK_PROTECT_CTL    0xCE02UL
#define R_AX_PLCP_HDR_FLTR      0xCE04UL
#define R_AX_RX_FLTR_OPT        0xCE20UL
#define  R89_DEFAULT_RX_FLTR    0x030044BEUL
#define  B_AX_RX_MPDU_MAX_LEN_M 0x003F0000UL
#define R_AX_CTRL_FLTR          0xCE24UL
#define R_AX_MGNT_FLTR          0xCE28UL
#define R_AX_DATA_FLTR          0xCE2CUL
#define  RX_FLTR_FRAME_TO_HOST  0x55555555UL
#define R_AX_ADDR_CAM_CTRL      0xCE34UL
#define  B_AX_ADDR_CAM_EN       0x00000001UL
#define  B_AX_ADDR_CAM_CLR      0x00000100UL
#define  B_AX_ADDR_CAM_RANGE_M  0x00FF0000UL
#define R_AX_RESPBA_CAM_CTRL    0xCE3CUL
#define R_AX_PPDU_STAT          0xCE40UL
#define  B_AX_PPDU_STAT_RPT_EN  0x00000001UL
#define  B_AX_APP_MAC_INFO_RPT  0x00000002UL
#define  B_AX_APP_PLCP_HDR_RPT  0x00000008UL
#define  B_AX_PPDU_STAT_CRC32   0x00000020UL
#define R_AX_RX_SR_CTRL         0xCE4AUL
#define R_AX_BSSID_SRC_CTRL     0xCE4BUL

/* ---- TXPWR & LTE COEX registers ---- */
#define R_AX_PWR_RATE_CTRL      0xD200UL
#define R_AX_PWR_COEXT_CTRL     0xD220UL
#define R_AX_PWR_UL_CTRL0       0xD240UL
#define R_AX_PWR_UL_CTRL2       0xD248UL
#define R_AX_PWR_BY_RATE_0      0xD2C0UL
#define R_AX_PWR_MACID_LMT_0    0xD36CUL
#define R_AX_PWR_MACID_LMT_127  0xD568UL
#define R_AX_LTE_CTRL           0xDAF0UL
#define R_AX_LTE_WDATA          0xDAF4UL
#define R_AX_LTE_RDATA          0xDAF8UL
#define R_AX_LTE_SW_CFG_1       0x0038UL

/* ---- Baseband registers (offset from 0x10000) ---- */
#define R89_BB_BASE             0x10000UL
#define R89_RF_BASE_A           0x0C000UL
#define R89_RF_BASE_B           0x0D000UL
#define R89_RFREG_MASK          0x000FFFFFUL

#define R_UPD_P0                0x0000UL
#define R_RSTB_WATCH_DOG        0x000CUL
#define R_RSTB_ASYNC            0x0704UL
#define R_MAC_PIN_SEL           0x0734UL
#define R_PLCP_HISTOGRAM        0x0738UL
#define R_MAC_SEL               0x09A4UL
#define R_IOQ_IQK_DPK           0x0C60UL
#define R_GNT_BT_WGT_EN         0x0C6CUL
#define R_P0_EN_SOUND_WO_NDP    0x0D7CUL
#define R_SPOOF_ASYNC_RST       0x0D84UL
#define R_NDP_BRK0              0x0DA0UL
#define R_NDP_BRK1              0x0DA4UL
#define R_BRK_ASYNC_RST_EN_1    0x0DC0UL
#define R_BRK_ASYNC_RST_EN_2    0x0DC4UL
#define R_BRK_ASYNC_RST_EN_3    0x0DC8UL
#define R_ADC_FIFO              0x20FCUL
#define R_TXFIR0                0x2300UL
#define R_RXCCA                 0x2344UL
#define R_RXSC                  0x237CUL
#define R_RXSCOBC               0x23B0UL
#define R_RXSCOCCK              0x23B4UL
#define R_P1_EN_SOUND_WO_NDP    0x2D7CUL
#define R_SEG0CSI               0x42ACUL
#define R_SEG0CSI_EN            0x42C4UL
#define R_CFO_TRK0              0x4404UL
#define R_CFO_TRK1              0x440CUL
#define R_BANDEDGE              0x4498UL
#define R_PATH0_TIA_ERR_G1      0x4644UL
#define R_P0_NBIIDX             0x469CUL
#define R_P1_MODE               0x4718UL
#define R_P1_NBIIDX             0x4770UL
#define R_FC0_BW                0x4974UL
#define R_CHBW_MOD              0x4978UL
#define R_P0_TSSI_TRK           0x5818UL
#define R_P0_PATH_RST           0x58ACUL
#define R_P0_TXPW_RSTB          0x58DCUL
#define R_P1_TSSI_TRK           0x7818UL
#define R_P1_PATH_RST           0x78ACUL
#define R_P1_TXPW_RSTB          0x78DCUL
#define R_NCTL_CFG              0x8000UL

/* ---- RF registers ---- */
#define RR_MOD                  0x00UL
#define RR_RSV1                 0x05UL
#define RR_CFGCH                0x18UL
#define RR_RCKC                 0x1BUL
#define RR_RCKS                 0x1CUL
#define RR_RCKO                 0x1DUL
#define RR_RFC                  0xF0UL

/* ---- Bandwidth & subchannel constants ---- */
#define R89_BW_20               0
#define R89_BW_40               1
#define R89_BW_80               2

#define R89_SC_DONT_CARE        0
#define R89_SC_20_UPPER         1
#define R89_SC_20_LOWER         2
#define R89_SC_20_UPMOST        3
#define R89_SC_20_LOWEST        4

/* ---- TX channels, QSEL, and hardware rates ---- */
#define R89_TXCH_ACH0           0
#define R89_TXCH_CH8            8
#define R89_TXCH_CH12           12
#define R89_TXCH_NUM            13

#define R89_QSEL_BE_0           0x00
#define R89_QSEL_B0_MGMT        0x12

#define R89_RATE_CCK1           0x000U
#define R89_RATE_CCK2           0x001U
#define R89_RATE_CCK5_5         0x002U
#define R89_RATE_CCK11          0x003U
#define R89_RATE_OFDM6          0x004U
#define R89_RATE_OFDM9          0x005U
#define R89_RATE_OFDM12         0x006U
#define R89_RATE_OFDM18         0x007U
#define R89_RATE_OFDM24         0x008U
#define R89_RATE_OFDM36         0x009U
#define R89_RATE_OFDM48         0x00AU
#define R89_RATE_OFDM54         0x00BU
#define R89_RATE_MCS0           0x080U  /* HT MCS0..MCS15 = 0x80..0x8F */
#define R89_RATE_VHT1_MCS0      0x100U  /* VHT 1SS MCS0..9 = 0x100..0x109 */
#define R89_RATE_VHT2_MCS0      0x110U  /* VHT 2SS MCS0..9 = 0x110..0x119 */

/* ---- Security key types ---- */
#define R89_SEC_NONE            0
#define R89_SEC_CCMP128         6

/* ---- RX packet types ---- */
#define R89_RX_TYPE_WIFI        0
#define R89_RX_TYPE_PPDU_STAT   1
#define R89_RX_TYPE_C2H         10

/* ---- Firmware container & element IDs ---- */
#define R89_MFW_SIG             0xFFU
#define R89_FW_TYPE_NORMAL      1U
#define R89_FW_TYPE_WOWLAN      3U
#define R89_FWDL_PKT_LEN        2020UL
#define R89_FWDL_MAX_SECTIONS   10
#define R89_FWDL_WCPU_RDY       7U

#define R89_ELM_BB_REG          2U
#define R89_ELM_RF_RADIO_A      4U
#define R89_ELM_RF_RADIO_B      5U
#define R89_ELM_RF_NCTL         8U
#define R89_ELM_TXPWR_BY_RATE   9U
#define R89_ELM_BB_GAIN         18U

/* ---- Parsed firmware metadata (lives in driver BSS; FW bytes stay in g_fwblob) ---- */
typedef struct {
    ULONG dladdr;
    ULONG blob_off;
    ULONG len;
    UCHAR type;
    UCHAR has_cksum;
} r89_fw_sec_t;

typedef struct {
    ULONG off;
    ULONG size;
} r89_elm_loc_t;

typedef struct {
    ULONG fw_off;           /* offset of selected NORMAL FW image in g_fwblob */
    ULONG fw_size;
    ULONG hdr_len;          /* header length (without dynamic hdr) */
    ULONG part_size;        /* 2020 for AX */
    UCHAR ver_maj, ver_min, ver_sub, ver_idx;
    UCHAR sec_num;
    UCHAR selected_cv;
    r89_fw_sec_t sec[R89_FWDL_MAX_SECTIONS];
    r89_elm_loc_t bb_reg;
    r89_elm_loc_t radio_a;
    r89_elm_loc_t radio_b;
    r89_elm_loc_t rf_nctl;
    r89_elm_loc_t txpwr_byrate;
    r89_elm_loc_t bb_gain;
    int   elm_count;
} r89_fw_info_t;

/* Callback used by the host-testable firmware container/element parser */
typedef int (*r89_blob_read_fn)(void *ctx, ULONG off, void *dst, ULONG len);

/* ---- Shared RTL8852AE driver state ---- */
extern UCHAR  g89_cv;
extern UCHAR  g89_rfe_type;
extern UCHAR  g89_xtal_k;
extern UCHAR  g89_cur_ch;
extern UCHAR  g89_cur_bw;
extern UCHAR  g89_cur_central;
extern USHORT g89_trx_on;
extern UCHAR  g89_fw_ok;
extern UCHAR  g89_h2c_seq;
extern UCHAR  g89_ctlrate;
extern UCHAR  g89_txrate;
extern UCHAR  g89_txrate_auto;
extern int    g89_last_rssi;
extern USHORT g89_step;
extern USHORT g89_ef_ok;
extern USHORT g89_keys_p, g89_keys_g, g89_keys_dup, g89_scan_n;
extern ULONG  g89_rx_ok, g89_rx_crc, g89_rx_ppdu, g89_rx_c2h;
extern ULONG  g89_tx_ok, g89_tx_err, g89_tx_rpq, g89_irq_cnt, g89_svc_runs;
extern ULONG  g89_h2c_sent, g89_hisr_last;
extern r89_fw_info_t g89_fw;

/* ---- r89_io.c ---- */
UCHAR r89_r8(ULONG reg);
USHORT r89_r16(ULONG reg);
ULONG r89_r32(ULONG reg);
void  r89_w8(ULONG reg, UCHAR v);
void  r89_w16(ULONG reg, USHORT v);
void  r89_w32(ULONG reg, ULONG v);
void  r89_w8_set(ULONG reg, UCHAR bits);
void  r89_w8_clr(ULONG reg, UCHAR bits);
void  r89_w8_mask(ULONG reg, UCHAR mask, UCHAR val);
void  r89_w16_set(ULONG reg, USHORT bits);
void  r89_w16_clr(ULONG reg, USHORT bits);
void  r89_w16_mask(ULONG reg, USHORT mask, USHORT val);
void  r89_w32_set(ULONG reg, ULONG bits);
void  r89_w32_clr(ULONG reg, ULONG bits);
void  r89_w32_mask(ULONG reg, ULONG mask, ULONG val);
ULONG r89_r32_mask(ULONG reg, ULONG mask);

ULONG r89_bb_r32(ULONG reg);
void  r89_bb_w32(ULONG reg, ULONG v);
void  r89_bb_set(ULONG reg, ULONG bits);
void  r89_bb_clr(ULONG reg, ULONG bits);
void  r89_bb_mask(ULONG reg, ULONG mask, ULONG val);

ULONG r89_rf_r(int path, ULONG addr, ULONG mask);
void  r89_rf_w(int path, ULONG addr, ULONG mask, ULONG val);

ULONG r89_mac_mem_r32(ULONG base, ULONG off);
void  r89_mac_mem_w32(ULONG base, ULONG off, ULONG val);
int   r89_write_lte(ULONG off, ULONG val);
int   r89_poll32(ULONG reg, ULONG mask, ULONG expect, ULONG usec_max);
int   r89_poll8(ULONG reg, UCHAR mask, UCHAR expect, ULONG usec_max);

/* ---- r89_fw.c ---- */
int  r89_fw_parse_cb(r89_blob_read_fn rd, void *ctx, ULONG total_len,
                     UCHAR cv, r89_fw_info_t *out);
int  r89_fw_parse_blob(UCHAR cv);
int  r89_fw_download(void);
int  r89_h2c_send(UCHAR cat, UCHAR cl, UCHAR func,
                  int rack, int dack, const UCHAR *body, USHORT body_len);
int  r89_h2c_role_maintain(UCHAR mac_id, UCHAR upd_mode);
int  r89_h2c_join_info(UCHAR mac_id, int disconn, UCHAR net_type);
int  r89_h2c_addr_cam(UCHAR mac_id, int valid, UCHAR net_type,
                      const UCHAR *sma, const UCHAR *bssid, USHORT aid,
                      UCHAR sec_valid_mask, const UCHAR *sec_ent,
                      const UCHAR *sec_keyid);
int  r89_h2c_default_cmac_tbl(UCHAR mac_id);
int  r89_h2c_assoc_cmac_tbl(UCHAR mac_id, int is_5g);
int  r89_h2c_sec_cam(UCHAR idx, UCHAR type, const UCHAR *key16);

/* ---- r89_trx.c ---- */
int    r89_trx_alloc(void);
int    r89_pci_mac_pre_init(void);
int    r89_pci_mac_post_init(void);
void   r89_pci_deinit(void);
void   r89_pci_enable_intr(void);
void   r89_pci_disable_intr(void);
int    r89_tx_fwcmd(const UCHAR *buf, USHORT len, int is_fwdl);
int    r89_tx_room(void);
int    r89_tx_submit(UCHAR ch_dma, UCHAR qsel, USHORT rate, UCHAR bw,
                     int use_rate, int is_bmc, int sec_type, UCHAR sec_cam_idx,
                     const UCHAR *hdr, USHORT hlen, const UCHAR *iv8,
                     const UCHAR *body, USHORT blen);
void   r89_reclaim_rpq(void);
void   r89_reclaim_fwcmd(void);
void   r89_rx_drain(int budget);
USHORT r89_hw_irq(void);
void   r89_hw_hook(void);
void   r89_hw_service(void);
int    r89_hw_wait(USHORT *flag, USHORT ms);

/* ---- r89_phy.c ---- */
int  r89_efuse_read(UCHAR *mac_out);
void r89_xtal_init(void);
void r89_phy_init_bb_rf(void);
void r89_bb_reset_all(void);
void r89_bb_reset(void);
void r89_bb_sethw(void);
void r89_init_txpwr_unit(void);
void r89_set_txpwr_ctrl(void);
void r89_set_txpwr(UCHAR ch);
void r89_set_channel_full(UCHAR pri_ch, UCHAR central_ch, UCHAR bw);
void r89_rck(void);

/* ---- r89_hal.c ---- */
int  r89_stop_sch_tx(ULONG *saved_tx_en);
void r89_resume_sch_tx(ULONG saved_tx_en);
void r89_cfg_ppdu_status(int enable);
void r89_mac_dmac_tbl_init(UCHAR mac_id);
void r89_mac_cmac_tbl_init(UCHAR mac_id);
void r89_mac_set_macid_pause(UCHAR mac_id, int pause);

/* ---- r89_sta.c ---- */
void r89_port_update(UCHAR net_type, USHORT bcn_intv);
int  r89_vif_init(void);
void r89_sta_reset(void);
void r89_keys_reset(void);
void r89_link_tick(void);
int  r89_hw_scan(void);
int  r89_hw_chan_vht80(UCHAR ch);
int  r89_hw_chan_ht40(UCHAR ch);
int  r89_hw_join_prepare(struct net_s *n);
int  r89_hw_join_complete(void);
void r89_hw_leave(void);
int  r89_hw_mgmt_tx(UCHAR FAR *frame, USHORT len);
int  r89_hw_key_set(UCHAR FAR *key, USHORT klen, USHORT pairwise, UCHAR idx);
int  r89_hw_key_clear(USHORT pairwise, UCHAR idx);
int  r89_hw_data_tx(UCHAR FAR *hdr, USHORT hlen, UCHAR FAR *body, USHORT blen, USHORT flags);

#endif /* R89_H */
