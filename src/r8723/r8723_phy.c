/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8723_phy.c - RTL8723AE PHY layer: eFuse decoding, MAC / BB / AGC / RF-6052 tables, 2.4 GHz channel switch,
 * TX power programming, antenna switch, host IQK / LCK, and DIG receiver gain.
 *
 * Ported from Linux rtlwifi rtl8723ae/phy.c, rf.c, hw.c, and rtl8723com/phy_common.c
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8723.h"

#define EF_PHYS_LEN          512             /* EFUSE_REAL_CONTENT_LEN                                  */
#define EF_MAP_LEN           256             /* HWSET_MAX_SIZE                                          */
#define EE_TXPWR_CCK         0x10
#define EE_TXPWR_HT40_1S     0x16
#define EE_TXPWR_HT20_DIFF   0x1C
#define EE_TXPWR_OFDM_DIFF   0x1F
#define EE_THERMAL           0x2A
#define EE_RF_OPT1           0x2B
#define EE_MAC               0x67

#define RFPGA0_RFMOD         0x0800
#define RFPGA0_XA_HSSI1      0x0820
#define RFPGA0_XA_HSSI2      0x0824
#define RFPGA0_XA_RFOE       0x0860
#define RFPGA0_XAB_RFSW      0x0870
#define RFPGA0_XAB_RFPAR     0x0878
#define RFPGA0_ANAPAR2       0x0884
#define RFPGA1_RFMOD         0x0900
#define ROFDM0_XAAGCCORE1    0x0C50
#define ROFDM0_XATXIQ        0x0C80
#define ROFDM0_XARXIQ        0x0C14
#define ROFDM0_ECCA          0x0C4C
#define ROFDM0_XCTXAFE       0x0C94
#define RTXAGC_A_RATE18_06   0x0E00
#define RTXAGC_A_RATE54_24   0x0E04
#define RTXAGC_A_CCK1_MCS32  0x0E08
#define RTXAGC_A_MCS03_00    0x0E10
#define RTXAGC_A_MCS07_04    0x0E14
#define RTXAGC_B_CCK11_A_211 0x086C

#define RF_CHNLBW            0x18

UCHAR  g8723_ef[EF_MAP_LEN];
UCHAR  g8723_ef_ok, g8723_thermal = 0x12, g8723_regd, g8723_ant = 1;
UCHAR  g8723_igi = 0x20, g8723_dig_auto = 1, g8723_cck_hipwr;
USHORT g8723_ef_used, g8723_channel;
USHORT g8723_iqk_ok;

static ULONG g_rf_chnlbw = 0x0000F401UL;
static UCHAR g_pwr_cck[3]  = { 0x22, 0x22, 0x22 };
static UCHAR g_pwr_ht40[3] = { 0x22, 0x22, 0x22 };
static signed char g_pwr_ht20d[3] = { 2, 2, 2 };
static UCHAR g_pwr_ofdmd[3] = { 3, 3, 3 };

/* ---- eFuse (rtl8723ae/hw.c + rtlwifi/efuse.c) ----------------------------------------------------- */
static void efuse_power(int on)
{
   USHORT v;

   if (on) {
      r23_w8(R23_EFUSE_ACCESS, 0x69);
      v = r23_r16(R23_SYS_FUNC_EN);
      if (!(v & 0x1000)) r23_w16(R23_SYS_FUNC_EN, (USHORT)(v | 0x1000));
      v = r23_r16(R23_SYS_CLKR);
      if ((v & 0x0022) != 0x0022) r23_w16(R23_SYS_CLKR, (USHORT)(v | 0x0022));
   } else {
      r23_w8(R23_EFUSE_ACCESS, 0x00);
   }
}

static int efuse_byte(USHORT addr, UCHAR *out)
{
   USHORT i;
   UCHAR  b;

   r23_w8(R23_EFUSE_CTRL + 1, (UCHAR)(addr & 0xFF));
   b = r23_r8(R23_EFUSE_CTRL + 2);
   r23_w8(R23_EFUSE_CTRL + 2, (UCHAR)(((addr >> 8) & 0x03) | (b & 0xFC)));
   b = r23_r8(R23_EFUSE_CTRL + 3);
   r23_w8(R23_EFUSE_CTRL + 3, (UCHAR)(b & 0x7F));
   for (i = 0; i < 1000; i++) {
      if (r23_r8(R23_EFUSE_CTRL + 3) & 0x80)
         break;
      dd_udelay(2);
   }
   if (i >= 1000)
      return -1;
   *out = r23_r8(R23_EFUSE_CTRL);
   return 0;
}

