/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8192s_phy.c - RTL8191SE / RTL8192SE PHY layer: eFuse decoding, MAC / BB / PG / AGC / RF-6052 tables,
 * 2.4 GHz channel switching, TX power programming, MRC, ePHY setup, and DIG receiver gain.
 *
 * Ported from Linux rtlwifi rtl8192se/{hw.c,phy.c,rf.c} and rtlwifi/efuse.c
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8192s.h"

#define EF_PHYS_LEN           512
#define EF_MAP_LEN            128
#define EF_IC_ID_OFF          506

#define EE_MAC                0x12
#define EE_TXPOWERBASE        0x50
#define EE_TX_PWR_HT20_DIFF   0x62
#define EE_TX_PWR_OFDM_DIFF   0x65
#define EE_TXPWRGROUP         0x67
#define EE_REGULATORY         0x6D
#define EE_RFIND_POWERDIFF    0x76
#define EE_THERMAL            0x77
#define EE_XTAL               0x79
#define EE_CHPLAN             0x7B
#define EE_VERSION            0x7C
#define EE_BOARDTYPE          0x7E

#define RFPGA0_RFMOD          0x0800
#define RFPGA0_TXINFO         0x0804
#define RFPGA0_TXGAINSTAGE    0x080C
#define RFPGA0_XA_HSSI2       0x0824
#define RFPGA0_XB_HSSI2       0x082C
#define RFPGA0_XA_RFOE        0x0860
#define RFPGA0_XB_RFOE        0x0864
#define RFPGA0_XAB_RFSW       0x0870
#define RFPGA0_ANAPAR2        0x0884
#define RFPGA1_RFMOD          0x0900
#define ROFDM0_TRXPATHENABLE  0x0C04
#define ROFDM0_XAAGCCORE1     0x0C50
#define ROFDM0_XBAGCCORE1     0x0C58
#define ROFDM1_TRXPATHENABLE  0x0D04
#define RTXAGC_RATE18_06      0x0E00
#define RTXAGC_RATE54_24      0x0E04
#define RTXAGC_CCK_MCS32      0x0E08
#define RTXAGC_MCS03_MCS00    0x0E10
#define RTXAGC_MCS07_MCS04    0x0E14
#define RTXAGC_MCS11_MCS08    0x0E18
#define RTXAGC_MCS15_MCS12    0x0E1C

#define RF_IPA                0x15
#define RF_CHNLBW             0x18
#define RF6052_MAX_TX_PWR     0x3F

UCHAR  g92s_ef_ok, g92s_ef_autoload, g92s_rf_type = R92S_RF_1T2R, g92s_ic_b, g92s_cck_hipwr;
UCHAR  g92s_igi = 0x20, g92s_dig_auto = 1, g92s_thermal = 0x12, g92s_xtal, g92s_regd;
USHORT g92s_ef_used, g92s_ee_ver, g92s_channel = 1;

static UCHAR  g_ef[EF_MAP_LEN];
static ULONG  g_rf_chnlbw[2] = { 0x0000F401UL, 0x0000F401UL };
static UCHAR  g_pwr_cck[2][14];
static UCHAR  g_pwr_ht40_1s[2][14];
static UCHAR  g_pwr_ht40_2s[2][14];
static UCHAR  g_pwr_ht20d[2][14];
static UCHAR  g_pwr_legacyd[2][14];
static UCHAR  g_pwr_grp20[2][14];
static UCHAR  g_legacy_ht_diff = 3;
static ULONG  g_mcs_off[4][7];
static UCHAR  g_pwrgrp_cnt;

/* ---- eFuse (rtl8192se/hw.c + rtlwifi/efuse.c) ----------------------------------------------------- */
static void efuse_power(int on)
{
   /* rtlwifi/efuse.c efuse_power_switch() for HARDWARE_TYPE_RTL8192SE */
   r92s_w8(R92S_EFUSE_CLK, (UCHAR)(on ? 0x03 : 0x02));
}

