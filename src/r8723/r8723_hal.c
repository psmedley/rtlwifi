/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8723_hal.c - RTL8723AE bring-up: PCI match, power sequences, ePHY/LLT/MAC setup, 8051 firmware
 * download (A-cut & B-cut), hw_up / hw_down, status output, and debug commands.
 *
 * Follows Linux rtlwifi rtl8723ae/hw.c, pwrseq.h, and rtl8723com/fw_common.c
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8723.h"

USHORT g8723_step, g8723_pwr_fail, g8723_llt_fail, g8723_fw_tries, g8723_fw_chksum, g8723_fw_ready;
USHORT g8723_fw_ver, g8723_fw_sub;
ULONG  g8723_mcufwdl;
UCHAR  g8723_bcut = 1;
static ULONG  g_syscfg;
static UCHAR  g_cut_known;
static USHORT g_was_on;

/* ---- device table --------------------------------------------------------------------------------- */
static char *g_devname = "no Realtek RTL8723AE adapter";

static int r8723_hw_pci_match(USHORT ven, USHORT dev, USHORT subven, USHORT subdev)
{
   (void)subven; (void)subdev;
   if (ven != 0x10EC || dev != 0x8723)
      return 0;
   g_devname = "Realtek RTL8723AE 802.11n PCIe (1x1)";
   g_bar_cfg = 0x18;                         /* BAR2: 16 KB MMIO                                        */
   g_bar_len = 0x00010000UL;
   g_hw_nss  = 1;
   return 1;
}

static void probe_cut(void)
{
   ULONG v;

   if (g_cut_known)
      return;
   if (bar_map() != 0)
      return;
   v = r23_r32(R23_SYS_CFG);
   if (v == 0xFFFFFFFFUL || v == 0UL)
      return;
   g_syscfg = v;
   /* B-cut: normal chip (TRP_VAUX_EN bit 18 == 0), UMC (VENDOR_ID bit 19 == 1), cut bits [15:12] == 1 */
   if (!(v & 0x00040000UL) && (v & 0x00080000UL) && ((v & 0x0000F000UL) == 0x00001000UL))
      g8723_bcut = 1;
   else
      g8723_bcut = 0;
   g_cut_known = 1;
}

static char *r8723_hw_name(void)    { return g_devname; }
static char *r8723_hw_fw_name(void)
{
   if (!g_cut_known)
      return "RTL8723B.FW / RTL8723A.FW (Linux rtlwifi/rtl8723fw_B.bin or rtl8723fw.bin)";
   return g8723_bcut ? "RTL8723B.FW (Linux rtlwifi/rtl8723fw_B.bin)"
                     : "RTL8723A.FW (Linux rtlwifi/rtl8723fw.bin)";
}

static USHORT r8723_boot_fw_files(const char **f1, const char **f2)
{
   *f1 = "RTL8723B.FW";
   *f2 = "RTL8723A.FW";
   return 2;                                    /* load both; cut is only known once BAR2 is mapped */
}

static int r8723_blob_matches_cut(BLOB *b)
{
   UCHAR h[2];

   if (!b->done || b->len < 64 || b->len > 0x6020UL)
      return 0;
   if (blob_read(b, 0UL, h, 2))
      return 0;
   if (h[1] != 0x23)
      return 0;
   return g8723_bcut ? (h[0] == 0x02) : (h[0] == 0x01);
}

static void r8723_select_fw(void)
{
   static BLOB tmp;

   if (r8723_blob_matches_cut(&g_fwblob))
      return;
   if (r8723_blob_matches_cut(&g_fwblob2)) {
      tmp = g_fwblob;
      g_fwblob = g_fwblob2;
      g_fwblob2 = tmp;
   }
}

/* RTL8723A firmware header: A-cut = 0x2301 (01 23), B-cut = 0x2302 (02 23).
 * When called for the active RTL8723AE card, match only the cut that fits the silicon so STARTUP.CMD
 * can safely copy both RTL8723A.FW and RTL8723B.FW; when called via hw_fw_is_other(), match either. */