int r8723_efuse_load(void)
{
   static UCHAR hdr, ext, b0, b1;
   USHORT addr = 0, off, i, w, base;
   ULONG  t;
   UCHAR  wden, any, ff;
   int    rc = -1;

   for (i = 0; i < EF_MAP_LEN; i++) g8723_ef[i] = 0xFF;
   g8723_ef_ok = 0;

   /* Select WiFi eFuse bank 0 (rtl8723e_read_eeprom_info) */
   t = r23_r32(R23_EFUSE_TEST);
   r23_w32(R23_EFUSE_TEST, t & ~0x00000300UL);

   efuse_power(1);
   if (efuse_byte(addr++, &hdr) != 0)
      goto out;
   while (hdr != 0xFF && addr < EF_PHYS_LEN) {
      if ((hdr & 0x1F) == 0x0F) {
         off = (USHORT)((hdr & 0xE0) >> 5);
         if (efuse_byte(addr++, &ext) != 0) goto out;
         if ((ext & 0x0F) == 0x0F) {
            if (efuse_byte(addr++, &hdr) != 0) goto out;
            continue;
         }
         off |= (USHORT)((ext & 0xF0) >> 1);
         wden = (UCHAR)(ext & 0x0F);
      } else {
         off  = (USHORT)((hdr >> 4) & 0x0F);
         wden = (UCHAR)(hdr & 0x0F);
      }
      for (w = 0; w < 4; w++) {
         if (wden & (1 << w))
            continue;
         if (addr + 2 > EF_PHYS_LEN)
            goto out;
         if (efuse_byte(addr++, &b0) != 0 || efuse_byte(addr++, &b1) != 0)
            goto out;
         base = (USHORT)(off * 8 + w * 2);
         if (base + 1 < EF_MAP_LEN) {
            g8723_ef[base]     = b0;
            g8723_ef[base + 1] = b1;
         }
      }
      if (addr >= EF_PHYS_LEN || efuse_byte(addr++, &hdr) != 0)
         break;
   }
   g8723_ef_used = addr;

   /* Check MAC address at EE_MAC (0x67) */
   any = 0; ff = 0xFF;
   for (i = 0; i < 6; i++) {
      UCHAR c = g8723_ef[EE_MAC + i];

      any |= c;
      ff  &= c;
   }
   if (any != 0 && ff != 0xFF && !(g8723_ef[EE_MAC] & 1)) {
      for (i = 0; i < 6; i++)
         g_hw_mac[i] = g8723_ef[EE_MAC + i];
      g8723_ef_ok = 1;
   }

   if (g8723_ef_ok) {
      for (i = 0; i < 3; i++) {
         UCHAR c = g8723_ef[EE_TXPWR_CCK + i];
         UCHAR h = g8723_ef[EE_TXPWR_HT40_1S + i];
         UCHAR d20 = (UCHAR)(g8723_ef[EE_TXPWR_HT20_DIFF + i] & 0x0F);
         UCHAR dof = (UCHAR)(g8723_ef[EE_TXPWR_OFDM_DIFF + i] & 0x0F);

         if (c != 0xFF) g_pwr_cck[i]  = c;
         if (h != 0xFF) g_pwr_ht40[i] = h;
         if (d20 & 0x08) d20 |= 0xF0;
         g_pwr_ht20d[i] = (signed char)d20;
         g_pwr_ofdmd[i] = dof;
      }
      g8723_regd    = (UCHAR)(g8723_ef[EE_RF_OPT1] & 0x07);
      g8723_thermal = (UCHAR)(g8723_ef[EE_THERMAL] & 0x1F);
   }

   /* Physical byte 0x1FA PA bias & under-1.5V fix (rtl8723ae/hw.c lines 1004-1017) */
   if (efuse_byte(0x1FA, &b0) == 0) {
      if (!(b0 & 0x01)) {
         ULONG v = r8723_rf_read(0x15);
         r8723_rf_write(0x15, (v & ~0x0FUL) | 0x05UL);
      }
      if (!(b0 & 0x10)) {
         UCHAR t16 = (UCHAR)(r23_r8(0x0016) & 0x0F);
         r23_w8(0x0016, (UCHAR)(t16 | 0x80));
         dd_udelay(10);
         r23_w8(0x0016, (UCHAR)(t16 | 0x90));
      }
   }
   rc = 0;
out:
   efuse_power(0);
   return rc;
}

