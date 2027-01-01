/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8192s_hal.c - RTL8191SE / RTL8192SE bring-up: PCI match (BAR1), power/clock init, TXCMD-ring
 * firmware download (IMEM / EMEM / DMEM), MAC/PHY/RF bring-up, hw_up / hw_down, status & debug commands.
 *
 * Ported from Linux rtlwifi rtl8192se/{hw.c,fw.c,sw.c,phy.c}
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8192s.h"

#define FW_HDR_SIZE           80
#define FW_HDR_PRIV_OFF       32
#define FW_HDR_PRIV_LEN       48
#define FW_MAX_SECT           65280UL        /* MAX_FIRMWARE_CODE_SIZE = 0xFF00                         */
#define FW_CHUNK_FALLBACK     4096UL

UCHAR  g92s_cut = R92S_CUT_B;
USHORT g92s_step, g92s_fw_ver, g92s_fw_rawver, g92s_fw_stage;
static UCHAR  g_fw_tcr;
static USHORT g_sysclk_fail;
static UCHAR  g_first_init = 1;

/* ---- device table --------------------------------------------------------------------------------- */
static char *g_devname = "no Realtek RTL8191SE/RTL8192SE adapter";

static int r8192s_hw_pci_match(USHORT ven, USHORT dev, USHORT subven, USHORT subdev)
{
   (void)subven; (void)subdev;
   if (ven != 0x10EC)
      return 0;
   if (dev == 0x8171)      g_devname = "Realtek RTL8191SEvA 802.11n PCIe";
   else if (dev == 0x8172) g_devname = "Realtek RTL8191SEvB 802.11n PCIe";
   else if (dev == 0x8173) g_devname = "Realtek RTL8192SE 802.11n PCIe";
   else if (dev == 0x8174) g_devname = "Realtek RTL8192SE 802.11n PCIe";
   else if (dev == 0x8192) g_devname = "Realtek RTL8192SE 802.11n PCIe";
   else return 0;

   /* RTL8191SE / RTL8192SE expose I/O at BAR0 (0x10) and 16 KB MMIO registers at BAR1 (0x14). */
   g_bar_cfg = 0x14;
   g_bar_len = 0x00004000UL;
   g_hw_nss  = (UCHAR)((dev == 0x8171 || dev == 0x8172) ? 1 : 2);
   return 1;
}

static char *r8192s_hw_name(void)    { return g_devname; }
static char *r8192s_hw_fw_name(void) { return "RTL8192S.FW (Linux rtlwifi/rtl8192sefw.bin)"; }

static USHORT r8192s_boot_fw_files(const char **f1, const char **f2)
{
   *f1 = "RTL8192S.FW";
   *f2 = NULL;
   return 0;
}

/* RTL8192SE firmware header starts with 16-bit LE signature 0x8192 (bytes 92 81). */
static int r8192s_hw_fw_is_mine(UCHAR FAR *h, USHORT n)
{
   return (n >= 4 && h[0] == 0x92 && h[1] == 0x81) ? 1 : 0;
}

/* ---- PCI config fixups (rtlwifi/pci.c + rtl8192se/hw.c) ------------------------------------------- */
static void pci_fixup_92s(void)
{
   ULONG  v;
   USHORT cmd;

   /* Disable Clk Request (cfg 0x81 = 0) */
   v = pci_cfg_rd32(0x80);
   pci_cfg_wr32(0x80, v & 0xFFFF00FFUL);

   /* Leave D3 mode (cfg 0x44 = 0) and clear PCI retry timeout (cfg 0x41 = 0) */
   v = pci_cfg_rd32(0x44);
   pci_cfg_wr32(0x44, v & 0xFFFFFF00UL);
   v = pci_cfg_rd32(0x40);
   if (v & 0x0000FF00UL)
      pci_cfg_wr32(0x40, v & 0xFFFF00FFUL);

   /* Enable I/O + Memory + BusMaster and clear INTXDIS */
   cmd = pci_cfg_rd16(0x04);
   cmd |= 0x0007;
   cmd &= ~0x0400;
   pci_cfg_wr16(0x04, cmd);
}

/* ---- System clock / MAC init (rtl8192se/hw.c) ----------------------------------------------------- */
static int hal_set_sysclk(UCHAR data)
{
   USHORT i;
   UCHAR  v;
   int    ok;

   r92s_w8(R92S_SYS_CLKR + 1, data);
   dd_udelay(400);
   v  = r92s_r8(R92S_SYS_CLKR + 1);
   ok = ((v & 0x80) == (data & 0x80));

   if (!(data & 0xC0)) {
      ok = 0;
      for (i = 0; i < 100; i++) {
         v = r92s_r8(R92S_SYS_CLKR + 1);
         if (v & 0x40) {
            ok = 1;
            break;
         }
         dd_udelay(10);
      }
   }
   if (!ok)
      g_sysclk_fail++;
   return ok;
}