static int r8723_hw_fw_is_mine(UCHAR FAR *h, USHORT n)
{
   if (n < 2)
      return 0;
   if (h[1] != 0x23 || (h[0] != 0x01 && h[0] != 0x02))
      return 0;
   if (g_pci_ven == 0x10EC && g_pci_dev == 0x8723) {
      probe_cut();
      if (g_cut_known)
         return g8723_bcut ? (h[0] == 0x02) : (h[0] == 0x01);
   }
   return 1;
}

/* ---- power sequences (rtl8723ae/pwrseq.h, PCIe entries) ------------------------------------------- */
#define PW_WRITE 1
#define PW_POLL  2
#define PW_DELAY 3
#define PW_END   4

typedef struct { USHORT off; UCHAR cmd, msk, val; } pw23_t;

/* RTL8723A_TRANS_CARDDIS_TO_CARDEMU + CARDEMU_TO_ACT (PCIe) */
static const pw23_t g_pwr_on[] = {
   {0x0005, PW_WRITE, 0x18, 0x00},           /* disable WL suspend                                      */
   {0x0301, PW_WRITE, 0xFF, 0x00},           /* PCIe DMA start                                          */
   {0x0005, PW_WRITE, 0x04, 0x00},           /* disable SW LPS 0x04[10]=0                               */
   {0x0006, PW_POLL,  0x02, 0x02},           /* wait power ready 0x04[17]=1                             */
   {0x0006, PW_WRITE, 0x01, 0x01},           /* release WLON reset 0x04[16]=1                           */
   {0x0005, PW_WRITE, 0x80, 0x00},           /* disable HWPDN 0x04[15]=0                                */
   {0x0005, PW_WRITE, 0x18, 0x00},           /* disable WL suspend                                      */
   {0x0005, PW_WRITE, 0x01, 0x01},           /* power-on state machine                                  */
   {0x0005, PW_POLL,  0x01, 0x00},           /* wait completion                                         */
   {0xFFFF, PW_END,   0x00, 0x00},
};

/* RTL8723A_TRANS_ACT_TO_LPS (PCIe) */
static const pw23_t g_pwr_lps[] = {
   {0x0301, PW_WRITE, 0xFF, 0xFF},           /* PCIe DMA stop                                           */
   {0x0522, PW_WRITE, 0xFF, 0x7F},           /* TX pause                                                */
   {0x05F8, PW_POLL,  0xFF, 0x00},
   {0x05F9, PW_POLL,  0xFF, 0x00},
   {0x05FA, PW_POLL,  0xFF, 0x00},
   {0x05FB, PW_POLL,  0xFF, 0x00},
   {0x0002, PW_WRITE, 0x01, 0x00},
   {0x0002, PW_DELAY, 0x01, 0x00},
   {0x0002, PW_WRITE, 0x02, 0x00},
   {0x0100, PW_WRITE, 0xFF, 0x3F},
   {0x0101, PW_WRITE, 0x02, 0x00},
   {0x0553, PW_WRITE, 0x20, 0x20},
   {0xFFFF, PW_END,   0x00, 0x00},
};

/* RTL8723A_TRANS_ACT_TO_CARDEMU + CARDEMU_TO_CARDDIS (PCIe) */
static const pw23_t g_pwr_off[] = {
   {0x001F, PW_WRITE, 0xFF, 0x00},           /* RF off                                                  */
   {0x004E, PW_WRITE, 0x80, 0x00},
   {0x0005, PW_WRITE, 0x02, 0x02},           /* card disable SM                                         */
   {0x0005, PW_POLL,  0x02, 0x00},
   {0x0005, PW_WRITE, 0x04, 0x04},           /* enable SW LPS                                           */
   {0xFFFF, PW_END,   0x00, 0x00},
};