/* ---- tables (rtl8723ae/phy.c) --------------------------------------------------------------------- */
void r8723_mac_tables(void)
{
   USHORT i;

   for (i = 0; i < g8723_mac_n; i++)
      r23_w8(g8723_mac_tbl[i].a, g8723_mac_tbl[i].v);
   r23_w8(0x04CA, 0x0A);                     /* rtl8723e_phy_mac_config                                 */
}

void r8723_bb_init(void)
{
   USHORT i;
   UCHAR  b;

   /* rtl8723e_phy_bb_config */
   b = r23_r8(R23_AFE_PLL_CTRL);
   dd_udelay(2);
   r23_w8(R23_AFE_PLL_CTRL, (UCHAR)(b | 0x02));
   dd_udelay(2);
   r23_w8(R23_AFE_PLL_CTRL + 1, 0xFF);
   dd_udelay(2);

   b = r23_r8(R23_SYS_FUNC_EN);
   r23_w8(R23_SYS_FUNC_EN, (UCHAR)(b | 0x03));   /* FEN_BB_GLB_RSTN | FEN_BBRSTB                        */

   b = r23_r8(R23_AFE_XTAL_CTRL + 1);
   r23_w8(R23_AFE_XTAL_CTRL + 1, (UCHAR)(b & ~0x40));
   b = r23_r8(R23_AFE_XTAL_CTRL + 2);
   r23_w8(R23_AFE_XTAL_CTRL + 2, (UCHAR)(b & ~0x10));

   r23_w8(R23_RF_CTRL, 0x07);

   for (i = 0; i < g8723_bb_n; i++) {
      USHORT a = g8723_bb_tbl[i].a;

      if      (a == 0xFE) r8723_mdelay(50);
      else if (a == 0xFD) r8723_mdelay(5);
      else if (a == 0xFC) r8723_mdelay(1);
      else if (a == 0xFB) dd_udelay(50);
      else if (a == 0xFA) dd_udelay(5);
      else if (a == 0xF9) dd_udelay(1);
      else {
         r23_w32(a, g8723_bb_tbl[i].v);
         dd_udelay(1);
      }
   }

   for (i = 0; i < g8723_agc_n; i++) {
      r23_w32(g8723_agc_tbl[i].a, g8723_agc_tbl[i].v);
      dd_udelay(1);
   }

   g8723_cck_hipwr = (UCHAR)(r8723_bb_get(RFPGA0_XA_HSSI2, 0x00000200UL) ? 1 : 0);
}

void r8723_rf_init(void)
{
   USHORT i;
   ULONG  saved;

   /* _rtl8723e_phy_rf6052_config_parafile (Path A) */
   saved = r8723_bb_get(RFPGA0_XAB_RFSW, 0x00000010UL);
   r8723_bb_set(RFPGA0_XA_RFOE, 0x00100000UL, 1UL);
   dd_udelay(1);
   r8723_bb_set(RFPGA0_XA_RFOE, 0x00000010UL, 1UL);
   dd_udelay(1);
   r8723_bb_set(RFPGA0_XA_HSSI2, 0x00000400UL, 0UL);
   dd_udelay(1);
   r8723_bb_set(RFPGA0_XA_HSSI2, 0x00000800UL, 0UL);
   dd_udelay(1);

   for (i = 0; i < g8723_rf_n; i++) {
      UCHAR a = g8723_rf_tbl[i].a;

      if      (a == 0xFE) r8723_mdelay(50);
      else if (a == 0xFD) r8723_mdelay(5);
      else if (a == 0xFC) r8723_mdelay(1);
      else if (a == 0xFB) dd_udelay(50);
      else if (a == 0xFA) dd_udelay(5);
      else if (a == 0xF9) dd_udelay(1);
      else {
         r8723_rf_write(a, g8723_rf_tbl[i].v);
         dd_udelay(1);
      }
   }

   r8723_bb_set(RFPGA0_XAB_RFSW, 0x00000010UL, saved);

   /* Silicon cut overrides (rtl8723ae/hw.c lines 961-971) */
   if (g8723_bcut) {
      r8723_rf_write(0x0C, 0x000894AEUL);
      r8723_rf_write(0x0A, 0x0001AF31UL);
      r8723_rf_write(0x15, 0x0008F425UL);
      r8723_rf_write(0x26, 0x0004F200UL);
      r8723_rf_write(0x1E, 0x00044053UL);
      r8723_rf_write(0x1F, 0x00080201UL);
   } else {
      r8723_rf_write(0x1A, 0x00030255UL);
      r8723_rf_write(0x1B, 0x00050A00UL);
   }

   g_rf_chnlbw = r8723_rf_read(RF_CHNLBW);

   /* Enable CCK & OFDM, 20 MHz mode */
   r8723_bb_set(RFPGA0_RFMOD, 0x01000000UL, 1UL);       /* BCCKEN                                      */
   r8723_bb_set(RFPGA0_RFMOD, 0x02000000UL, 1UL);       /* BOFDMEN                                     */
   r8723_bb_set(RFPGA0_RFMOD, 0x00000001UL, 0UL);       /* 20 MHz                                      */
   r8723_bb_set(RFPGA1_RFMOD, 0x00000001UL, 0UL);
   r8723_bb_set(RFPGA0_ANAPAR2, 0x00000400UL, 1UL);
   g_rf_chnlbw = (g_rf_chnlbw & 0xFFFFF3FFUL) | 0x00000400UL;
   r8723_rf_write(RF_CHNLBW, g_rf_chnlbw);
}