static int efuse_byte(USHORT addr, UCHAR *out)
{
   USHORT i;
   UCHAR  b;
   ULONG  v = 0;

   if (addr >= EF_PHYS_LEN) {
      *out = 0xFF;
      return -1;
   }
   r92s_w8(R92S_EFUSE_CTRL + 1, (UCHAR)(addr & 0xFF));
   b = r92s_r8(R92S_EFUSE_CTRL + 2);
   r92s_w8(R92S_EFUSE_CTRL + 2, (UCHAR)(((addr >> 8) & 0x03) | (b & 0xFC)));
   b = r92s_r8(R92S_EFUSE_CTRL + 3);
   r92s_w8(R92S_EFUSE_CTRL + 3, (UCHAR)(b & 0x7F));
   for (i = 0; i < 10000; i++) {
      v = r92s_r32(R92S_EFUSE_CTRL);
      if ((v >> 24) & 0x80UL)
         break;
   }
   if (i >= 10000) {
      *out = 0xFF;
      return -1;
   }
   dd_udelay(50);
   *out = (UCHAR)(r92s_r32(R92S_EFUSE_CTRL) & 0xFFUL);
   return 0;
}

static void init_default_txpwr(void)
{
   USHORT p, i;

   for (p = 0; p < 2; p++)
      for (i = 0; i < 14; i++) {
         g_pwr_cck[p][i]     = 0x22;
         g_pwr_ht40_1s[p][i] = 0x22;
         g_pwr_ht40_2s[p][i] = 0x22;
         g_pwr_ht20d[p][i]   = 2;
         g_pwr_legacyd[p][i] = 3;
         g_pwr_grp20[p][i]   = 0;
      }
}

int r8192s_efuse_load(void)
{
   UCHAR  ep, hdr, ext, b0, b1, wden, any, ff, bt;
   USHORT addr = 0, off, i, w, base, p, idx;
   int    rc = -1;

   for (i = 0; i < EF_MAP_LEN; i++)
      g_ef[i] = 0xFF;
   init_default_txpwr();
   g92s_ef_ok = 0;
   g92s_ef_autoload = 0;
   g92s_ic_b = 0;

   /* Sensible RF-type fallback by PCI ID in case eFuse autoload fails */
   if (g_pci_dev == 0x8171)      g92s_rf_type = R92S_RF_1T1R;
   else if (g_pci_dev == 0x8172) g92s_rf_type = R92S_RF_1T2R;
   else                          g92s_rf_type = R92S_RF_2T2R;

   ep = r92s_r8(R92S_EPROM_CMD);
   if ((ep & 0x10) || !(ep & 0x20))
      return -1;
   g92s_ef_autoload = 1;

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
            g_ef[base]     = b0;
            g_ef[base + 1] = b1;
         }
      }
      if (addr >= EF_PHYS_LEN || efuse_byte(addr++, &hdr) != 0)
         break;
   }
   g92s_ef_used = addr;

   if (efuse_byte(EF_IC_ID_OFF, &b0) == 0 && b0 == 0xFE)
      g92s_ic_b = 1;

   if (get16(g_ef) != 0x8129)
      goto out;

   any = 0; ff = 0xFF;
   for (i = 0; i < 6; i++) {
      UCHAR c = g_ef[EE_MAC + i];

      any |= c;
      ff  &= c;
   }
   if (any != 0 && ff != 0xFF && !(g_ef[EE_MAC] & 1)) {
      for (i = 0; i < 6; i++)
         g_hw_mac[i] = g_ef[EE_MAC + i];
      g92s_ef_ok = 1;
   }

   g92s_ee_ver = get16(g_ef + EE_VERSION);
   g92s_regd   = 0;
   if (g92s_ee_ver >= 4)      g92s_regd = (UCHAR)(g_ef[EE_REGULATORY] & 0x07);
   else if (g92s_ee_ver >= 2) g92s_regd = (UCHAR)(g_ef[EE_REGULATORY] & 0x01);

   g92s_thermal = (UCHAR)(g_ef[EE_THERMAL] & 0x1F);
   g92s_xtal    = (UCHAR)(g_ef[EE_XTAL] >> 4);

   bt = g_ef[EE_BOARDTYPE];
   if (bt == 0)                   g92s_rf_type = R92S_RF_2T2R;
   else if (bt == 1 || bt == 2)   g92s_rf_type = R92S_RF_1T2R;
   else if (bt == 3)              g92s_rf_type = R92S_RF_1T1R;

   for (p = 0; p < 2; p++) {
      for (i = 0; i < 14; i++) {
         idx = (USHORT)(i < 3 ? 0 : (i < 8 ? 1 : 2));
         g_pwr_cck[p][i]     = g_ef[EE_TXPOWERBASE + p * 3 + idx];
         g_pwr_ht40_1s[p][i] = g_ef[EE_TXPOWERBASE + 6 + p * 3 + idx];
         g_pwr_ht40_2s[p][i] = g_ef[EE_TXPOWERBASE + 12 + p * 3 + idx];
         g_pwr_grp20[p][i]   = (UCHAR)(g_ef[EE_TXPWRGROUP + p * 3 + idx] & 0x0F);
      }
   }
   for (i = 0; i < 14; i++) {
      UCHAR v;

      idx = (USHORT)(i < 3 ? 0 : (i < 8 ? 1 : 2));
      v = g_ef[EE_TX_PWR_HT20_DIFF + idx];
      g_pwr_ht20d[0][i] = (UCHAR)(v & 0x0F);
      g_pwr_ht20d[1][i] = (UCHAR)((v >> 4) & 0x0F);

      /* Exact rtl8192se/hw.c offset mapping: ch 1-3 -> 0x65, ch 4-8 -> 0x76, ch 9-14 -> 0x66 */
      idx = (USHORT)(i < 3 ? 0 : (i < 8 ? 0x11 : 1));
      v = g_ef[EE_TX_PWR_OFDM_DIFF + idx];
      g_pwr_legacyd[0][i] = (UCHAR)(v & 0x0F);
      g_pwr_legacyd[1][i] = (UCHAR)((v >> 4) & 0x0F);
   }
   g_legacy_ht_diff = g_pwr_legacyd[0][0];
   rc = 0;