static int pwr_run(const pw23_t *p)
{
   USHORT i, k;

   for (i = 0; p[i].cmd != PW_END; i++) {
      if (p[i].cmd == PW_WRITE) {
         UCHAR v = r23_r8(p[i].off);

         v = (UCHAR)((v & ~p[i].msk) | (p[i].val & p[i].msk));
         r23_w8(p[i].off, v);
      } else if (p[i].cmd == PW_POLL) {
         for (k = 0; k < 5000; k++) {
            if ((r23_r8(p[i].off) & p[i].msk) == (p[i].val & p[i].msk))
               break;
            dd_udelay(10);
         }
         if (k >= 5000) {
            g8723_pwr_fail = (USHORT)(i + 1);
            return -1;
         }
      } else if (p[i].cmd == PW_DELAY) {
         dd_udelay(p[i].msk);
      }
   }
   return 0;
}

static void fw_selfreset(void)
{
   USHORT i;

   r23_w8(R23_HMETFR + 3, 0x20);
   for (i = 0; i < 100; i++) {
      if (!(r23_r8(R23_SYS_FUNC_EN + 1) & 0x04))
         break;
      dd_udelay(50);
   }
   if (i >= 100)
      r23_w8(R23_SYS_FUNC_EN + 1, (UCHAR)(r23_r8(R23_SYS_FUNC_EN + 1) & ~0x04));
}

static void poweroff_adapter(void)
{
   UCHAR b;

   r23_w8(R23_RSV_CTRL, 0x00);
   pwr_run(g_pwr_lps);
   r23_w8(R23_RF_CTRL, 0x00);
   if (r23_r8(R23_MCUFWDL) & 0x80)
      fw_selfreset();
   r23_w8(R23_SYS_FUNC_EN + 1, (UCHAR)(r23_r8(R23_SYS_FUNC_EN + 1) & ~0x04));
   r23_w8(R23_MCUFWDL, 0x00);
   pwr_run(g_pwr_off);
   b = r23_r8(R23_RSV_CTRL + 1);
   r23_w8(R23_RSV_CTRL + 1, (UCHAR)(b & ~0x01));
   b = r23_r8(R23_RSV_CTRL + 1);
   r23_w8(R23_RSV_CTRL + 1, (UCHAR)(b | 0x01));
   r23_w8(R23_RSV_CTRL, 0x0E);
}

/* ---- LLT & MAC init (rtl8723ae/hw.c _rtl8723e_llt_table_init & _rtl8712e_init_mac) ---------------- */
static int llt_write(UCHAR addr, UCHAR data)
{
   USHORT k;

   r23_w32(R23_LLT_INIT, 0x40000000UL | ((ULONG)addr << 8) | (ULONG)data);
   for (k = 0; k < 200; k++) {
      if ((r23_r32(R23_LLT_INIT) & 0xC0000000UL) == 0UL)
         return 0;
      dd_udelay(5);
   }
   g8723_llt_fail = (USHORT)(addr + 1);
   return -1;
}

static int llt_init(void)
{
   USHORT i;
   const UCHAR bndy = 246;                   /* LLT_CONFIG == 5                                         */
   const UCHAR maxp = 255;

   r23_w8(R23_CR, 0x8B);
   r23_w16(R23_RQPN_NPQ, 0x0000);
   r23_w32(R23_RQPN, 0x80AC1C29UL);
   r23_w8(R23_RQPN_NPQ, 0x03);

   r23_w32(R23_TRXFF_BNDY, 0x27FF0000UL | (ULONG)bndy);
   r23_w8(R23_TDECTRL + 1, bndy);
   r23_w8(R23_BCNQ_BDNY, bndy);
   r23_w8(R23_MGQ_BDNY, bndy);
   r23_w8(0x045D, bndy);
   r23_w8(R23_PBP, 0x11);
   r23_w8(R23_RX_DRVINFO_SZ, 0x04);

   for (i = 0; i < bndy - 1; i++)
      if (llt_write((UCHAR)i, (UCHAR)(i + 1))) return -1;
   if (llt_write((UCHAR)(bndy - 1), 0xFF)) return -1;
   for (i = bndy; i < maxp; i++)
      if (llt_write((UCHAR)i, (UCHAR)(i + 1))) return -1;
   if (llt_write(maxp, bndy)) return -1;

   r23_w8(R23_CR, 0xFF);
   r23_w8(R23_RQPN + 3, (UCHAR)(r23_r8(R23_RQPN + 3) | 0x80));
   return 0;
}