/* ---- TX power (rtl8723ae/rf.c, path A, 20 MHz) ---------------------------------------------------- */
static UCHAR clamp63(int v)
{
   if (v < 0)  return 0;
   if (v > 63) return 63;
   return (UCHAR)v;
}

static ULONG pack4(UCHAR b0, UCHAR b1, UCHAR b2, UCHAR b3)
{
   return (ULONG)b0 | ((ULONG)b1 << 8) | ((ULONG)b2 << 16) | ((ULONG)b3 << 24);
}

void r8723_set_txpower(UCHAR ch)
{
   UCHAR grp, cck, ofdm, mcs;
   ULONG w;

   if (ch < 1) ch = 1;
   if (ch > 14) ch = 14;
   grp  = (UCHAR)(ch <= 3 ? 0 : (ch <= 9 ? 1 : 2));
   cck  = clamp63((int)g_pwr_cck[grp]);
   ofdm = clamp63((int)g_pwr_ht40[grp] + (int)g_pwr_ofdmd[grp]);
   mcs  = clamp63((int)g_pwr_ht40[grp] + (int)g_pwr_ht20d[grp]);

   /* CCK path A: 1M in 0xE08[15:8], 2/5.5/11M in 0x86C[31:8] */
   r8723_bb_set(RTXAGC_A_CCK1_MCS32, 0x0000FF00UL, (ULONG)cck);
   r8723_bb_set(RTXAGC_B_CCK11_A_211, 0xFFFFFF00UL,
                ((ULONG)cck << 16) | ((ULONG)cck << 8) | (ULONG)cck);

   /* OFDM & HT MCS0..7 path A */
   w = pack4(ofdm, ofdm, ofdm, ofdm);
   r23_w32(RTXAGC_A_RATE18_06, w);
   r23_w32(RTXAGC_A_RATE54_24, w);
   w = pack4(mcs, mcs, mcs, mcs);
   r23_w32(RTXAGC_A_MCS03_00, w);
   r23_w32(RTXAGC_A_MCS07_04, w);
   {
      UCHAR p = mcs, i;

      for (i = 0; i < 3; i++) {
         p = (UCHAR)(p > 6 ? p - 6 : 0);
         r23_w8((USHORT)(0x0C90 + i), p);
      }
   }
}

/* ---- channel & antenna switch --------------------------------------------------------------------- */
void r8723_set_ant(UCHAR main_ant)
{
   g8723_ant = (UCHAR)(main_ant ? 1 : 0);
   r8723_bb_set(R23_LEDCFG0, 0x00800000UL, 1UL);
   r8723_bb_set(RFPGA0_XAB_RFPAR, 0x00002000UL, 1UL);
   r8723_bb_set(RFPGA0_XA_RFOE, 0x00000300UL, g8723_ant ? 2UL : 1UL);
}