static void gpio_bit3_input(void)
{
   UCHAR b;

   r92s_w8(R92S_MAC_PINMUX_CFG, 0x08);       /* GPIOMUX_EN | GPIOSEL_GPIO                               */
   b = r92s_r8(R92S_GPIO_IO_SEL);
   r92s_w8(R92S_GPIO_IO_SEL, (UCHAR)(b & 0xF7));
}

static int macconfig_before_fwdownload(void)
{
   USHORT i, w;
   UCHAR  b;

   if (g_first_init) {
      /* Reset PCIe digital */
      b = (UCHAR)(r92s_r8(R92S_SYS_FUNC_EN + 1) & 0xFE);
      r92s_w8(R92S_SYS_FUNC_EN + 1, b);
      dd_udelay(1);
      r92s_w8(R92S_SYS_FUNC_EN + 1, (UCHAR)(b | 0x01));
      g_first_init = 0;
   }

   /* Switch to SW IO control */
   b = r92s_r8(R92S_SYS_CLKR + 1);
   if (b & 0x80) {
      b = (UCHAR)(b & ~0xC0);
      if (!hal_set_sysclk(b))
         return -1;
   }

   r92s_w8(R92S_AFE_PLL_CTRL, 0x00);
   dd_udelay(50);
   r92s_w8(R92S_LDOA15_CTRL, 0x34);
   dd_udelay(50);
   r92s_w8(R92S_PCI_RPWM, 0x00);

   /* Reset MAC-IO, CPU, and Core Digital (bits 10, 11, 15) */
   b = (UCHAR)(r92s_r8(R92S_SYS_FUNC_EN + 1) & 0x73);
   r92s_w8(R92S_SYS_FUNC_EN + 1, b);
   r92s_mdelay(1);

   r92s_w8(R92S_CMDR, 0x00);
   r92s_w8(R92S_TCR,  0x00);

   b = r92s_r8(0x0562);
   r92s_w8(0x0562, (UCHAR)(b | 0x08));
   r92s_w8(0x0562, (UCHAR)(b & ~0x08));

   /* Enable AFE clock source */
   b = r92s_r8(R92S_AFE_XTAL_CTRL);
   r92s_w8(R92S_AFE_XTAL_CTRL, (UCHAR)(b | 0x01));
   r92s_mdelay(2);
   b = r92s_r8(R92S_AFE_XTAL_CTRL + 1);
   r92s_w8(R92S_AFE_XTAL_CTRL + 1, (UCHAR)(b & 0xFB));

   /* Enable AFE Bandgap & Mbias */
   b = r92s_r8(R92S_AFE_MISC);
   r92s_w8(R92S_AFE_MISC, (UCHAR)(b | 0x01));
   r92s_mdelay(1);
   b = r92s_r8(R92S_AFE_MISC);
   r92s_w8(R92S_AFE_MISC, (UCHAR)(b | 0x02));
   r92s_mdelay(1);

   /* Enable LDOA15 */
   b = r92s_r8(R92S_LDOA15_CTRL);
   r92s_w8(R92S_LDOA15_CTRL, (UCHAR)(b | 0x01));

   /* Retention isolation & warm-reboot fix */
   w = r92s_r16(R92S_SYS_ISO_CTRL);
   r92s_w16(R92S_SYS_ISO_CTRL, (USHORT)(w | 0x0800));
   w = r92s_r16(R92S_SYS_FUNC_EN);
   r92s_w16(R92S_SYS_FUNC_EN, (USHORT)(w | 0x2000));
   r92s_w8(R92S_SYS_ISO_CTRL + 1, 0x68);

   /* Enable AFE PLL + divider reset */
   dd_udelay(200);
   b = r92s_r8(R92S_AFE_PLL_CTRL);
   r92s_w8(R92S_AFE_PLL_CTRL, (UCHAR)(b | 0x11));
   dd_udelay(100);
   r92s_w8(R92S_AFE_PLL_CTRL, (UCHAR)(b | 0x51));
   dd_udelay(10);
   r92s_w8(R92S_AFE_PLL_CTRL, (UCHAR)(b | 0x11));
   dd_udelay(10);

   /* Enable MAC 80 MHz clock & release AFE/MD isolation */
   b = r92s_r8(R92S_AFE_PLL_CTRL + 1);
   r92s_w8(R92S_AFE_PLL_CTRL + 1, (UCHAR)(b | 0x01));
   r92s_mdelay(1);
   r92s_w8(R92S_SYS_ISO_CTRL, 0xA6);

   /* Enable MAC clock, Core digital, and REG_EN */
   w = r92s_r16(R92S_SYS_CLKR);
   r92s_w16(R92S_SYS_CLKR, (USHORT)(w | 0x1800));
   w = r92s_r16(R92S_SYS_FUNC_EN);
   r92s_w16(R92S_SYS_FUNC_EN, (USHORT)(w | 0x0800));
   b = r92s_r8(R92S_SYS_FUNC_EN + 1);
   r92s_w8(R92S_SYS_FUNC_EN + 1, (UCHAR)(b & ~0x80));
   r92s_w16(R92S_SYS_FUNC_EN, (USHORT)(w | 0x8800));

   /* Switch control path to FW/HW */
   w = r92s_r16(R92S_SYS_CLKR);
   r92s_w16(R92S_SYS_CLKR, (USHORT)(w & ~0x0004));
   b = (UCHAR)((r92s_r8(R92S_SYS_CLKR + 1) | 0x80) & ~0x40);
   if (!hal_set_sysclk(b))
      return -2;

   r92s_w16(R92S_CMDR, 0x07FC);

   /* Temporary MAC register setup required before IMEM DMA download */
   r92s_w8(0x0006, 0x30);
   r92s_w8(0x0049, 0xF0);
   r92s_w8(0x004B, 0x81);
   r92s_w8(R92S_PBP, 0x21);
   r92s_w8(0x00DC, 0xFF);
   r92s_w8(0x00DD, 0xFF);
   r92s_w8(0x00DE, 0xFF);
   r92s_w8(0x00DF, 0xFF);
   r92s_w8(0x011A, 0x00);
   r92s_w8(0x011B, 0x00);
   for (i = 0; i < 32; i++)
      r92s_w8((USHORT)(R92S_INIMCS_SEL + i), 0x1B);
   r92s_w8(R92S_CFEND_TH, 0xFF);
   r92s_w8(R92S_PCIF, 0x22);
   r92s_w8(0x0560, 0x00);
   r92s_w8(R92S_DBG_PORT, 0x91);

   r8192s_trx_desa();
   r92s_w16(R92S_CMDR, 0x37FC);

   /* Ensure TxDMA is ready before firmware download */
   for (i = 0; i < 20; i++) {
      if ((r92s_r8(R92S_TCR) & R92S_TXDMA_INIT_VAL) == R92S_TXDMA_INIT_VAL)
         break;
      dd_udelay(5);
   }
   if (i >= 20) {
      b = r92s_r8(R92S_CMDR);
      r92s_w8(R92S_CMDR, (UCHAR)(b & ~0x10));
      dd_udelay(2);
      r92s_w8(R92S_CMDR, (UCHAR)(b | 0x10));
   }
   return 0;
}