static int init_mac(void)
{
   USHORT retry, w;
   UCHAR  b, mac_on;

   g8723_pwr_fail = 0;
   r23_w8(R23_RSV_CTRL, 0x00);
   mac_on = (UCHAR)(r23_r8(R23_CR) == 0xFF ? 1 : 0);

   if (pwr_run(g_pwr_on))
      return -1;

   r23_w8(R23_PCIE_CTRL_REG + 2, (UCHAR)(r23_r8(R23_PCIE_CTRL_REG + 2) | 0x10));
   r23_w8(0x0369, (UCHAR)(r23_r8(0x0369) | 0x80));

   /* ePHY reg 0x1E bit 4 = 1 via MDIO (rtl8723ae/hw.c lines 687-704) */
   for (retry = 0; retry < 100; retry++) {
      r23_w16(0x0358, 0x005E); dd_udelay(100);
      r23_w16(0x0356, 0xC280);
      r23_w16(0x0354, 0xC290);
      r23_w16(0x0358, 0x003E); dd_udelay(100);
      r23_w16(0x0358, 0x005E); dd_udelay(100);
      if (r23_r16(0x0356) == 0xC290)
         break;
   }

   r23_w16(R23_CR, 0x02FF);
   r23_w16(R23_CR + 1, 0x0006);

   if (!mac_on && llt_init())
      return -2;

   r23_w32(R23_HISR, 0xFFFFFFFFUL);
   r23_w8(R23_HISRE, 0xFF);
   r23_w16(R23_TRXFF_BNDY + 2, 0x27FF);

   w = (USHORT)((r23_r16(R23_TRXDMA_CTRL) & 0x000F) | 0xF771);
   r23_w16(R23_TRXDMA_CTRL, w);

   r23_w8(R23_FWHW_TXQ_CTRL + 1, 0x1F);
   r23_w32(R23_RCR, R23_RCR_SCAN);
   r23_w16(R23_RXFLTMAP2, 0xFFFF);
   r23_w32(R23_TCR, 0x00003100UL);           /* CFENDFORM | BIT(12) | BIT(13)                           */
   r23_w8(0x04D0, 0x00);

   r8723_trx_desa();
   r23_w8(R23_PCIE_CTRL_REG + 3, 0x74);
   r23_w32(R23_INT_MIG, 0UL);

   b = r23_r8(R23_APSD_CTRL);
   r23_w8(R23_APSD_CTRL, (UCHAR)(b & ~0x40));
   for (retry = 0; retry < 200; retry++) {
      if (!(r23_r8(R23_APSD_CTRL) & 0x80))
         break;
      dd_udelay(10);
   }
   r23_w32(R23_MCUTST_1, 0UL);
   return 0;
}