void r8723_set_channel(UCHAR ch)
{
   if (ch < 1 || ch > 14)
      return;
   r8723_set_txpower(ch);
   g_rf_chnlbw = (g_rf_chnlbw & 0xFFFFFC00UL) | (ULONG)ch;
   r8723_rf_write(RF_CHNLBW, g_rf_chnlbw);
   if (g8723_bcut && ch == 6)
      r8723_rf_write(0x1A, 0x00000255UL);
   else if (g8723_bcut)
      r8723_rf_write(0x1A, 0x00030355UL);
   r8723_mdelay(10);
   g8723_channel = ch;
}

/* ---- host IQK and LCK (rtl8723ae/phy.c + rtl8723com/phy_common.c, 1T1R) --------------------------- */
static UCHAR iqk_path_a(void)
{
   ULONG eac, e94, e9c, ea4;
   UCHAR res = 0;

   r23_w32(0x0E30, 0x10008C1FUL);
   r23_w32(0x0E34, 0x10008C1FUL);
   r23_w32(0x0E38, 0x82140102UL);
   r23_w32(0x0E3C, 0x28160502UL);
   r23_w32(0x0E4C, 0x001028D1UL);
   r23_w32(0x0E48, 0xF9000000UL);
   r23_w32(0x0E48, 0xF8000000UL);
   r8723_mdelay(2);

   eac = r23_r32(0x0EAC);
   e94 = r23_r32(0x0E94);
   e9c = r23_r32(0x0E9C);
   ea4 = r23_r32(0x0EA4);

   if (!(eac & 0x10000000UL) &&
       ((e94 >> 16) & 0x3FF) != 0x142 &&
       ((e9c >> 16) & 0x3FF) != 0x042)
      res |= 1;
   else
      return res;

   if (!(eac & 0x08000000UL) &&
       ((ea4 >> 16) & 0x3FF) != 0x132 &&
       ((eac >> 16) & 0x3FF) != 0x036)
      res |= 2;
   return res;
}

void r8723_iqk(void)
{
   static const USHORT adda_reg[16] = {
      0x85C, 0xE6C, 0xE70, 0xE74, 0xE78, 0xE7C, 0xE80, 0xE84,
      0xE88, 0xE8C, 0xED0, 0xED4, 0xED8, 0xEDC, 0xEE0, 0xEEC
   };
   ULONG adda_bak[16], c04, c08, r874, r040;
   UCHAR m522, m550, m551, pi_en, ok = 0;
   long  res[4] = { 0, 0, 0, 0 };
   USHORT i;

   for (i = 0; i < 16; i++) adda_bak[i] = r23_r32(adda_reg[i]);
   m522 = r23_r8(0x0522); m550 = r23_r8(0x0550); m551 = r23_r8(0x0551);
   r040 = r23_r32(0x0040);

   r23_w32(adda_reg[0], 0x0B1B25A0UL);
   for (i = 1; i < 16; i++) r23_w32(adda_reg[i], 0x0BDB25A0UL);

   pi_en = (UCHAR)(r8723_bb_get(RFPGA0_XA_HSSI1, 0x00000100UL) ? 1 : 0);
   if (!pi_en) {
      r23_w32(0x0820, 0x01000100UL);
      r23_w32(0x0828, 0x01000100UL);
   }

   c04  = r23_r32(0x0C04);
   c08  = r23_r32(0x0C08);
   r874 = r23_r32(0x0874);
   r23_w32(0x0C04, 0x03A05600UL);
   r23_w32(0x0C08, 0x000800E4UL);
   r23_w32(0x0874, 0x22204000UL);

   r23_w8(0x0522, 0x3F);
   r23_w8(0x0550, (UCHAR)(m550 & ~0x08));
   r23_w8(0x0551, (UCHAR)(m551 & ~0x08));
   r23_w8(0x0040, (UCHAR)(r040 & ~0x20));

   r23_w32(0x0B68, 0x00080000UL);
   r23_w32(0x0E28, 0x80800000UL);
   r23_w32(0x0E40, 0x01007C00UL);
   r23_w32(0x0E44, 0x01004800UL);

   for (i = 0; i < 3; i++) {
      UCHAR r = iqk_path_a();
      if (r == 3) {
         res[0] = (long)((r23_r32(0x0E94) >> 16) & 0x3FF);
         res[1] = (long)((r23_r32(0x0E9C) >> 16) & 0x3FF);
         res[2] = (long)((r23_r32(0x0EA4) >> 16) & 0x3FF);
         res[3] = (long)((r23_r32(0x0EAC) >> 16) & 0x3FF);
         ok = 1;
         break;
      }
   }

   r23_w32(0x0C04, c04);
   r23_w32(0x0874, r874);
   r23_w32(0x0C08, c08);
   r23_w32(0x0E28, 0UL);
   r23_w32(0x0840, 0x00032ED3UL);

   if (!pi_en) {
      r23_w32(0x0820, 0x01000000UL);
      r23_w32(0x0828, 0x01000000UL);
   }
   for (i = 0; i < 16; i++) r23_w32(adda_reg[i], adda_bak[i]);
   r23_w8(0x0522, m522); r23_w8(0x0550, m550); r23_w8(0x0551, m551);
   r23_w32(0x0040, r040);

   if (ok && res[0] != 0) {
      long oldval = (long)((r23_r32(ROFDM0_XATXIQ) >> 22) & 0x3FF);
      long x = res[0], y = res[1], tx0_a, tx0_c;

      if (x & 0x200) x |= ~0x3FFL;
      if (y & 0x200) y |= ~0x3FFL;
      tx0_a = (x * oldval) >> 8;
      r8723_bb_set(ROFDM0_XATXIQ, 0x000003FFUL, (ULONG)(tx0_a & 0x3FF));
      r8723_bb_set(ROFDM0_ECCA,   0x80000000UL, (ULONG)(((x * oldval) >> 7) & 1));
      tx0_c = (y * oldval) >> 8;
      r8723_bb_set(ROFDM0_XCTXAFE, 0xF0000000UL, (ULONG)((tx0_c >> 6) & 0x0F));
      r8723_bb_set(ROFDM0_XATXIQ,  0x003F0000UL, (ULONG)(tx0_c & 0x3F));
      r8723_bb_set(ROFDM0_ECCA,    0x20000000UL, (ULONG)(((y * oldval) >> 7) & 1));
      if (res[2] != 0) {
         r8723_bb_set(ROFDM0_XARXIQ, 0x000003FFUL, (ULONG)(res[2] & 0x3FF));
         r8723_bb_set(ROFDM0_XARXIQ, 0x0000FC00UL, (ULONG)(res[3] & 0x3F));
         r8723_bb_set(0x0CA0,        0xF0000000UL, (ULONG)((res[3] >> 6) & 0x0F));
      }
      g8723_iqk_ok++;
   }
}