out:
   efuse_power(0);
   return rc;
}

/* ---- MAC / BB / AGC / RF tables (rtl8192se/phy.c & rf.c) ------------------------------------------ */
static void addr_delay(USHORT a)
{
   if      (a == 0xFE) r92s_mdelay(50);
   else if (a == 0xFD) r92s_mdelay(5);
   else if (a == 0xFC) r92s_mdelay(1);
   else if (a == 0xFB) dd_udelay(50);
   else if (a == 0xFA) dd_udelay(5);
   else if (a == 0xF9) dd_udelay(1);
}

void r8192s_mac_tables(void)
{
   USHORT i;

   for (i = 0; i < g92s_mac_n; i++)
      r92s_w8(g92s_mac_tbl[i].a, g92s_mac_tbl[i].v);
}

static void store_pg_offset(USHORT reg, ULONG data)
{
   int idx = -1;

   if      (reg == RTXAGC_RATE18_06)   idx = 0;
   else if (reg == RTXAGC_RATE54_24)   idx = 1;
   else if (reg == RTXAGC_MCS03_MCS00) idx = 2;
   else if (reg == RTXAGC_MCS07_MCS04) idx = 3;
   else if (reg == RTXAGC_MCS11_MCS08) idx = 4;
   else if (reg == RTXAGC_MCS15_MCS12) idx = 5;
   else if (reg == RTXAGC_CCK_MCS32)   idx = 6;
   else return;

   if (g_pwrgrp_cnt < 4)
      g_mcs_off[g_pwrgrp_cnt][idx] = data;
   if (idx == 5 && g_pwrgrp_cnt < 4)
      g_pwrgrp_cnt++;
}

void r8192s_bb_init(void)
{
   USHORT i;

   for (i = 0; i < g92s_bb_n; i++) {
      USHORT a = g92s_bb_tbl[i].a;

      if (a >= 0xF9 && a <= 0xFE) {
         addr_delay(a);
      } else {
         dd_udelay(1);
         r92s_w32(a, g92s_bb_tbl[i].v);
      }
   }

   if (g92s_rf_type == R92S_RF_1T1R) {
      for (i = 0; i < g92s_bb_1t1r_n; i++)
         r92s_bb_set(g92s_bb_1t1r_tbl[i].a, g92s_bb_1t1r_tbl[i].m, g92s_bb_1t1r_tbl[i].v);
   } else if (g92s_rf_type == R92S_RF_1T2R) {
      for (i = 0; i < g92s_bb_1t2r_n; i++)
         r92s_bb_set(g92s_bb_1t2r_tbl[i].a, g92s_bb_1t2r_tbl[i].m, g92s_bb_1t2r_tbl[i].v);
   }

   g_pwrgrp_cnt = 0;
   if (g92s_ef_autoload) {
      for (i = 0; i < g92s_bb_pg_n; i++) {
         store_pg_offset(g92s_bb_pg_tbl[i].a, g92s_bb_pg_tbl[i].v);
         r92s_bb_set(g92s_bb_pg_tbl[i].a, g92s_bb_pg_tbl[i].m, g92s_bb_pg_tbl[i].v);
      }
   }

   for (i = 0; i < g92s_agc_n; i++) {
      r92s_w32(g92s_agc_tbl[i].a, g92s_agc_tbl[i].v);
      dd_udelay(1);
   }

   g92s_cck_hipwr = (UCHAR)(r92s_bb_get(RFPGA0_XA_HSSI2, 0x00000200UL) ? 1 : 0);
}