/* ---- 8051 firmware download (rtl8723com/fw_common.c) ---------------------------------------------- */
static int fw_download(void)
{
   static UCHAR hdr[32], pagebuf[4096];
   ULONG off, rem, page;
   USHORT i, sig;

   if (!r8723_blob_matches_cut(&g_fwblob))
      return -1;
   blob_read(&g_fwblob, 0, hdr, 32);
   sig = get16(hdr);
   if ((sig & 0xFFF0) != 0x2300)
      return -2;
   g8723_fw_ver = get16(hdr + 4);
   g8723_fw_sub = hdr[6];
   off = 32;
   rem = g_fwblob.len - 32;

   if (r23_r8(R23_MCUFWDL) & 0x80) {
      fw_selfreset();
      r23_w8(R23_MCUFWDL, 0x00);
   }

   g8723_fw_tries++;
   r23_w8(R23_SYS_FUNC_EN + 1, (UCHAR)(r23_r8(R23_SYS_FUNC_EN + 1) | 0x04));
   r23_w8(R23_MCUFWDL, (UCHAR)(r23_r8(R23_MCUFWDL) | 0x01));
   r23_w8(R23_MCUFWDL + 2, (UCHAR)(r23_r8(R23_MCUFWDL + 2) & 0xF7));

   for (page = 0; rem > 0; page++) {
      USHORT chunk = (USHORT)(rem > 4096UL ? 4096UL : rem);
      USHORT n4    = (USHORT)((chunk + 3) & ~3);

      r23_w8(R23_MCUFWDL + 2, (UCHAR)((r23_r8(R23_MCUFWDL + 2) & 0xF8) | (UCHAR)(page & 7)));
      fmemset(pagebuf, 0, n4);
      blob_read(&g_fwblob, off, pagebuf, chunk);
      for (i = 0; i < n4; i += 4)
         r23_w32((USHORT)(0x1000 + i), get32(pagebuf + i));
      off += chunk;
      rem -= chunk;
   }

   r23_w8(R23_MCUFWDL, (UCHAR)(r23_r8(R23_MCUFWDL) & 0xFE));
   r23_w8(R23_MCUFWDL + 1, 0x00);

   for (i = 0; i < 6000; i++) {
      g8723_mcufwdl = r23_r32(R23_MCUFWDL);
      if (g8723_mcufwdl & 0x00000004UL) {    /* FWDL_CHKSUM_RPT                                         */
         g8723_fw_chksum = 1;
         break;
      }
      dd_udelay(5);
   }
   if (!g8723_fw_chksum)
      return -3;

   g8723_mcufwdl = (r23_r32(R23_MCUFWDL) | 0x00000002UL) & ~0x00000040UL;
   r23_w32(R23_MCUFWDL, g8723_mcufwdl);

   for (i = 0; i < 200; i++) {
      g8723_mcufwdl = r23_r32(R23_MCUFWDL);
      if (g8723_mcufwdl & 0x00000040UL) {    /* WINTINI_RDY                                             */
         g8723_fw_ready = 1;
         return 0;
      }
      r8723_mdelay(5);
   }
   return -4;
}

static void hw_configure(void)
{
   r23_w8(R23_INIRTS_RATE_SEL, 0x08);
   r23_w8(R23_BWOPMODE, 0x04);               /* BW_OPMODE_20MHZ                                         */
   r23_w32(R23_RRSR, 0x0000015FUL);          /* CCK + OFDM basic rates                                  */
   r23_w8(R23_SLOT, 0x09);
   r23_w8(R23_AMPDU_MIN_SPACE, 0x00);
   r23_w16(R23_FWHW_TXQ_CTRL, 0x1F80);
   r23_w16(R23_RL, 0x0707);
   r23_w32(R23_BAR_MODE_CTRL, 0x02012802UL);
   r23_w8(R23_HWSEQ_CTRL, 0xFF);
   r23_w32(R23_DARFRC,     0x01000000UL);
   r23_w32(R23_DARFRC + 4, 0x07060504UL);
   r23_w32(R23_RARFRC,     0x01000000UL);
   r23_w32(R23_RARFRC + 4, 0x07060504UL);
   r23_w32(R23_AGGLEN_LMT, 0xB972A841UL);
   r23_w8(R23_ATIMWND, 0x02);
   r23_w8(R23_BCN_MAX_ERR, 0xFF);
   r23_w8(R23_BCN_CTRL, 0x1F);
   r23_w8(R23_TBTT_PROHIBIT + 1, 0xFF);
   r23_w8(R23_PIFS, 0x1C);
   r23_w8(R23_AGGR_BREAK_TIME, 0x16);
   r23_w16(R23_NAV_PROT_LEN, 0x0020);
   r23_w32(R23_FAST_EDCA_CTRL, 0x00086666UL);
   r23_w8(R23_ACKTO, 0x40);
   r23_w16(R23_SPEC_SIFS, 0x1010);
   r23_w16(R23_MAC_SPEC_SIFS, 0x1010);
   r23_w16(R23_SIFS_CTX, 0x1010);
   r23_w16(R23_SIFS_TRX, 0x1010);
   r23_w32(R23_MAR, 0xFFFFFFFFUL);
   r23_w32(R23_MAR + 4, 0xFFFFFFFFUL);
   r23_w32(0x0394, 0x00000001UL);
}