void r8723_lck(void)
{
   UCHAR d03 = r23_r8(0x0D03);
   ULONG rf0 = 0, lc;

   if (d03 & 0x70) {
      r23_w8(0x0D03, (UCHAR)(d03 & 0x8F));
      rf0 = r8723_rf_read(0x00);
      r8723_rf_write(0x00, (rf0 & 0x8FFFFUL) | 0x10000UL);
   } else {
      r23_w8(R23_TXPAUSE, 0xFF);
   }
   lc = r8723_rf_read(RF_CHNLBW);
   r8723_rf_write(RF_CHNLBW, lc | 0x08000UL);
   r8723_mdelay(100);
   if (d03 & 0x70) {
      r23_w8(0x0D03, d03);
      r8723_rf_write(0x00, rf0);
   } else {
      r23_w8(R23_TXPAUSE, 0x00);
   }
}

/* ---- DIG receiver gain (0xC50[6:0]) --------------------------------------------------------------- */
void r8723_dig_set(UCHAR v)
{
   if (v < 0x1C) v = 0x1C;
   if (v > 0x5A) v = 0x5A;
   g8723_igi = v;
   r8723_bb_set(ROFDM0_XAAGCCORE1, 0x0000007FUL, (ULONG)v);
}

void r8723_dig_tick(void)
{
   short r, want;

   if (!g8723_dig_auto)
      return;
   if (!g_joined) {
      if (g8723_igi != 0x20)
         r8723_dig_set(0x20);
      return;
   }
   r = sta_rssi();
   want = (short)(r + 110 - 20);
   if (want < 0x1E) want = 0x1E;
   if (want > 0x4E) want = 0x4E;
   if (want > (short)g8723_igi + 2)      r8723_dig_set((UCHAR)(g8723_igi + 2));
   else if (want < (short)g8723_igi - 2) r8723_dig_set((UCHAR)(g8723_igi - 2));
}