static void config_rf_path(UCHAR path, const r92s_rf_t *tbl, USHORT n)
{
   USHORT i;
   USHORT rfoe  = (USHORT)(path == 0 ? RFPGA0_XA_RFOE  : RFPGA0_XB_RFOE);
   USHORT hssi2 = (USHORT)(path == 0 ? RFPGA0_XA_HSSI2 : RFPGA0_XB_HSSI2);
   ULONG  swmsk = (path == 0) ? 0x00000010UL : 0x00100000UL;
   ULONG  saved;

   saved = r92s_bb_get(RFPGA0_XAB_RFSW, swmsk);
   r92s_bb_set(rfoe,  0x00100000UL, 1);
   r92s_bb_set(rfoe,  0x00000010UL, 1);
   r92s_bb_set(hssi2, 0x00000400UL, 0);
   r92s_bb_set(hssi2, 0x00000800UL, 0);

   for (i = 0; i < n; i++) {
      UCHAR a = tbl[i].a;

      if (a >= 0xF9 && a <= 0xFE)
         addr_delay(a);
      else
         r92s_rf_write(path, a, tbl[i].v);
   }

   if (path == 0 && g92s_ic_b) {
      ULONG v = r92s_rf_read(0, RF_IPA);
      ULONG lo = (v + 1UL) & 0x0FUL;

      r92s_rf_write(0, RF_IPA, (v & ~0x0FUL) | lo);
   }

   r92s_bb_set(RFPGA0_XAB_RFSW, swmsk, saved);
}

void r8192s_rf_init(UCHAR cut)
{
   r92s_w8(R92S_AFE_XTAL_CTRL + 1, 0xDB);
   if (cut == R92S_CUT_A)
      r92s_w8(R92S_SPS1_CTRL + 3, 0x07);
   else
      r92s_w8(R92S_RF_CTRL, 0x07);

   config_rf_path(0, g92s_rfa_tbl, g92s_rfa_n);
   if (g92s_rf_type != R92S_RF_1T1R)
      config_rf_path(1, g92s_rfb_tbl, g92s_rfb_n);

   g_rf_chnlbw[0] = r92s_rf_read(0, RF_CHNLBW);
   if (g92s_rf_type != R92S_RF_1T1R)
      g_rf_chnlbw[1] = r92s_rf_read(1, RF_CHNLBW);

   /* Enable CCK and OFDM blocks */
   r92s_bb_set(RFPGA0_RFMOD, 0x01000000UL, 1);
   r92s_bb_set(RFPGA0_RFMOD, 0x02000000UL, 1);
}

/* ---- TX power & channel switch (rtl8192se/rf.c & phy.c) ------------------------------------------- */
static ULONG pack4(UCHAR b)
{
   return ((ULONG)b << 24) | ((ULONG)b << 16) | ((ULONG)b << 8) | (ULONG)b;
}