/* ---- hw_up / hw_down ------------------------------------------------------------------------------ */
static int r8723_hw_up(void)
{
   USHORT i;

   g_hw_ready  = 0;
   g_hw_failed = 0;
   g_was_on    = 0;
   g8723_pwr_fail = g8723_llt_fail = 0;
   g8723_fw_chksum = g8723_fw_ready = 0;

   g_hw_state = g8723_step = 1;
   if (!g_fwblob.done && !g_fwblob2.done) { g_hw_failed = 1; return -1; }

   g_hw_state = g8723_step = 2;
   pci_enable();

   g_hw_state = g8723_step = 3;
   if (bar_map() != 0) { dd_err("r8723 bar_map", g_bar0); g_hw_failed = 1; return -2; }

   g_hw_state = g8723_step = 4;
   if (r8723_trx_alloc() != 0) { dd_err("r8723 trx_alloc", 0); g_hw_failed = 1; return -3; }
   if (g_in_initdone && g_opt_f == 2) {
      g_boot_irq_pend = 1;
   } else {
      g_boot_irq_pend = 0;
      hook_init();
      if (irq_hook() != 0) {
         tstr("[r8723: no interrupt: polled]"); tnl();
      }
   }

   g_hw_state = g8723_step = 5;
   r8723_irq_disable();
   g_cut_known = 0;
   probe_cut();
   if (!g_cut_known) { dd_err("r8723 chip dead", r23_r32(R23_SYS_CFG)); g_hw_failed = 1; return -4; }
   r8723_select_fw();
   {
      UCHAR cr = r23_r8(R23_CR);

      g_was_on = (USHORT)(cr != 0x00 && cr != 0xEA);
      if (g_was_on) {
         poweroff_adapter();
         r8723_mdelay(10);
      }
   }

   g_hw_state = g8723_step = 6;
   r8723_trx_init();
   if (init_mac() != 0) {
      dd_err("r8723 init_mac", ((ULONG)g8723_pwr_fail << 16) | g8723_llt_fail);
      g_hw_failed = 1;
      return -5;
   }

   g_hw_state = g8723_step = 7;
   if (fw_download() != 0) { dd_err("r8723 fw_dl", g8723_mcufwdl); g_hw_failed = 1; return -6; }

   g_hw_state = g8723_step = 8;
   r8723_mac_tables();
   r23_w32(R23_RCR, R23_RCR_SCAN);

   g_hw_state = g8723_step = 9;
   r8723_bb_init();
   r8723_rf_init();
   hw_configure();

   g_hw_state = g8723_step = 10;
   r8723_efuse_load();
   if (g8723_ef_ok)
      os_adopt_hw_mac(g_hw_mac);
   for (i = 0; i < 6; i++)
      r23_w8((USHORT)(R23_MACID + i), g_mymac[i]);

   g_hw_state = g8723_step = 11;
   r8723_set_ant(g8723_ant);
   r8723_set_channel(1);
   g8723_curch = 1;
   r8723_iqk();
   r8723_lck();

   g_hw_state = g8723_step = 12;
   r8723_sta_reset();
   r8723_keys_reset(0);
   r23_w8(R23_MSR, (UCHAR)((r23_r8(R23_MSR) & 0xFC) | 0x02));
   r23_w8(R23_TXPAUSE, 0x00);
   r23_w32(R23_RCR, R23_RCR_SCAN);
   r23_w16(R23_RXFLTMAP0, 0xFFFF);
   r23_w16(R23_RXFLTMAP1, 0xFFFF);
   r23_w16(R23_RXFLTMAP2, 0xFFFF);

   g8723_trx_on = 1;
   if (!g_boot_irq_pend)
      r8723_irq_enable();
   g_hw_state = g8723_step = 0x64;
   g_hw_ready = 1;
   return 0;
}