/* ---- Firmware download over TXCMD ring (rtl8192se/fw.c) ------------------------------------------- */
static void fw_set_rqpn(void)
{
   r92s_w32(R92S_RQPN,     0xFFFFFFFFUL);
   r92s_w32(R92S_RQPN + 4, 0xFFFFFFFFUL);
   r92s_w8(R92S_RQPN + 8,  0xFF);
   r92s_w8(R92S_RQPN + 11, 0x80);
}

static int fw_enable_cpu(void)
{
   USHORT i, w;
   UCHAR  b, st = 0;

   fw_set_rqpn();
   b = r92s_r8(R92S_SYS_CLKR);
   r92s_w8(R92S_SYS_CLKR, (UCHAR)(b | 0x04));        /* SYS_CPU_CLKSEL                                  */
   w = r92s_r16(R92S_SYS_FUNC_EN);
   r92s_w16(R92S_SYS_FUNC_EN, (USHORT)(w | 0x0400)); /* FEN_CPUEN                                       */

   for (i = 0; i < 200; i++) {
      st = r92s_r8(R92S_TCR);
      if (st & R92S_IMEM_RDY) {
         g_fw_tcr = st;
         return 0;
      }
      dd_udelay(100);
   }
   g_fw_tcr = st;
   return -1;
}

static int fw_send_blob(DMA *buf, ULONG blob_off, ULONG len, const UCHAR *direct)
{
   ULONG done = 0;

   fw_set_rqpn();
   if (len == 0 || len >= FW_MAX_SECT)
      return -1;

   /* Prefer single-descriptor transfer (matching Linux) when the 64 KB DMA buffer is available */
   if (buf->va && len <= 65536UL) {
      if (direct)
         fmemcpy(buf->va, (UCHAR *)direct, (USHORT)len);
      else if (blob_read(&g_fwblob, blob_off, buf->va, (USHORT)len))
         return -2;
      if (r8192s_tx_fw_chunk(buf->phys, (USHORT)len, 1))
         return -3;
      r92s_w8(R92S_TP_POLL, (UCHAR)R92S_TPPOLL_CQ);
      return 0;
   }

   /* Fallback: 4 KB chunked DMA if a 64 KB contiguous buffer was unavailable */
   while (done < len) {
      DMA   seg;
      ULONG rem = len - done;
      USHORT n  = (USHORT)(rem > FW_CHUNK_FALLBACK ? FW_CHUNK_FALLBACK : rem);
      UCHAR last = (UCHAR)(done + n >= len ? 1 : 0);

      if (dma_big_alloc(FW_CHUNK_FALLBACK, 4096, &seg))
         return -4;
      if (direct)
         fmemcpy(seg.va, (UCHAR *)(direct + done), n);
      else if (blob_read(&g_fwblob, blob_off + done, seg.va, n)) {
         dma_big_free(&seg);
         return -5;
      }
      if (r8192s_tx_fw_chunk(seg.phys, n, last)) {
         dma_big_free(&seg);
         return -6;
      }
      r92s_w8(R92S_TP_POLL, (UCHAR)R92S_TPPOLL_CQ);
      r92s_mdelay(2);
      dma_big_free(&seg);
      done += n;
   }
   return 0;
}