void r8192s_set_txpower(UCHAR ch)
{
   static const USHORT regoff[6] = {
      RTXAGC_RATE18_06, RTXAGC_RATE54_24,
      RTXAGC_MCS03_MCS00, RTXAGC_MCS07_MCS04,
      RTXAGC_MCS11_MCS08, RTXAGC_MCS15_MCS12
   };
   UCHAR  ci, cck, pwr[2], fp[2], b, idx, i, grp;
   ULONG  ofdmbase, mcsbase, wv;
   signed char diff = 0;

   if (!g92s_ef_ok)
      return;
   ci = (UCHAR)((ch >= 1 && ch <= 14) ? (ch - 1) : 0);

   /* CCK TX power (path A) */
   cck = g_pwr_cck[0][ci];
   if (cck > RF6052_MAX_TX_PWR)
      cck = RF6052_MAX_TX_PWR;
   r92s_bb_set(RTXAGC_CCK_MCS32, 0x00007F00UL, cck);

   /* OFDM / MCS base power (20 MHz) */
   if (g92s_rf_type == R92S_RF_2T2R) {
      pwr[0] = g_pwr_ht40_2s[0][ci];
      pwr[1] = g_pwr_ht40_2s[1][ci];
   } else {
      pwr[0] = g_pwr_ht40_1s[0][ci];
      pwr[1] = g_pwr_ht40_1s[1][ci];
   }

   b = (UCHAR)(pwr[0] + (g92s_ee_ver < 2 ? (g_legacy_ht_diff & 0x0F) : g_pwr_legacyd[0][ci]));
   ofdmbase = pack4(b);

   if (g92s_ee_ver >= 2) {
      for (i = 0; i < 2; i++) {
         UCHAR d = g_pwr_ht20d[i][ci];

         if (d < 8) pwr[i] = (UCHAR)(pwr[i] + d);
         else       pwr[i] = (UCHAR)(pwr[i] - (16 - d));
      }
   }
   mcsbase = pack4(pwr[0]);

   fp[0] = pwr[0];
   fp[1] = pwr[1];
   if (g92s_regd == 3) {
      fp[0] = (UCHAR)(fp[0] + g_pwr_grp20[0][ci]);
      fp[1] = (UCHAR)(fp[1] + g_pwr_grp20[1][ci]);
   }
   if (g92s_rf_type == R92S_RF_2T2R) {
      diff = (signed char)(fp[1] - fp[0]);
      if (diff > 7)  diff = 7;
      if (diff < -8) diff = -8;
   }
   r92s_bb_set(RFPGA0_TXGAINSTAGE, 0x000FFF00UL, (ULONG)(diff & 0x0F));

   grp = 0;
   if (g92s_regd == 1 && g_pwrgrp_cnt >= 3) {
      grp = (UCHAR)(ch <= 3 ? 0 : (ch <= 8 ? 1 : 2));
      if (g_pwrgrp_cnt == 4)
         grp++;
   }

   for (idx = 0; idx < 6; idx++) {
      ULONG base = (idx < 2) ? ofdmbase : mcsbase;
      ULONG outv = 0;

      if (g92s_regd == 2) {
         wv = base;
      } else if (g92s_regd == 3) {
         ULONG lim = 0;

         for (i = 0; i < 4; i++) {
            UCHAR p = (UCHAR)((g_mcs_off[0][idx] >> (i * 8)) & 0x7FUL);

            if (p > g_pwr_grp20[0][ci])
               p = g_pwr_grp20[0][ci];
            lim |= ((ULONG)p << (i * 8));
         }
         wv = lim + base;
      } else {
         wv = g_mcs_off[grp][idx] + base;
      }

      for (i = 0; i < 4; i++) {
         UCHAR v = (UCHAR)((wv >> (i * 8)) & 0x7FUL);

         if (v > RF6052_MAX_TX_PWR)
            v = RF6052_MAX_TX_PWR;
         if (g92s_rf_type == R92S_RF_2T2R) {
            UCHAR ad = (UCHAR)(diff & 0x0F);

            if (ad >= 8) {
               UCHAR lo = (UCHAR)(0x10 - ad);
               if (v < lo) v = lo;
            } else if (ad >= 1) {
               UCHAR hi = (UCHAR)(RF6052_MAX_TX_PWR - ad);
               if (v > hi) v = hi;
            }
         }
         outv |= ((ULONG)v << (i * 8));
      }
      r92s_bb_set(regoff[idx], 0x7F7F7F7FUL, outv);
   }
}

void r8192s_set_bw20(UCHAR cut)
{
   UCHAR bw = (UCHAR)(r92s_r8(R92S_BW_OPMODE) | 0x04);

   (void)r92s_r8(R92S_RRSR + 2);
   r92s_w8(R92S_BW_OPMODE, bw);
   r92s_bb_set(RFPGA0_RFMOD, 0x00000001UL, 0);
   r92s_bb_set(RFPGA1_RFMOD, 0x00000001UL, 0);
   if (cut >= R92S_CUT_B)
      r92s_w8(RFPGA0_ANAPAR2, 0x58);
   g_rf_chnlbw[0] = (g_rf_chnlbw[0] & 0xFFFFF3FFUL) | 0x0400UL;
   r92s_rf_write(0, RF_CHNLBW, g_rf_chnlbw[0]);
}