static void r8723_hw_down(void)
{
   g_hw_ready   = 0;
   g8723_trx_on = 0;
   r8723_irq_disable();
   poweroff_adapter();
   g_hw_state = g8723_step = 0;
}

/* ---- status & debug commands ---------------------------------------------------------------------- */
static void r8723_hw_status(void (*ps)(const char *), void (*ph)(ULONG v, USHORT digits), void (*nl)(void))
{
   ps("R8723 step="); ph(g8723_step, 2); ps(" warm="); ph(g_was_on, 1);
   ps(" SYSCFG="); ph(g_syscfg, 8); ps(" cut="); ps(g8723_bcut ? "B" : "A");
   ps(" pwrfail="); ph(g8723_pwr_fail, 2); ps(" lltfail="); ph(g8723_llt_fail, 3); nl();

   ps("FW ver="); ph(g8723_fw_ver, 4); ps(" sub="); ph(g8723_fw_sub, 2);
   ps(" tries="); ph(g8723_fw_tries, 2); ps(" chksum="); ph(g8723_fw_chksum, 1);
   ps(" ready="); ph(g8723_fw_ready, 1); ps(" MCUFWDL="); ph(g8723_mcufwdl, 8); nl();

   ps("EFUSE ok="); ph(g8723_ef_ok, 1); ps(" used="); ph(g8723_ef_used, 3);
   ps(" regd="); ph(g8723_regd, 2); ps(" thermal="); ph(g8723_thermal, 2);
   ps(" ant="); ph(g8723_ant, 1); nl();

   ps("PHY ch="); ph(g8723_channel, 2); ps(" igi="); ph(g8723_igi, 2);
   ps(" iqk_ok="); ph(g8723_iqk_ok, 2); ps(" cckhp="); ph(g8723_cck_hipwr, 1); nl();

   if (g_nbarsel) {
      ps("REGS CR="); ph(r23_r16(R23_CR), 4); ps(" RCR="); ph(r23_r32(R23_RCR), 8);
      ps(" HIMR="); ph(r23_r32(R23_HIMR), 8); ps(" HISR="); ph(r23_r32(R23_HISR), 8);
      ps(" SECCFG="); ph(r23_r8(R23_SECCFG), 2); ps(" APS="); ph(r23_r32(R23_APS_FSMCO), 8); nl();
   }

   ps("TRX rxi="); ph(r8723_trx_state(0), 2); ps(" be="); ph(r8723_trx_state(1), 2);
   ps(" mg="); ph(r8723_trx_state(2), 2); ps(" svc="); ph(g8723_svc_runs, 4);
   ps(" lastisr="); ph(g8723_hisr_last, 8); nl();

   ps("RX frames="); ph(g8723_rx_frames, 4); ps(" crc="); ph(g8723_rx_crc, 4);
   ps(" rdu="); ph(g8723_rx_rdu, 4); ps(" big="); ph(g8723_rx_big, 4);
   ps(" fovw="); ph(g8723_rx_fovw, 4); ps(" rate="); ph(g8723_rx_rate, 2); nl();

   ps("TX be="); ph(g8723_tx_ok[0], 4); ps(" mg="); ph(g8723_tx_ok[1], 4);
   ps(" full="); ph(g8723_tx_full[0], 4); ps(","); ph(g8723_tx_full[1], 4);
   ps(" fovw="); ph(g8723_tx_fovw, 4); ps(" keys="); ph(g8723_keys_p, 2);
   ps("/"); ph(g8723_keys_g, 2); ps(" scans="); ph(g8723_scan_n, 4); nl();
}

static ULONG hexp(const char **pp)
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