static int fw_download(void)
{
   static UCHAR hdr[FW_HDR_SIZE];
   ULONG  imem_len, sram_len;
   USHORT sig, i;
   UCHAR  st = 0;
   DMA    fwbuf;
   int    rc = -1;

   g92s_fw_stage = 0;
   g_fw_tcr = 0;
   fwbuf.va = NULL;
   fwbuf.phys = 0;

   if (!g_fwblob.done || g_fwblob.len < FW_HDR_SIZE + 64UL)
      return -1;
   if (blob_read(&g_fwblob, 0UL, hdr, FW_HDR_SIZE))
      return -2;
   sig = get16(hdr);
   if (sig != 0x8192)
      return -3;

   g92s_fw_rawver = get16(hdr + 2);
   g92s_fw_ver    = (USHORT)(g92s_fw_rawver & 0xFF);
   imem_len       = get32(hdr + 8);
   sram_len       = get32(hdr + 12);
   if (!imem_len || imem_len >= FW_MAX_SECT || !sram_len || sram_len >= FW_MAX_SECT)
      return -4;
   if ((ULONG)FW_HDR_SIZE + imem_len + sram_len > g_fwblob.len)
      return -5;

   /* Temporary 64 KB contiguous buffer reused for IMEM, EMEM, and DMEM */
   (void)dma_big_alloc(65536UL, 4096, &fwbuf);

   /* 1. IMEM */
   g92s_fw_stage = 1;
   if (fw_send_blob(&fwbuf, FW_HDR_SIZE, imem_len, NULL)) { rc = -6; goto out; }
   for (i = 0; i < 2000; i++) {
      st = r92s_r8(R92S_TCR);
      if (st & R92S_IMEM_CODE_DONE)
         break;
      dd_udelay(5);
   }
   g_fw_tcr = st;
   if (i >= 2000 || !(st & R92S_IMEM_CHK_RPT)) { rc = -7; goto out; }

   /* 2. EMEM (SRAM) + enable CPU */
   g92s_fw_stage = 2;
   if (fw_send_blob(&fwbuf, (ULONG)FW_HDR_SIZE + imem_len, sram_len, NULL)) { rc = -8; goto out; }
   for (i = 0; i < 2000; i++) {
      st = r92s_r8(R92S_TCR);
      if (st & R92S_EMEM_CODE_DONE)
         break;
      dd_udelay(5);
   }
   g_fw_tcr = st;
   if (i >= 2000 || !(st & R92S_EMEM_CHK_RPT)) { rc = -9; goto out; }
   if (fw_enable_cpu()) { rc = -10; goto out; }

   /* 3. DMEM (48-byte fw_priv with hci_sel = PCIe and rf_config updated) */
   g92s_fw_stage = 3;
   hdr[FW_HDR_PRIV_OFF + 2] = 0x01;          /* hci_sel = 1 (PCIe)                                      */
   if      (g92s_rf_type == R92S_RF_1T1R) hdr[FW_HDR_PRIV_OFF + 6] = 0x11;
   else if (g92s_rf_type == R92S_RF_1T2R) hdr[FW_HDR_PRIV_OFF + 6] = 0x12;
   else                                   hdr[FW_HDR_PRIV_OFF + 6] = 0x22;

   if (fw_send_blob(&fwbuf, 0UL, FW_HDR_PRIV_LEN, hdr + FW_HDR_PRIV_OFF)) { rc = -11; goto out; }
   for (i = 0; i < 2000; i++) {
      st = r92s_r8(R92S_TCR);
      if (st & R92S_DMEM_CODE_DONE)
         break;
      dd_udelay(5);
   }
   g_fw_tcr = st;
   if (i >= 2000 || !(st & R92S_DMEM_CODE_DONE)) { rc = -12; goto out; }

   for (i = 0; i < 2000; i++) {
      st = r92s_r8(R92S_TCR);
      if (st & R92S_FWRDY)
         break;
      dd_udelay(40);
   }
   g_fw_tcr = st;
   if (i >= 2000 || (st & R92S_LOAD_FW_READY) != R92S_LOAD_FW_READY) { rc = -13; goto out; }

   /* Clear TCR_ICV, set normal loopback mode */
   r92s_w32(R92S_TCR, r92s_r32(R92S_TCR) & ~0x00080000UL);
   r92s_w8(R92S_LBKMD_SEL, 0x00);
   g92s_fw_stage = 4;
   rc = 0;
out:
   dma_big_free(&fwbuf);
   return rc;
}