void r8192s_set_channel(UCHAR ch)
{
   UCHAR npath = (UCHAR)(g92s_rf_type == R92S_RF_1T1R ? 1 : 2);
   UCHAR p;

   if (ch < 1 || ch > 14)
      return;
   r8192s_set_txpower(ch);
   for (p = 0; p < npath; p++) {
      g_rf_chnlbw[p] = (g_rf_chnlbw[p] & 0xFFFFFC00UL) | (ULONG)ch;
      r92s_rf_write(p, RF_CHNLBW, g_rf_chnlbw[p]);
   }
   r92s_mdelay(10);
   g92s_channel = ch;
}

void r8192s_mrc_enable(int on)
{
   UCHAR b;

   if (on) {
      r92s_bb_set(ROFDM0_TRXPATHENABLE, 0x000000FFUL, 0x33);
      b = (UCHAR)r92s_bb_get(ROFDM1_TRXPATHENABLE, 0x000000FFUL);
      r92s_bb_set(ROFDM1_TRXPATHENABLE, 0x000000FFUL, (ULONG)((b & 0xF0) | 0x03));
      b = (UCHAR)r92s_bb_get(ROFDM0_TRXPATHENABLE, 0x0000FF00UL);
      r92s_bb_set(ROFDM0_TRXPATHENABLE, 0x0000FF00UL, (ULONG)(b | 0x04));
   } else {
      r92s_bb_set(ROFDM0_TRXPATHENABLE, 0x000000FFUL, 0x13);
      b = (UCHAR)r92s_bb_get(ROFDM1_TRXPATHENABLE, 0x000000FFUL);
      r92s_bb_set(ROFDM1_TRXPATHENABLE, 0x000000FFUL, (ULONG)((b & 0xF0) | 0x01));
      b = (UCHAR)r92s_bb_get(ROFDM0_TRXPATHENABLE, 0x0000FF00UL);
      r92s_bb_set(ROFDM0_TRXPATHENABLE, 0x0000FF00UL, (ULONG)(b & 0xFB));
   }
}

/* ePHY clock-request workaround (rtl8192se/phy.c rtl92s_phy_switch_ephy_parameter) */
static void ephy_wait(void)
{
   USHORT i;

   for (i = 0; i < 100; i++) {
      if (!(r92s_r8(R92S_MDIO_CTRL) & 0x20))
         break;
      dd_udelay(50);
   }
}

void r8192s_ephy_init(void)
{
   r92s_w32(R92S_DBI_WDATA, 0x00073C11UL);
   r92s_w32(R92S_DBI_CTRL,  0x0002407CUL);

   r92s_w16(R92S_MDIO_DATA, 0x1000);
   r92s_w8(R92S_MDIO_CTRL,  0x20);
   ephy_wait();

   r92s_w16(R92S_MDIO_DATA, 0xA0EB);
   r92s_w8(R92S_MDIO_CTRL,  0x3E);
   ephy_wait();

   r92s_w16(R92S_MDIO_DATA, 0xFF80);
   r92s_w8(R92S_MDIO_CTRL,  0x39);
   ephy_wait();

   r92s_w8(0x0560, 0x00);
}

/* ---- DIG receiver gain ---------------------------------------------------------------------------- */
void r8192s_dig_set(UCHAR igi)
{
   if (igi < 0x17) igi = 0x17;
   if (igi > 0x4E) igi = 0x4E;
   if (igi == g92s_igi)
      return;
   r92s_bb_set(ROFDM0_XAAGCCORE1, 0x0000007FUL, igi);
   if (g92s_rf_type != R92S_RF_1T1R)
      r92s_bb_set(ROFDM0_XBAGCCORE1, 0x0000007FUL, igi);
   g92s_igi = igi;
}

void r8192s_dig_tick(void)
{
   short r;
   UCHAR want;

   if (!g92s_dig_auto)
      return;
   if (!g_joined) {
      r8192s_dig_set(0x20);
      return;
   }
   r = sta_rssi();
   if      (r >= -45) want = 0x3E;
   else if (r >= -55) want = 0x36;
   else if (r >= -65) want = 0x2E;
   else if (r >= -75) want = 0x24;
   else               want = 0x1E;
   if (want > g92s_igi + 2)      want = (UCHAR)(g92s_igi + 2);
   else if (want + 2 < g92s_igi) want = (UCHAR)(g92s_igi - 2);
   r8192s_dig_set(want);
}