static int r8723_hw_cmd(char *c)
{
   const char *p;

   if (c[0] == 'r' && c[1] == '1' && c[2] == ' ') {
      if (bar_map() == 0) {
         p = c + 3;
         { ULONG a = hexp(&p); tstr("[r1 "); th16((USHORT)a); tcom('='); th8(r23_r8(a)); tcom(']'); tnl(); }
      }
      return 1;
   }
   if (c[0] == 'w' && (c[1] == '1' || c[1] == '2' || c[1] == '4') && c[2] == ' ') {
      if (bar_map() == 0) {
         ULONG a, v;
         p = c + 3; a = hexp(&p); v = hexp(&p);
         if      (c[1] == '1') r23_w8(a, v);
         else if (c[1] == '2') r23_w16(a, v);
         else                  r23_w32(a, v);
      }
      return 1;
   }
   if (c[0] == 'r' && c[1] == 'f' && c[2] == ' ') {
      if (g_hw_ready) {
         ULONG a, v;
         p = c + 3; a = hexp(&p);
         while (*p == ' ') p++;
         if (*p) { v = hexp(&p); r8723_rf_write((UCHAR)a, v); }
         tstr("[rf "); th8((UCHAR)a); tcom('='); th32(r8723_rf_read((UCHAR)a)); tcom(']'); tnl();
      }
      return 1;
   }
   if (c[0] == 'c' && c[1] == 'h' && c[2] == ' ') {
      if (g_hw_ready && !g_joined) {
         p = c + 3;
         { UCHAR ch = (UCHAR)hexp(&p); r8723_set_channel(ch); g8723_curch = ch; }
      }
      return 1;
   }
   if (c[0] == 'a' && c[1] == 'n' && c[2] == 't') {
      if (g_hw_ready) {
         p = c + 3;
         r8723_set_ant((UCHAR)(hexp(&p) ? 1 : 0));
      }
      return 1;
   }
   if (c[0] == 'd' && c[1] == 'i' && c[2] == 'g') {
      p = c + 3;
      { ULONG v = hexp(&p); if (v == 0) g8723_dig_auto = 1; else { g8723_dig_auto = 0; r8723_dig_set((UCHAR)v); } }
      return 1;
   }
   if (c[0] == 'r' && c[1] == 'a' && c[2] == 't' && c[3] == 'e') {
      p = c + 4;
      { ULONG v = hexp(&p); if (v == 0xFF) g8723_txrate_auto = 1; else { g8723_txrate_auto = 0; g8723_txrate = (UCHAR)v; } }
      return 1;
   }
   if (c[0] == 'c' && c[1] == 't' && c[2] == 'l') {
      p = c + 3; g8723_ctlrate = (UCHAR)hexp(&p); return 1;
   }
   if (c[0] == 'i' && c[1] == 'q' && c[2] == 'k') {
      if (g_hw_ready) r8723_iqk();
      return 1;
   }
   if (c[0] == 'l' && c[1] == 'c' && c[2] == 'k') {
      if (g_hw_ready) r8723_lck();
      return 1;
   }
   if (c[0] == 'd' && c[1] == 'o' && c[2] == 'w' && c[3] == 'n') {
      r8723_hw_down(); return 1;
   }
   return 0;
}

const hw_ops_t g_r8723_ops = {
   r8723_hw_pci_match,
   r8723_hw_name,
   r8723_hw_fw_name,
   r8723_boot_fw_files,
   r8723_hw_fw_is_mine,
   r8723_hw_up,
   r8723_hw_down,
   r8723_hw_service,
   r8723_hw_wait,
   r8723_hw_irq,
   r8723_hw_hook,
   r8723_irq_enable,
   r8723_hw_status,
   r8723_hw_cmd,
   r8723_hw_scan,
   r8723_hw_chan_vht80,
   r8723_hw_chan_ht40,
   r8723_hw_join_prepare,
   r8723_hw_join_complete,
   r8723_hw_leave,
   r8723_hw_mgmt_tx,
   r8723_hw_key_set,
   r8723_hw_key_clear,
   r8723_hw_data_tx,
   r8723_tx_room,
};