static void fw_chk_iodone(void)
{
   USHORT i;

   for (i = 0; i < 10000; i++) {
      dd_udelay(10);
      if (r92s_r32(R92S_WFM5) == 0UL)
         break;
   }
}

static void macconfig_after_fwdownload(void)
{
   USHORT i;
   UCHAR  b;

   r92s_w16(R92S_CMDR, 0x37FC);
   r92s_w32(R92S_TCR, r92s_r32(R92S_TCR) | 0x00800000UL); /* TXDMAPRE2FULL                             */
   r92s_w32(R92S_RCR, R92S_RCR_SCAN);

   r92s_w16(R92S_SIFS_CCK,  0x0A0A);
   r92s_w16(R92S_SIFS_OFDM, 0x1010);
   r92s_w8(R92S_ACK_TIMEOUT, 0x40);
   r92s_w16(R92S_BCN_INTERVAL, 100);
   r92s_w16(R92S_ATIMWND, 2);

   b = r92s_r8(R92S_RXDMA);
   r92s_w8(R92S_RXDMA, (UCHAR)(b | 0x40));

   r92s_w8(R92S_RRSR,     (UCHAR)(g92s_cut == R92S_CUT_A ? 0xF0 : 0xFF));
   r92s_w8(R92S_RRSR + 1, 0x01);
   r92s_w8(R92S_RRSR + 2, 0x00);
   if (g92s_cut == R92S_CUT_A) {
      for (i = 0; i < 8; i++)
         r92s_w32((USHORT)(R92S_ARFR0 + i * 4), 0x1F0FF0F0UL);
   }

   r92s_w8(R92S_AGGLEN_LMT_H,     0x0F);
   r92s_w16(R92S_AGGLEN_LMT_L,     0x7442);
   r92s_w16(R92S_AGGLEN_LMT_L + 2, 0xDDD7);
   r92s_w16(R92S_AGGLEN_LMT_L + 4, 0xD772);
   r92s_w16(R92S_AGGLEN_LMT_L + 6, 0xFFFD);

   r92s_w32(R92S_DARFRC,     0x04010000UL);
   r92s_w32(R92S_DARFRC + 4, 0x09070605UL);
   r92s_w32(R92S_RARFRC,     0x04010000UL);
   r92s_w32(R92S_RARFRC + 4, 0x09070605UL);

   r92s_w16(R92S_SG_RATE, 0xFFFF);
   r92s_w16(R92S_NAV_PROT_LEN, 0x0080);
   r92s_w8(R92S_CFEND_TH, 0xFF);
   r92s_w8(R92S_AMPDU_MIN_SPACE, 0x07);
   r92s_w8(R92S_TXOP_STALL_CTRL, 0x00);
   r92s_w8(R92S_RXDRVINFO_SZ, 4);

   if (g92s_ef_autoload) {
      b = r92s_r8(R92S_SYS_ISO_CTRL + 1);
      r92s_w8(R92S_SYS_ISO_CTRL + 1, (UCHAR)(b & 0xFE));
      r92s_w8(R92S_EFUSE_CTRL + 3, 0x72);
   }
}

static void hw_configure(void)
{
   UCHAR tmp;
   ULONG rrsr;

   tmp  = r92s_r8(R92S_INIRTSMCS_SEL);
   rrsr = ((0x00000FFFUL) << 8) | (ULONG)tmp;
   r92s_w32(R92S_INIRTSMCS_SEL, rrsr);
   r92s_w8(R92S_BW_OPMODE, 0x04);            /* BW_OPMODE_20MHZ                                         */
   r92s_w16(R92S_RETRY_LIMIT, 0x3030);
   r92s_w8(R92S_MLT, 0x8F);
   r92s_w8(R92S_AMPDU_MIN_SPACE, (UCHAR)((g92s_rf_type == R92S_RF_2T2R ? 0x13 : 0x0A) << 3));
}

static void phy_set_rfhalt(void)
{
   UCHAR b;

   r92s_w8(0x0560, 0x00);
   b = r92s_r8(R92S_LDOV12D_CTRL);
   r92s_w8(R92S_LDOV12D_CTRL, (UCHAR)(b | 0x01));
   r92s_w8(R92S_SPS1_CTRL, 0x00);
   r92s_w8(R92S_TXPAUSE, 0xFF);
   r92s_w16(R92S_CMDR, 0x57FC);
   dd_udelay(100);
   r92s_w16(R92S_CMDR, 0x77FC);
   r92s_w8(R92S_PHY_CCA, 0x00);
   dd_udelay(10);
   r92s_w16(R92S_CMDR, 0x37FC);
   dd_udelay(10);
   r92s_w16(R92S_CMDR, 0x77FC);
   dd_udelay(10);
   r92s_w16(R92S_CMDR, 0x57FC);
   r92s_w16(R92S_CMDR, 0x0000);

   b = r92s_r8(R92S_SYS_CLKR + 1);
   if (b & 0x80)
      hal_set_sysclk((UCHAR)(b & ~0xC0));

   r92s_w8(0x0003, 0xF9);
   r92s_w8(R92S_SYS_CLKR + 1, 0x70);
   r92s_w8(R92S_AFE_PLL_CTRL + 1, 0x68);
   r92s_w8(R92S_AFE_PLL_CTRL, 0x00);
   r92s_w8(R92S_LDOA15_CTRL, 0x34);
   r92s_w8(R92S_AFE_XTAL_CTRL, 0x0E);
}

/* ---- hw_up / hw_down ------------------------------------------------------------------------------ */
static int r8192s_hw_up(void)
{
   USHORT i;
   UCHAR  b;

   g_hw_ready  = 0;
   g_hw_failed = 0;
   g_sysclk_fail = 0;

   g_hw_state = g92s_step = 1;
   if (!g_fwblob.done) { g_hw_failed = 1; return -1; }

   g_hw_state = g92s_step = 2;
   pci_enable();
   pci_fixup_92s();

   g_hw_state = g92s_step = 3;
   if (bar_map() != 0) { dd_err("r8192s bar_map", g_bar0); g_hw_failed = 1; return -2; }

   g_hw_state = g92s_step = 4;
   if (r8192s_trx_alloc() != 0) { dd_err("r8192s trx_alloc", 0); g_hw_failed = 1; return -3; }
   if (g_in_initdone && g_opt_f == 2) {
      g_boot_irq_pend = 1;
   } else {
      g_boot_irq_pend = 0;
      hook_init();
      if (irq_hook() != 0) {
         tstr("[r8192s: no interrupt: polled]"); tnl();
      }
   }

   g_hw_state = g92s_step = 5;
   r8192s_irq_disable();
   if (r92s_r32(R92S_PMC_FSM) == 0xFFFFFFFFUL) {
      dd_err("r8192s chip dead", 0xFFFFFFFFUL);
      g_hw_failed = 1;
      return -4;
   }

   /* Read eFuse before firmware download so rf_config & MAC are known (matches Linux rtl_pci_probe) */
   r8192s_efuse_load();
   g_hw_nss = (UCHAR)(g92s_rf_type == R92S_RF_2T2R ? 2 : 1);
   if (g92s_ef_ok)
      os_adopt_hw_mac(g_hw_mac);

   g_hw_state = g92s_step = 6;
   r8192s_trx_init();
   if (macconfig_before_fwdownload() != 0) {
      dd_err("r8192s mac_pre", g_sysclk_fail);
      g_hw_failed = 1;
      return -5;
   }
   g92s_cut = (UCHAR)((r92s_r32(R92S_PMC_FSM) >> 16) & 0x0FUL);
   gpio_bit3_input();

   g_hw_state = g92s_step = 7;
   {
      int frc = fw_download();

      if (frc != 0) {
         dd_err("r8192s fw_dl", ((ULONG)(USHORT)(-frc) << 16) | ((ULONG)g92s_fw_stage << 8) | g_fw_tcr);
         g_hw_failed = 1;
         return -6;
      }
   }

   g_hw_state = g92s_step = 8;
   macconfig_after_fwdownload();
   r8192s_mac_tables();
   /* Overwrite RCR after mac_tables (mac_2t_array sets APP_FCS & AICV); keep APP_MIC | APP_ICV */
   r92s_w32(R92S_RCR, R92S_RCR_SCAN);
   r92s_w32(R92S_CMDR, 0x000037FCUL);

   g_hw_state = g92s_step = 9;
   r8192s_bb_init();
   r8192s_rf_init(g92s_cut);
   hw_configure();
   r8192s_set_bw20(g92s_cut);

   g_hw_state = g92s_step = 10;
   for (i = 0; i < 6; i++)
      r92s_w8((USHORT)(R92S_MACIDR0 + i), g_mymac[i]);
   b = r92s_r8(R92S_MAC_PINMUX_CFG);
   r92s_w8(R92S_MAC_PINMUX_CFG, (UCHAR)(b & ~0x08));
   r92s_w8(R92S_SYSF_CFG, 0x00);

   if (g92s_fw_ver >= 0x49) {
      b = (UCHAR)((r92s_r8(R92S_FW_RSVD_PG_CTRL) & ~0x10) | 0x20);
      r92s_w8(R92S_FW_RSVD_PG_CTRL, b);
      r92s_w32(R92S_TXDESC_MSK, 0xFFFFCFFFUL);
   }
   if (g92s_fw_ver >= 0x35) {
      USHORT m = r92s_r16(R92S_LBUS_MON_ADDR);
      r92s_w16(R92S_LBUS_MON_ADDR, (USHORT)(m | 0x0008)); /* FW_RA_INIT_CTL                           */
      dd_udelay(1000);
   } else if (g92s_fw_ver == 0x34) {
      r92s_w32(R92S_WFM5, 0xFD000026UL);
      fw_chk_iodone();
   } else {
      r92s_w32(R92S_WFM5, 0xFD0000AFUL); fw_chk_iodone(); /* FW_RA_RESET                              */
      r92s_w32(R92S_WFM5, 0xFD0000A6UL); fw_chk_iodone(); /* FW_RA_ACTIVE                             */
      r92s_w32(R92S_WFM5, 0xFD0000A0UL); fw_chk_iodone(); /* FW_RA_REFRESH                            */
   }
   r8192s_ephy_init();

   g_hw_state = g92s_step = 11;
   r8192s_set_channel(1);
   g92s_curch = 1;
   r92s_w32(R92S_EDCAPARA_BE, 0x005E4322UL);
   r92s_w32(R92S_EDCAPARA_BK, 0x005E4322UL);
   r92s_w32(R92S_EDCAPARA_VI, 0x005E4322UL);
   r92s_w32(R92S_EDCAPARA_VO, 0x005E4322UL);
   r92s_w32(R92S_MAR,     0xFFFFFFFFUL);
   r92s_w32(R92S_MAR + 4, 0xFFFFFFFFUL);
   if (g92s_rf_type == R92S_RF_1T2R)
      r8192s_mrc_enable(1);

   g_hw_state = g92s_step = 12;
   r8192s_sta_reset();
   r8192s_keys_reset(0);
   r92s_w8(R92S_MSR, (UCHAR)(r92s_r8(R92S_MSR) & ~0x03));
   r92s_w8(R92S_TXPAUSE, 0x00);
   r92s_w32(R92S_RCR, R92S_RCR_SCAN);

   g92s_trx_on = 1;
   if (!g_boot_irq_pend)
      r8192s_irq_enable();
   g_hw_state = g92s_step = 0x64;
   g_hw_ready = 1;
   return 0;
}

static void r8192s_hw_down(void)
{
   g_hw_ready  = 0;
   g92s_trx_on = 0;
   r8192s_irq_disable();
   if (g_nbarsel) {
      r92s_w8(R92S_MSR, (UCHAR)(r92s_r8(R92S_MSR) & ~0x03));
      phy_set_rfhalt();
   }
   g_hw_state = g92s_step = 0;
}

/* ---- status & debug commands ---------------------------------------------------------------------- */
static void r8192s_hw_status(void (*ps)(const char *), void (*ph)(ULONG v, USHORT digits), void (*nl)(void))
{
   ps("R8192S step="); ph(g92s_step, 2); ps(" cut="); ph(g92s_cut, 1);
   ps(" rf="); ps(g92s_rf_type == R92S_RF_1T1R ? "1T1R" : (g92s_rf_type == R92S_RF_1T2R ? "1T2R" : "2T2R"));
   ps(" icb="); ph(g92s_ic_b, 1); ps(" clkfail="); ph(g_sysclk_fail, 2); nl();

   ps("FW rawver="); ph(g92s_fw_rawver, 4); ps(" ver="); ph(g92s_fw_ver, 2);
   ps(" stage="); ph(g92s_fw_stage, 1); ps(" tcr="); ph(g_fw_tcr, 2); nl();

   ps("EFUSE ok="); ph(g92s_ef_ok, 1); ps(" auto="); ph(g92s_ef_autoload, 1);
   ps(" used="); ph(g92s_ef_used, 3); ps(" eever="); ph(g92s_ee_ver, 4);
   ps(" regd="); ph(g92s_regd, 2); ps(" thermal="); ph(g92s_thermal, 2);
   ps(" xtal="); ph(g92s_xtal, 2); nl();

   ps("PHY ch="); ph(g92s_channel, 2); ps(" igi="); ph(g92s_igi, 2);
   ps(" cckhp="); ph(g92s_cck_hipwr, 1); nl();

   if (g_nbarsel) {
      ps("REGS CMDR="); ph(r92s_r16(R92S_CMDR), 4); ps(" TCR="); ph(r92s_r32(R92S_TCR), 8);
      ps(" RCR="); ph(r92s_r32(R92S_RCR), 8); ps(" IMR="); ph(r92s_r32(R92S_INTA_MASK), 8);
      ps(" ISR="); ph(r92s_r32(R92S_ISR), 8); ps(" SECR="); ph(r92s_r8(R92S_SECR), 2); nl();
   }

   ps("TRX rxi="); ph(r8192s_trx_state(0), 2); ps(" be="); ph(r8192s_trx_state(1), 2);
   ps(" mg="); ph(r8192s_trx_state(2), 2); ps(" cmd="); ph(r8192s_trx_state(3), 2);
   ps(" svc="); ph(g92s_svc_runs, 4); ps(" lastisr="); ph(g92s_isr_last, 8); nl();

   ps("RX frames="); ph(g92s_rx_frames, 4); ps(" crc="); ph(g92s_rx_crc, 4);
   ps(" rdu="); ph(g92s_rx_rdu, 4); ps(" big="); ph(g92s_rx_big, 4);
   ps(" fovw="); ph(g92s_rx_fovw, 4); ps(" rate="); ph(g92s_rx_rate, 2); nl();

   ps("TX be="); ph(g92s_tx_ok[0], 4); ps(" mg="); ph(g92s_tx_ok[1], 4);
   ps(" cmd="); ph(g92s_tx_ok[2], 4); ps(" full="); ph(g92s_tx_full[0], 4);
   ps(","); ph(g92s_tx_full[1], 4); ps(" fovw="); ph(g92s_tx_fovw, 4);
   ps(" keys="); ph(g92s_keys_p, 2); ps("/"); ph(g92s_keys_g, 2);
   ps(" scans="); ph(g92s_scan_n, 4); nl();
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

static int r8192s_hw_cmd(char *c)
{
   const char *p;

   if (c[0] == 'r' && c[1] == '1' && c[2] == ' ') {
      if (bar_map() == 0) {
         ULONG a = hexp((p = c + 3, &p));
         tstr("[r1 "); th16((USHORT)a); tcom('='); th8(r92s_r8(a)); tcom(']'); tnl();
      }
      return 1;
   }
   if (c[0] == 'w' && c[1] == '1' && c[2] == ' ') {
      if (bar_map() == 0) {
         ULONG a, v;
         p = c + 3; a = hexp(&p); v = hexp(&p);
         r92s_w8(a, (UCHAR)v);
      }
      return 1;
   }
   if (c[0] == 'r' && c[1] == 'f' && c[2] == ' ') {
      if (g_hw_ready) {
         ULONG a = hexp((p = c + 3, &p));
         tstr("[rf "); th8((UCHAR)a); tcom('='); th32(r92s_rf_read(0, (UCHAR)a)); tcom(']'); tnl();
      }
      return 1;
   }
   if (c[0] == 'c' && c[1] == 'h' && c[2] == ' ') {
      if (g_hw_ready) {
         ULONG ch = hexp((p = c + 3, &p));
         if (ch >= 1 && ch <= 14) { r8192s_set_channel((UCHAR)ch); g92s_curch = (UCHAR)ch; }
      }
      return 1;
   }
   if (c[0] == 'i' && c[1] == 'g' && c[2] == 'i' && c[3] == ' ') {
      if (g_hw_ready) {
         ULONG v = hexp((p = c + 4, &p));
         if (v == 0) { g92s_dig_auto = 1; }
         else        { g92s_dig_auto = 0; r8192s_dig_set((UCHAR)v); }
      }
      return 1;
   }
   if (c[0] == 't' && c[1] == 'x' && c[2] == 'r' && c[3] == ' ') {
      ULONG v = hexp((p = c + 4, &p));
      if (v == 0xFF) { g92s_txrate_auto = 1; }
      else           { g92s_txrate_auto = 0; g92s_txrate = (UCHAR)v; }
      return 1;
   }
   if (c[0] == 'r' && c[1] == 'a' && c[2] == 't' && c[3] == 'e' && c[4] == ' ') {
      g92s_ctlrate = (UCHAR)hexp((p = c + 5, &p));
      return 1;
   }
   return 0;
}

const hw_ops_t g_r8192s_ops = {
   r8192s_hw_pci_match,
   r8192s_hw_name,
   r8192s_hw_fw_name,
   r8192s_boot_fw_files,
   r8192s_hw_fw_is_mine,
   r8192s_hw_up,
   r8192s_hw_down,
   r8192s_hw_service,
   r8192s_hw_wait,
   r8192s_hw_irq,
   r8192s_hw_hook,
   r8192s_irq_enable,
   r8192s_hw_status,
   r8192s_hw_cmd,
   r8192s_hw_scan,
   r8192s_hw_chan_vht80,
   r8192s_hw_chan_ht40,
   r8192s_hw_join_prepare,
   r8192s_hw_join_complete,
   r8192s_hw_leave,
   r8192s_hw_mgmt_tx,
   r8192s_hw_key_set,
   r8192s_hw_key_clear,
   r8192s_hw_data_tx,
   r8192s_tx_room,
};
