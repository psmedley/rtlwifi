/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8822c_phy.c - RTL8822CE Jaguar3 PHY: register tables, DACK / RF init, channel switch (20/40/80 MHz),
 * transmit power (2x2), firmware IQ calibration, receiver gain (DIG).
 *
 * From Linux rtw88 (rtw8822c.c: rtw8822c_phy_set_param, rtw8822c_rf_dac_cal, rtw8822c_rf_x2_check,
 * rtw8822c_thermal_trim, rtw8822c_power_trim, rtw8822c_pa_bias, rtw8822c_config_trx_mode,
 * rtw8822c_set_channel / _bb / _rf / _toggle_igi, rtw8822c_set_tx_power_index, rtw8822c_do_iqk,
 * rtw8822c_adaptivity_init; phy.c rtw_phy_load_tables, rtw_phy_get_2g/5g_tx_power_index;
 * Copyright(c) 2018-2019 Realtek Corporation, GPL-2.0 OR BSD-3-Clause).
 */
#include "drv.h"
#include "r88.h"

#define DACK_SN   100
#define DACK_NREG 16

static ULONG g_rrsr24_22c;
static ULONG g_dack_iv[DACK_SN], g_dack_qv[DACK_SN];
static ULONG g_dack_bk[DACK_NREG], g_dack_rf[2], g_dack_adck[2];
static UCHAR g_txpwr_tbl[2][64];

/* ---- tables ----------------------------------------------------------------------------------------------- */
static void bb_write_22c(USHORT a, ULONG v)
{
   if (a == 0xFE)      r88_mdelay(50);
   else if (a == 0xFD) r88_mdelay(5);
   else if (a == 0xFC) r88_mdelay(1);
   else if (a == 0xFB) dd_udelay(50);
   else if (a == 0xFA) dd_udelay(5);
   else if (a == 0xF9) dd_udelay(1);
   else                rtw_w32(a, v);
}

static void load_rf_22c(UCHAR path, const r88_rf_t *base, USHORT n,
                        const r88_rf_t *patch, USHORT np)
{
   USHORT i, pi = 0;

   for (i = 0; i < n; i++) {
      USHORT a = base[i].a;
      ULONG  v = base[i].v;

      if (pi < np && patch[pi].a == i)
         v = patch[pi++].v;
      if (a == 0xFFE)
         r88_mdelay(50);
      else if (a == 0xFE)
         dd_udelay(100);
      else {
         r88_rf_write_p(path, (UCHAR)a, v);
         dd_udelay(1);
      }
   }
}

static void load_tables_22c(void)
{
   const r22c_rfpatch_t *p;
   USHORT i;

   g88_tblvar = r22c_rf_variant(g88_rfe, g88_cut);
   p = &g22c_rf_patches[g88_tblvar];

   for (i = 0; i < g22c_bb_n; i++)
      bb_write_22c(g22c_bb_tbl[i].a, g22c_bb_tbl[i].v);
   for (i = 0; i < g22c_agc_n; i++)
      rtw_w32(g22c_agc_tbl[i].a, g22c_agc_tbl[i].v);

   /* rtw_load_rfk_table */
   w32_mask(0x1E24, 0x00020000UL, 1UL);
   w32_mask(0x1CD0, 0x10000000UL, 1UL);
   w32_mask(0x1CD0, 0x20000000UL, 1UL);
   w32_mask(0x1CD0, 0x40000000UL, 1UL);
   w32_mask(0x1CD0, 0x80000000UL, 0UL);
   for (i = 0; i < g22c_rfk_n; i++)
      bb_write_22c(g22c_rfk_tbl[i].a, g22c_rfk_tbl[i].v);

   /* rtw8822c_hw_spec.rf_tbl = { &rtw8822c_rf_b_tbl, &rtw8822c_rf_a_tbl }: path B MUST be loaded before path A */
   load_rf_22c(1, g22c_rfb_base, g22c_rfb_n, p->pb, p->npb);
   load_rf_22c(0, g22c_rfa_base, g22c_rfa_n, p->pa, p->npa);
}

static void header_file_init_22c(int pre)
{
   w32_set(0x180C, 0x00000003UL);
   w32_set(0x180C, 0x10000000UL);
   w32_set(0x410C, 0x00000003UL);
   w32_set(0x410C, 0x10000000UL);
   if (pre)
      w32_clr(0x1C3C, 0x00000003UL);
   else
      w32_set(0x1C3C, 0x00000003UL);
}

static void bb_reset_22c(void)
{
   w16_set(REG_SYS_FUNC_EN, 0x0001);
   w16_clr(REG_SYS_FUNC_EN, 0x0001);
   w16_set(REG_SYS_FUNC_EN, 0x0001);
}

static void toggle_igi_22c(void)
{
   ULONG igi = r32_mask(0x1D70, 0x0000007FUL);
   ULONG lo  = igi >= 2UL ? igi - 2UL : 0UL;

   w32_mask(0x1D70, 0x0000007FUL, lo);
   w32_mask(0x1D70, 0x00007F00UL, lo);
   w32_mask(0x1D70, 0x0000007FUL, igi);
   w32_mask(0x1D70, 0x00007F00UL, igi);
}

/* ---- TX/RX path configuration (rtw8822c_config_trx_mode) --------------------------------------------------- */
static void config_trx_mode_22c(UCHAR tx_path, UCHAR rx_path, int is_tx2_path)
{
   if ((tx_path | rx_path) & 0x01)
      w32_mask(0x1800, 0x000FFFFFUL, 0x33312UL);
   else
      w32_mask(0x1800, 0x000FFFFFUL, 0x11111UL);
   if ((tx_path | rx_path) & 0x02)
      w32_mask(0x4100, 0x000FFFFFUL, 0x33312UL);
   else
      w32_mask(0x4100, 0x000FFFFFUL, 0x11111UL);

   /* config_cck_rx_path */
   if (rx_path == 0x03) {
      w32_mask(0x1A2C, 0x00600000UL, 1UL);
      w32_mask(0x1A2C, 0x00060000UL, 1UL);
      w32_mask(0x1A04, 0x0F000000UL, 1UL);
   } else {
      w32_mask(0x1A2C, 0x00060000UL, 0UL);
      w32_mask(0x1A2C, 0x00600000UL, 0UL);
      w32_mask(0x1A04, 0x0F000000UL, rx_path == 0x02 ? 5UL : 0UL);
   }

   /* config_ofdm_rx_path */
   if (rx_path == 0x03) {
      w32_mask(0x1D30, 0x00000300UL, 1UL);
      w32_mask(0x1D30, 0x00600000UL, 1UL);
      w32_mask(0x0C44, 0x00020000UL, 1UL);
      w32_mask(0x0C54, 0x00100000UL, 1UL);
      w32_mask(0x0C38, 0x01000000UL, 1UL);
   } else {
      w32_mask(0x1D30, 0x00000300UL, 0UL);
      w32_mask(0x1D30, 0x00600000UL, 0UL);
      w32_mask(0x0C44, 0x00020000UL, 0UL);
      w32_mask(0x0C54, 0x00100000UL, 0UL);
      w32_mask(0x0C38, 0x01000000UL, 0UL);
   }
   w32_mask(0x0824, 0x0F000000UL, (ULONG)rx_path);
   w32_mask(0x0824, 0x000F0000UL, (ULONG)rx_path);

   /* config_cck_tx_path (tx_path_cck = BB_PATH_A) */
   w32_mask(0x1A04, 0xF0000000UL, is_tx2_path ? 0xCUL : 0x8UL);
   bb_reset_22c();

   /* config_ofdm_tx_path (tx_path = BB_PATH_AB, tx_path_sel_1ss = BB_PATH_A) */
   if (tx_path == 0x01) {
      w32_mask(0x0820, 0x000000FFUL, 0x11UL);
      w32_mask(0x1E2C, 0x000000FFUL, 0x00UL);
   } else if (tx_path == 0x02) {
      w32_mask(0x0820, 0x000000FFUL, 0x12UL);
      w32_mask(0x1E2C, 0x000000FFUL, 0x00UL);
   } else {
      w32_mask(0x0820, 0x000000FFUL, 0x31UL);
      w32_mask(0x1E2C, 0x0000FFFFUL, 0x0400UL);
   }
   bb_reset_22c();
   bb_reset_22c();

   toggle_igi_22c();
}

/* ---- DAC calibration (rtw8822c_rf_dac_cal) ----------------------------------------------------------------- */
static const USHORT g_dack_addrs[DACK_NREG] = {
   0x180C, 0x1810, 0x410C, 0x4110, 0x1C3C, 0x1C24, 0x1D70, 0x09B4,
   0x1A00, 0x1A14, 0x1D58, 0x1C38, 0x1E24, 0x1E28, 0x1860, 0x4160
};

static USHORT dack_wbase(UCHAR path) { return (USHORT)(path ? 0x4100 : 0x1800); }
static USHORT dack_rbase(UCHAR path) { return (USHORT)(path ? 0x4500 : 0x2800); }

static void dack_minmax(ULONG val, ULONG *mn, ULONG *mx)
{
   if (val >= 0x200UL) {
      if (*mn >= 0x200UL) {
         if (*mn > val) *mn = val;
      } else {
         *mn = val;
      }
      if (*mx >= 0x200UL) {
         if (*mx < val) *mx = val;
      }
   } else {
      if (*mn < 0x200UL) {
         if (*mn > val) *mn = val;
      }
      if (*mx >= 0x200UL) {
         *mx = val;
      } else if (*mx < val) {
         *mx = val;
      }
   }
}

static void dack_swap2(ULONG *v1, ULONG *v2)
{
   ULONG t;

   if ((*v1 >= 0x200UL && *v2 >= 0x200UL) || (*v1 < 0x200UL && *v2 < 0x200UL)) {
      if (*v1 > *v2) { t = *v1; *v1 = *v2; *v2 = t; }
   } else if (*v1 < 0x200UL && *v2 >= 0x200UL) {
      t = *v1; *v1 = *v2; *v2 = t;
   }
}

static void dack_sort(ULONG *iv, ULONG *qv)
{
   USHORT i, j;

   for (i = 0; i < DACK_SN - 1; i++) {
      for (j = 0; j < (USHORT)(DACK_SN - 1 - i); j++) {
         dack_swap2(&iv[j], &iv[j + 1]);
         dack_swap2(&qv[j], &qv[j + 1]);
      }
   }
}

static ULONG dack_iq_offset(const ULONG *vec)
{
   ULONG p = 0, m = 0, t;
   USHORT i;

   for (i = 10; i < DACK_SN - 10; i++) {
      if (vec[i] > 0x200UL)
         m += 0x400UL - vec[i];
      else
         p += vec[i];
   }
   if (p > m) {
      t = (p - m) / (ULONG)(DACK_SN - 20);
   } else {
      t = (m - p) / (ULONG)(DACK_SN - 20);
      if (t != 0UL)
         t = 0x400UL - t;
   }
   return t;
}

static int dack_iq_ok(ULONG val)
{
   if (val >= 0x200UL)
      return (0x400UL - val) <= 0x64UL;
   return val <= 0x64UL;
}

static void dack_rf_mode(ULONG *i_out, ULONG *q_out)
{
   ULONG temp, i_min, i_max, q_min, q_max, i_delta, q_delta;
   USHORT i, cnt;

   (void)r88_rf_read_p(0, 0x00);
   (void)r88_rf_read_p(1, 0x00);

   i = 0;
   cnt = 0;
   while (i < DACK_SN && cnt < 10000) {
      cnt++;
      temp = r32_mask(0x2DBC, 0x003FFFFFUL);
      g_dack_iv[i] = (temp & 0x3FF000UL) >> 12;
      g_dack_qv[i] = temp & 0x3FFUL;
      if (dack_iq_ok(g_dack_iv[i]) && dack_iq_ok(g_dack_qv[i]))
         i++;
   }

   cnt = 0;
   do {
      i_min = i_max = g_dack_iv[0];
      q_min = q_max = g_dack_qv[0];
      for (i = 0; i < DACK_SN; i++) {
         dack_minmax(g_dack_iv[i], &i_min, &i_max);
         dack_minmax(g_dack_qv[i], &q_min, &q_max);
      }
      if ((i_max < 0x200UL && i_min < 0x200UL) || (i_max >= 0x200UL && i_min >= 0x200UL))
         i_delta = i_max - i_min;
      else
         i_delta = i_max + (0x400UL - i_min);

      if ((q_max < 0x200UL && q_min < 0x200UL) || (q_max >= 0x200UL && q_min >= 0x200UL))
         q_delta = q_max - q_min;
      else
         q_delta = q_max + (0x400UL - q_min);

      dack_sort(g_dack_iv, g_dack_qv);
      if (i_delta > 5UL || q_delta > 5UL) {
         temp = r32_mask(0x2DBC, 0x003FFFFFUL);
         g_dack_iv[0] = (temp & 0x3FF000UL) >> 12;
         g_dack_qv[0] = temp & 0x3FFUL;
         temp = r32_mask(0x2DBC, 0x003FFFFFUL);
         g_dack_iv[DACK_SN - 1] = (temp & 0x3FF000UL) >> 12;
         g_dack_qv[DACK_SN - 1] = temp & 0x3FFUL;
      } else {
         break;
      }
   } while (cnt++ < 100);

   *i_out = dack_iq_offset(g_dack_iv);
   *q_out = dack_iq_offset(g_dack_qv);
}

static void dack_cal_adc(UCHAR path, ULONG *adc_ic, ULONG *adc_qc)
{
   USHORT base = dack_wbase(path);
   ULONG  psel = path ? 0x80000UL : 0xA0000UL;
   ULONG  ic = 0, qc = 0, temp;
   USHORT i;

   w32_mask((USHORT)(base + 0x30), 0x40000000UL, 0UL);
   if (path == 1)
      rtw_w32((USHORT)(base + 0x30), 0x30DB8041UL);
   rtw_w32((USHORT)(base + 0x60), 0xF0040FF0UL);
   rtw_w32((USHORT)(base + 0x0C), 0xDFF00220UL);
   rtw_w32((USHORT)(base + 0x10), 0x02DD08C4UL);
   rtw_w32((USHORT)(base + 0x0C), 0x10000260UL);
   r88_rf_write_p(0, 0x00, 0x10000UL);
   r88_rf_write_p(1, 0x00, 0x10000UL);
   for (i = 0; i < 10; i++) {
      rtw_w32(0x1C3C, psel + 0x8003UL);
      rtw_w32(0x1C24, 0x00010002UL);
      dack_rf_mode(&ic, &qc);
      if (ic != 0UL) {
         ic = 0x400UL - ic;
         *adc_ic = ic;
      }
      if (qc != 0UL) {
         qc = 0x400UL - qc;
         *adc_qc = qc;
      }
      temp = (ic & 0x3FFUL) | ((qc & 0x3FFUL) << 10);
      rtw_w32((USHORT)(base + 0x68), temp);
      g_dack_adck[path] = temp;
      rtw_w32(0x1C3C, psel + 0x8103UL);
      dack_rf_mode(&ic, &qc);
      if (ic >= 0x200UL) ic = 0x400UL - ic;
      if (qc >= 0x200UL) qc = 0x400UL - qc;
      if (ic < 5UL && qc < 5UL)
         break;
   }
   rtw_w32(0x1C3C, 0x00000003UL);
   rtw_w32((USHORT)(base + 0x0C), 0x10000260UL);
   rtw_w32((USHORT)(base + 0x10), 0x02D508C4UL);
   r88_rf_mask_p(path, 0x8F, 0x00002000UL, 1UL);
}

static void dack_step1(UCHAR path)
{
   USHORT base = dack_wbase(path);
   USHORT rbase = dack_rbase(path);

   rtw_w32((USHORT)(base + 0x68), g_dack_adck[path]);
   rtw_w32((USHORT)(base + 0x0C), 0xDFF00220UL);
   if (path == 0) {
      rtw_w32((USHORT)(base + 0x60), 0xF0040FF0UL);
      rtw_w32(0x1C38, 0xFFFFFFFFUL);
   }
   rtw_w32((USHORT)(base + 0x10), 0x02D508C5UL);
   rtw_w32(0x09B4, 0xDB66DB00UL);
   rtw_w32((USHORT)(base + 0xB0), 0x0A11FB88UL);
   rtw_w32((USHORT)(base + 0xBC), 0x0008FF81UL);
   rtw_w32((USHORT)(base + 0xC0), 0x0003D208UL);
   rtw_w32((USHORT)(base + 0xCC), 0x0A11FB88UL);
   rtw_w32((USHORT)(base + 0xD8), 0x0008FF81UL);
   rtw_w32((USHORT)(base + 0xDC), 0x0003D208UL);
   rtw_w32((USHORT)(base + 0xB8), 0x60000000UL);
   r88_mdelay(2);
   rtw_w32((USHORT)(base + 0xBC), 0x000AFF8DUL);
   r88_mdelay(2);
   rtw_w32((USHORT)(base + 0xB0), 0x0A11FB89UL);
   rtw_w32((USHORT)(base + 0xCC), 0x0A11FB89UL);
   r88_mdelay(1);
   rtw_w32((USHORT)(base + 0xB8), 0x62000000UL);
   rtw_w32((USHORT)(base + 0xD4), 0x62000000UL);
   r88_mdelay(20);
   r88_hw_ready_mask((USHORT)(rbase + 0x08), 0x007FFF80UL, 0xFFFFUL);
   r88_hw_ready_mask((USHORT)(rbase + 0x34), 0x007FFF80UL, 0xFFFFUL);
   rtw_w32((USHORT)(base + 0xB8), 0x02000000UL);
   r88_mdelay(1);
   rtw_w32((USHORT)(base + 0xBC), 0x0008FF87UL);
   rtw_w32(0x09B4, 0xDB6DB600UL);
   rtw_w32((USHORT)(base + 0x10), 0x02D508C5UL);
   rtw_w32((USHORT)(base + 0xBC), 0x0008FF87UL);
   rtw_w32((USHORT)(base + 0x60), 0xF0000000UL);
}

static void dack_step2(UCHAR path, ULONG *ic_out, ULONG *qc_out)
{
   USHORT base = dack_wbase(path);
   ULONG  ic = 0, qc = 0;

   w32_mask((USHORT)(base + 0xBC), 0xF0000000UL, 0UL);
   w32_mask((USHORT)(base + 0xC0), 0x0000000FUL, 8UL);
   w32_mask((USHORT)(base + 0xD8), 0xF0000000UL, 0UL);
   w32_mask((USHORT)(base + 0xDC), 0x0000000FUL, 8UL);

   rtw_w32(0x1B00, 0x00000008UL);
   rtw_w8(0x1BCC, 0x3F);
   rtw_w32((USHORT)(base + 0x0C), 0xDFF00220UL);
   rtw_w32((USHORT)(base + 0x10), 0x02D508C5UL);
   rtw_w32(0x1C3C, 0x00088103UL);

   dack_rf_mode(&ic, &qc);
   if (ic != 0UL) ic = 0x400UL - ic;
   if (qc != 0UL) qc = 0x400UL - qc;
   if (ic < 0x300UL)
      ic = (ic * 12UL) / 5UL + 0x80UL;
   else
      ic = 0x7FUL - ((0x400UL - ic) * 12UL) / 5UL;
   if (qc < 0x300UL)
      qc = (qc * 12UL) / 5UL + 0x80UL;
   else
      qc = 0x7FUL - ((0x400UL - qc) * 12UL) / 5UL;

   *ic_out = ic;
   *qc_out = qc;
}

static void dack_step3(UCHAR path, ULONG adc_ic, ULONG adc_qc,
                       ULONG *ic_io, ULONG *qc_io)
{
   USHORT base = dack_wbase(path);
   USHORT rbase = dack_rbase(path);
   ULONG  ic = *ic_io, qc = *qc_io, temp;

   rtw_w32((USHORT)(base + 0x0C), 0xDFF00220UL);
   rtw_w32((USHORT)(base + 0x10), 0x02D508C5UL);
   rtw_w32(0x09B4, 0xDB66DB00UL);
   rtw_w32((USHORT)(base + 0xB0), 0x0A11FB88UL);
   rtw_w32((USHORT)(base + 0xBC), 0xC008FF81UL);
   rtw_w32((USHORT)(base + 0xC0), 0x0003D208UL);
   w32_mask((USHORT)(base + 0xBC), 0xF0000000UL, ic & 0x0FUL);
   w32_mask((USHORT)(base + 0xC0), 0x0000000FUL, (ic & 0xF0UL) >> 4);
   rtw_w32((USHORT)(base + 0xCC), 0x0A11FB88UL);
   rtw_w32((USHORT)(base + 0xD8), 0xE008FF81UL);
   rtw_w32((USHORT)(base + 0xDC), 0x0003D208UL);
   w32_mask((USHORT)(base + 0xD8), 0xF0000000UL, qc & 0x0FUL);
   w32_mask((USHORT)(base + 0xDC), 0x0000000FUL, (qc & 0xF0UL) >> 4);
   rtw_w32((USHORT)(base + 0xB8), 0x60000000UL);
   r88_mdelay(2);
   w32_mask((USHORT)(base + 0xBC), 0x0000000EUL, 0x6UL);
   r88_mdelay(2);
   rtw_w32((USHORT)(base + 0xB0), 0x0A11FB89UL);
   rtw_w32((USHORT)(base + 0xCC), 0x0A11FB89UL);
   r88_mdelay(1);
   rtw_w32((USHORT)(base + 0xB8), 0x62000000UL);
   rtw_w32((USHORT)(base + 0xD4), 0x62000000UL);
   r88_mdelay(20);
   r88_hw_ready_mask((USHORT)(rbase + 0x24), 0x07F80000UL, ic & 0xFFUL);
   r88_hw_ready_mask((USHORT)(rbase + 0x50), 0x07F80000UL, qc & 0xFFUL);
   rtw_w32((USHORT)(base + 0xB8), 0x02000000UL);
   r88_mdelay(1);
   w32_mask((USHORT)(base + 0xBC), 0x0000000EUL, 0x3UL);
   rtw_w32(0x09B4, 0xDB6DB600UL);

   temp = ((adc_ic + 0x10UL) & 0x3FFUL) | (((adc_qc + 0x10UL) & 0x3FFUL) << 10);
   rtw_w32((USHORT)(base + 0x68), temp);
   rtw_w32((USHORT)(base + 0x10), 0x02D508C5UL);
   rtw_w32((USHORT)(base + 0x60), 0xF0000000UL);
   dack_rf_mode(&ic, &qc);
   if (ic >= 0x10UL) ic -= 0x10UL; else ic = 0x400UL - (0x10UL - ic);
   if (qc >= 0x10UL) qc -= 0x10UL; else qc = 0x400UL - (0x10UL - qc);
   if (ic >= 0x200UL) ic = 0x400UL - ic;
   if (qc >= 0x200UL) qc = 0x400UL - qc;
   *ic_io = ic;
   *qc_io = qc;
}

static void dack_step4(UCHAR path)
{
   USHORT base = dack_wbase(path);

   rtw_w32((USHORT)(base + 0x68), 0UL);
   rtw_w32((USHORT)(base + 0x10), 0x02D508C4UL);
   w32_mask((USHORT)(base + 0xBC), 0x00000001UL, 0UL);
   w32_mask((USHORT)(base + 0x30), 0x40000000UL, 1UL);
}

static void rf_dac_cal_22c(void)
{
   ULONG  ic = 0, qc = 0;
   ULONG  adc_ic[2] = { 0, 0 }, adc_qc[2] = { 0, 0 };
   USHORT i;
   UCHAR  path;

   for (i = 0; i < DACK_NREG; i++)
      g_dack_bk[i] = rtw_r32(g_dack_addrs[i]);
   g_dack_rf[0] = r88_rf_read_p(0, 0x8F);
   g_dack_rf[1] = r88_rf_read_p(1, 0x8F);

   /* rtw8822c_dac_bb_setting */
   w32_mask(0x1D58, 0x00000FF8UL, 0x1FFUL);
   w32_mask(0x1A00, 0x00000003UL, 0x2UL);
   w32_mask(0x1A14, 0x00000300UL, 0x3UL);
   rtw_w32(0x1D70, 0x7E7E7E7EUL);
   w32_mask(0x180C, 0x00000003UL, 0UL);
   w32_mask(0x410C, 0x00000003UL, 0UL);
   rtw_w32(0x1B00, 0x00000008UL);
   rtw_w8(0x1BCC, 0x3F);
   rtw_w32(0x1B00, 0x0000000AUL);
   rtw_w8(0x1BCC, 0x3F);
   w32_mask(0x1E24, 0x80000000UL, 0UL);
   w32_mask(0x1E28, 0x0000000FUL, 3UL);

   for (path = 0; path < 2; path++) {
      dack_cal_adc(path, &adc_ic[path], &adc_qc[path]);
      for (i = 0; i < 10; i++) {
         dack_step1(path);
         dack_step2(path, &ic, &qc);
         dack_step3(path, adc_ic[path], adc_qc[path], &ic, &qc);
         if (ic < 5UL && qc < 5UL)
            break;
      }
      dack_step4(path);
   }

   rtw_w32(0x1B00, 0x00000008UL);
   w32_mask(0x4130, 0x40000000UL, 1UL);
   rtw_w8(0x1BCC, 0x00);
   rtw_w32(0x1B00, 0x0000000AUL);
   rtw_w8(0x1BCC, 0x00);

   for (i = 0; i < DACK_NREG; i++)
      rtw_w32(g_dack_addrs[i], g_dack_bk[i]);
   r88_rf_write_p(0, 0x8F, g_dack_rf[0]);
   r88_rf_write_p(1, 0x8F, g_dack_rf[1]);
}

/* ---- RF post-init trims (rtw8822c_rf_x2_check / thermal_trim / power_trim / pa_bias) ----------------------- */
static void rf_x2_check_22c(void)
{
   r88_mdelay(1);
   if ((r88_rf_read_p(0, 0xB8) >> 15) & 1UL) {
      r88_rf_write_p(0, 0xB8, 0xC4440UL);
      r88_rf_write_p(0, 0xBA, 0x6840DUL);
      r88_rf_write_p(0, 0xB8, 0x80440UL);
      r88_mdelay(1);
   }
}

static void thermal_trim_22c(void)
{
   static const USHORT addr[2] = { 0x1EF, 0x1B0 };
   UCHAR path, v, th;

   for (path = 0; path < 2; path++) {
      if (r88_ef_phys(addr[path], &v) || v == 0xFF)
         return;
      th = (UCHAR)(((v >> 1) & 0x07) | ((v & 0x01) << 3));
      r88_rf_mask_p(path, 0x43, 0x000F0000UL, (ULONG)th);
   }
}

static void power_trim_22c(void)
{
   static const USHORT ef2g[3] = { 0x1D4, 0x1EE, 0x1D2 };
   static const USHORT ef5g[2][5] = {
      { 0x1EC, 0x1E8, 0x1E4, 0x1E0, 0x1DC },
      { 0x1EB, 0x1E7, 0x1E3, 0x1DF, 0x1DB }
   };
   static const UCHAR seq_idx[15] = { 0, 1, 2, 2, 3, 4, 5, 6, 7, 3, 4, 5, 6, 7, 7 };
   UCHAR gain[2][8];
   UCHAR i, path, v;
   int   set = 0;

   fmemset((UCHAR FAR *)gain, 0, sizeof(gain));
   for (i = 0; i < 3; i++) {
      if (!r88_ef_phys(ef2g[i], &v) && v != 0xFF) {
         set = 1;
         gain[0][i] = (UCHAR)(v & 0x0F);
         gain[1][i] = (UCHAR)((v >> 4) & 0x0F);
      }
   }
   for (i = 0; i < 5; i++) {
      for (path = 0; path < 2; path++) {
         if (!r88_ef_phys(ef5g[path][i], &v) && v != 0xFF) {
            set = 1;
            gain[path][3 + i] = (UCHAR)(v & 0x1F);
         }
      }
   }
   if (set) {
      for (path = 0; path < 2; path++) {
         r88_rf_mask_p(path, 0xEE, 0x00080000UL, 1UL);
         for (i = 0; i < 15; i++) {
            r88_rf_write_p(path, 0x33, (ULONG)i);
            r88_rf_write_p(path, 0x3F, (ULONG)gain[path][seq_idx[i]]);
         }
         r88_rf_mask_p(path, 0xEE, 0x00080000UL, 0UL);
      }
   }
   w32_mask(0x0A70, 0x000003FFUL, 0x000003FFUL);
}

static void pa_bias_22c(void)
{
   static const USHORT ef2g[2] = { 0x1D6, 0x1D5 };
   static const USHORT ef5g[2] = { 0x1D8, 0x1D7 };
   UCHAR path, v;

   for (path = 0; path < 2; path++) {
      if (r88_ef_phys(ef2g[path], &v) || v == 0xFF)
         return;
      r88_rf_mask_p(path, 0x60, 0x0000F000UL, (ULONG)(v & 0x0F));
   }
   for (path = 0; path < 2; path++) {
      if (!r88_ef_phys(ef5g[path], &v))
         r88_rf_mask_p(path, 0x60, 0x000F0000UL, (ULONG)(v & 0x0F));
   }
}

/* rtw8822c_phy_set_param */
void r22c_phy_set_param(void)
{
   UCHAR cap, u_msb, u_lsb, l_msb, l_lsb;

   w8_set(REG_SYS_FUNC_EN, 0x03);
   w8_set(REG_RF_CTRL, 0x07);
   w32_set(REG_WLRF1, 0x07000000UL);

   w32_mask(0x0A70, 0x000003FFUL, 0x000003FFUL);           /* disable low-rate DPD                         */

   header_file_init_22c(1);
   load_tables_22c();

   cap = (UCHAR)(g88_xtal & 0x7F);
   w32_mask(0x1040, 0x00FFFC00UL, (ULONG)cap | ((ULONG)cap << 7));

   header_file_init_22c(0);

   config_trx_mode_22c(0x03, 0x03, 0);

   /* rtw8822c_adaptivity_init */
   w32_mask(0x084C, 0x00FF0000UL, 0xFFUL);
   w32_mask(0x084C, 0xFF000000UL, 0xFFUL);
   w32_clr(REG_TX_PTCL_CTRL, 0x00008000UL);
   w32_set(0x0524, 0x00000800UL);
   w32_clr(0x0844, 0x60000000UL);

   /* CCK gain bounds for query_phy_status_page0 */
   u_msb = (UCHAR)r32_mask(0x1A98, 0x0000C000UL);
   u_lsb = (UCHAR)r32_mask(0x1AA8, 0x000F0000UL);
   l_msb = (UCHAR)r32_mask(0x1A98, 0x000000C0UL);
   l_lsb = (UCHAR)r32_mask(0x1A70, 0x0F000000UL);
   g88_cck_gi_u_bnd = (UCHAR)((u_msb << 4) | u_lsb);
   g88_cck_gi_l_bnd = (UCHAR)((l_msb << 4) | l_lsb);

   /* rtw8822c_rf_init */
   rf_dac_cal_22c();
   rf_x2_check_22c();
   thermal_trim_22c();
   power_trim_22c();
   pa_bias_22c();

   g88_igi = (UCHAR)(rtw_r32(0x1D70) & 0x7FUL);
   g_rrsr24_22c = rtw_r32(REG_RRSR);
   g88_band = 2;
}

/* ---- channel switch (rtw8822c_set_channel) ----------------------------------------------------------------- */
static void rstb_3wire_22c(int enable)
{
   if (enable) {
      w32_mask(0x1C90, 0x00000100UL, 1UL);
      w32_mask(0x1830, 0x20000000UL, 1UL);
      w32_mask(0x4130, 0x20000000UL, 1UL);
   } else {
      w32_mask(0x1C90, 0x00000100UL, 0UL);
   }
}

static void set_channel_rf_22c(UCHAR ch, UCHAR bw)
{
   ULONG r18 = r88_rf_read_p(0, 0x18);
   ULONG rxbb;
   UCHAR path;

   r18 &= ~(0x00010300UL | 0x000000FFUL | 0x00060000UL | 0x00003000UL);
   if (ch > 14)
      r18 |= 0x00010100UL;
   r18 |= (ULONG)ch;
   if (ch >= 149)
      r18 |= 0x00040000UL;
   else if (ch >= 100 && ch <= 144)
      r18 |= 0x00020000UL;

   if (bw == 2) {
      r18 |= 0x00001000UL;
      rxbb = 0x08UL;
   } else if (bw == 1) {
      r18 |= 0x00002000UL;
      rxbb = 0x10UL;
   } else {
      r18 |= 0x00003000UL;
      rxbb = 0x18UL;
   }

   rstb_3wire_22c(0);
   for (path = 0; path < 2; path++) {
      r88_rf_mask_p(path, 0xEE, 0x00000004UL, 1UL);
      r88_rf_mask_p(path, 0x33, 0x0000001FUL, 0x12UL);
      r88_rf_write_p(path, 0x3F, rxbb);
      r88_rf_mask_p(path, 0xEE, 0x00000004UL, 0UL);
   }
   r88_rf_write_p(0, 0x18, r18);
   r88_rf_write_p(1, 0x18, r18);
   rstb_3wire_22c(1);
}

static void set_channel_bb_22c(UCHAR ch, UCHAR bw, UCHAR idx)
{
   if (ch <= 14) {
      w32_clr(0x1A14, 0x00000300UL);
      w32_set(0x1A9C, 0x00100000UL);
      w32_clr(REG_CCK_CHECK, 0x00000080UL);
      w32_clr(0x1A80, 0x00040000UL);
      w32_mask(0x1C80, 0x3F000000UL, 0x0FUL);

      if (bw == 1) {
         w32_mask(0x18AC, 0x0000F000UL, 0x4UL);
         w32_mask(0x41AC, 0x0000F000UL, 0x4UL);
         w32_mask(0x18AC, 0x000001F0UL, 0x0UL);
         w32_mask(0x41AC, 0x000001F0UL, 0x0UL);
      } else {
         w32_mask(0x18AC, 0x0000F000UL, 0x5UL);
         w32_mask(0x41AC, 0x0000F000UL, 0x5UL);
         w32_mask(0x18AC, 0x000001F0UL, 0x6UL);
         w32_mask(0x41AC, 0x000001F0UL, 0x6UL);
      }
      if (ch == 13 || ch == 14)
         w32_mask(0x0C30, 0x00000FFFUL, 0x969UL);
      else if (ch == 11 || ch == 12)
         w32_mask(0x0C30, 0x00000FFFUL, 0x96AUL);
      else
         w32_mask(0x0C30, 0x00000FFFUL, 0x9AAUL);

      if (ch == 14) {
         w32_mask(0x1A20, 0xFFFF0000UL, 0x3DA0UL);
         rtw_w32(0x1A24, 0x4962C931UL);
         w32_mask(0x1A28, 0x0000FFFFUL, 0x6AA3UL);
         w32_mask(0x1A98, 0xFFFF0000UL, 0xAA7BUL);
         w32_mask(0x1A9C, 0x0000FFFFUL, 0xF3D7UL);
         rtw_w32(0x1AA0, 0x00000000UL);
         rtw_w32(0x1AAC, 0xFF012455UL);
         rtw_w32(0x1AB0, 0x0000FFFFUL);
      } else {
         w32_mask(0x1A20, 0xFFFF0000UL, 0x5284UL);
         rtw_w32(0x1A24, 0x3E18FEC8UL);
         w32_mask(0x1A28, 0x0000FFFFUL, 0x0A88UL);
         w32_mask(0x1A98, 0xFFFF0000UL, 0xACC4UL);
         w32_mask(0x1A9C, 0x0000FFFFUL, 0xC8B2UL);
         rtw_w32(0x1AA0, 0x00FAF0DEUL);
         rtw_w32(0x1AAC, 0x00122344UL);
         rtw_w32(0x1AB0, 0x0FFFFFFFUL);
      }
      w32_mask(0x0808, 0x00000070UL, ch == 13 ? 3UL : 1UL);
   } else {
      ULONG agc_ofdm;

      w32_set(0x1A80, 0x00040000UL);
      w32_set(REG_CCK_CHECK, 0x00000080UL);
      w32_set(0x1A14, 0x00000300UL);
      w32_clr(0x1A9C, 0x00100000UL);
      w32_mask(0x1C80, 0x3F000000UL, 0x22UL);
      w32_mask(0x0808, 0x00000070UL, 3UL);

      if (ch <= 64)       agc_ofdm = 1UL;
      else if (ch <= 144) agc_ofdm = 2UL;
      else                agc_ofdm = 3UL;
      w32_mask(0x18AC, 0x000001F0UL, agc_ofdm);
      w32_mask(0x41AC, 0x000001F0UL, agc_ofdm);

      if (ch >= 36 && ch <= 51)        w32_mask(0x0C30, 0x00000FFFUL, 0x494UL);
      else if (ch >= 52 && ch <= 55)   w32_mask(0x0C30, 0x00000FFFUL, 0x493UL);
      else if (ch >= 56 && ch <= 111)  w32_mask(0x0C30, 0x00000FFFUL, 0x453UL);
      else if (ch >= 112 && ch <= 119) w32_mask(0x0C30, 0x00000FFFUL, 0x452UL);
      else if (ch >= 120 && ch <= 172) w32_mask(0x0C30, 0x00000FFFUL, 0x412UL);
      else                             w32_mask(0x0C30, 0x00000FFFUL, 0x411UL);
   }

   if (bw == 1) {
      w32_mask(0x1A00, 0x00000010UL, idx == 1 ? 1UL : 0UL);
      w32_mask(0x09B0, 0x0000000FUL, 0x5UL);
      w32_mask(0x09B0, 0x000000C0UL, 0x0UL);
      w32_mask(0x09B0, 0x0000FF00UL, (ULONG)idx | ((ULONG)idx << 4));
      w32_mask(0x1ABC, 0x40000000UL, 1UL);
      w32_mask(0x088C, 0x0000F000UL, 1UL);
      w32_mask(0x0CBC, 0x00200000UL, 1UL);
   } else if (bw == 2) {
      w32_mask(0x09B0, 0x0000000FUL, 0xAUL);
      w32_mask(0x09B0, 0x000000C0UL, 0x0UL);
      w32_mask(0x09B0, 0x0000FF00UL, (ULONG)idx | ((ULONG)idx << 4));
      w32_mask(0x088C, 0x0000F000UL, 6UL);
      w32_mask(0x0CBC, 0x00200000UL, 1UL);
   } else {
      w32_mask(0x0810, 0x00003FF0UL, 0x19BUL);
      w32_mask(0x09B0, 0x0000000FUL, 0x0UL);
      w32_mask(0x09B0, 0x0000FFC0UL, 0x0UL);
      w32_mask(0x09B4, 0x00000700UL, 0x7UL);
      w32_mask(0x09B4, 0x00700000UL, 0x6UL);
      w32_mask(0x1ABC, 0x40000000UL, 0UL);
      w32_mask(0x088C, 0x0000F000UL, 1UL);
      w32_mask(0x0CBC, 0x00200000UL, 0UL);
   }
}

/* ---- transmit power (rtw8822c_set_tx_power_index; txgi_factor = 2, max_power_index = 0x7F) ----------------- */
static int sx4_22c(UCHAR n)
{
   n &= 0x0F;
   return (n & 8) ? (int)n - 16 : (int)n;
}

static UCHAR clamp_22c(int v)
{
   if (v < 0) v = 0;
   if (v > 0x7F) v = 0x7F;
   return (UCHAR)v;
}

static UCHAR grp_22c(UCHAR ch)
{
   if (ch <= 14) {
      if (ch <= 2) return 0;
      if (ch <= 5) return 1;
      if (ch <= 8) return 2;
      if (ch <= 11) return 3;
      return 4;
   }
   if (ch <= 42) return 0;
   if (ch <= 50) return 1;
   if (ch <= 58) return 2;
   if (ch <= 64) return 3;
   if (ch <= 106) return 4;
   if (ch <= 114) return 5;
   if (ch <= 122) return 6;
   if (ch <= 130) return 7;
   if (ch <= 138) return 8;
   if (ch <= 144) return 9;
   if (ch <= 155) return 10;
   if (ch <= 161) return 11;
   if (ch <= 171) return 12;
   return 13;
}

static int dpd_diff_22c(UCHAR r)
{
   /* DIS_DPD_RATEALL: -6 * txgi_factor (-12) on 6M, 9M, MCS0/1, MCS8/9, VHT1S 0/1, VHT2S 0/1 */
   if (r == 4 || r == 5 || r == 12 || r == 13 || r == 20 || r == 21 ||
       r == 44 || r == 45 || r == 54 || r == 55)
      return -12;
   return 0;
}

static void txpower_22c(UCHAR ch, UCHAR bw)
{
   static const USHORT off2g[2] = { 0x10, 0x3A };
   static const USHORT off5g[2] = { 0x22, 0x4C };
   UCHAR g = grp_22c(ch), path, r;
   UCHAR ref_cck[2], ref_ofdm[2];
   signed char diff[4];

   if (!g88_ef_ok)
      return;

   for (path = 0; path < 2; path++) {
      if (ch <= 14) {
         USHORT o = off2g[path];
         UCHAR  cck = g88_ef[o + (ch == 14 ? 5 : g)];
         UCHAR  base = g88_ef[o + 6 + g];
         UCHAR  d1 = g88_ef[o + 11];
         UCHAR  d2 = g88_ef[o + 12];

         if (cck == 0xFF || base == 0xFF)
            return;
         for (r = 0; r < 4; r++)
            g_txpwr_tbl[path][r] = clamp_22c((int)cck);
         for (r = 4; r < 12; r++)
            g_txpwr_tbl[path][r] = clamp_22c((int)base + 2 * sx4_22c(d1) + dpd_diff_22c(r));
         for (r = 12; r < 28; r++) {
            int p = (int)base;
            if (bw == 0) {
               p += 2 * sx4_22c((UCHAR)(d1 >> 4));
               if (r >= 20)
                  p += 2 * sx4_22c(d2);
            } else if (r >= 20) {
               p += 2 * sx4_22c((UCHAR)(d2 >> 4));
            }
            g_txpwr_tbl[path][r] = clamp_22c(p + dpd_diff_22c(r));
         }
         for (r = 44; r < 64; r++) {
            int p = (int)base;
            if (bw == 0) {
               p += 2 * sx4_22c((UCHAR)(d1 >> 4));
               if (r >= 54)
                  p += 2 * sx4_22c(d2);
            } else if (r >= 54) {
               p += 2 * sx4_22c((UCHAR)(d2 >> 4));
            }
            g_txpwr_tbl[path][r] = clamp_22c(p + dpd_diff_22c(r));
         }
      } else {
         USHORT o = off5g[path];
         UCHAR  base = g88_ef[o + g];
         UCHAR  base80 = (UCHAR)((g < 13 && g88_ef[o + g + 1] != 0xFF) ?
                                 (((USHORT)base + (USHORT)g88_ef[o + g + 1]) >> 1) : base);
         UCHAR  d1 = g88_ef[o + 14];
         UCHAR  d2 = g88_ef[o + 15];
         UCHAR  v1 = g88_ef[o + 20];
         UCHAR  v2 = g88_ef[o + 21];

         if (base == 0xFF)
            return;
         for (r = 0; r < 4; r++)
            g_txpwr_tbl[path][r] = clamp_22c((int)base);
         for (r = 4; r < 12; r++)
            g_txpwr_tbl[path][r] = clamp_22c((int)base + 2 * sx4_22c(d1) + dpd_diff_22c(r));
         for (r = 12; r < 28; r++) {
            int p = (int)base;
            if (bw == 0) {
               p += 2 * sx4_22c((UCHAR)(d1 >> 4));
               if (r >= 20)
                  p += 2 * sx4_22c(d2);
            } else if (r >= 20) {
               p += 2 * sx4_22c((UCHAR)(d2 >> 4));
            }
            g_txpwr_tbl[path][r] = clamp_22c(p + dpd_diff_22c(r));
         }
         for (r = 44; r < 64; r++) {
            int p = (bw == 2) ? (int)base80 : (int)base;
            if (bw == 0) {
               p += 2 * sx4_22c((UCHAR)(d1 >> 4));
               if (r >= 54)
                  p += 2 * sx4_22c(d2);
            } else if (bw == 1) {
               if (r >= 54)
                  p += 2 * sx4_22c((UCHAR)(d2 >> 4));
            } else {
               p += 2 * sx4_22c((UCHAR)(v1 >> 4));
               if (r >= 54)
                  p += 2 * sx4_22c((UCHAR)(v2 >> 4));
            }
            g_txpwr_tbl[path][r] = clamp_22c(p + dpd_diff_22c(r));
         }
      }
   }

   g88_txp_cck  = g_txpwr_tbl[0][3];
   g88_txp_ofdm = g_txpwr_tbl[0][11];
   g88_txp_ht   = g_txpwr_tbl[0][19];

   ref_cck[0]  = g_txpwr_tbl[0][3];
   ref_cck[1]  = g_txpwr_tbl[1][3];
   ref_ofdm[0] = g_txpwr_tbl[0][19];
   ref_ofdm[1] = g_txpwr_tbl[1][19];

   /* rtw8822c_set_write_tx_power_ref */
   w32_mask(0x1C90, 0x00008000UL, 0UL);
   w32_mask(0x18A0, 0x007F0000UL, (ULONG)ref_cck[0]);
   w32_mask(0x1C90, 0x00008000UL, 0UL);
   w32_mask(0x41A0, 0x007F0000UL, (ULONG)ref_cck[1]);
   w32_mask(0x1C90, 0x00008000UL, 0UL);
   w32_mask(0x18E8, 0x0001FC00UL, (ULONG)ref_ofdm[0]);
   w32_mask(0x1C90, 0x00008000UL, 0UL);
   w32_mask(0x41E8, 0x0001FC00UL, (ULONG)ref_ofdm[1]);

   /* rtw8822c_set_tx_power_diff for CCK/OFDM/HT 1S-2S (0..27) and VHT 1S-2S (44..63) */
   for (r = 0; r < 64; r++) {
      int da, db;

      if (r == 28)
         r = 44;
      if (r < 4) {
         da = (int)g_txpwr_tbl[0][r] - (int)ref_cck[0];
         db = (int)g_txpwr_tbl[1][r] - (int)ref_cck[1];
      } else {
         da = (int)g_txpwr_tbl[0][r] - (int)ref_ofdm[0];
         db = (int)g_txpwr_tbl[1][r] - (int)ref_ofdm[1];
      }
      diff[r & 3] = (signed char)(da < db ? da : db);
      if ((r & 3) == 3) {
         ULONG v = ((ULONG)(diff[0] & 0x7F)) |
                   ((ULONG)(diff[1] & 0x7F) << 8) |
                   ((ULONG)(diff[2] & 0x7F) << 16) |
                   ((ULONG)(diff[3] & 0x7F) << 24);
         w32_mask(0x1C90, 0x00008000UL, 0UL);
         rtw_w32((USHORT)(0x3A00 + (r & 0xFC)), v);
      }
   }
}

void r22c_set_chan_bw(UCHAR ch, UCHAR bw, UCHAR idx)
{
   UCHAR band = (UCHAR)(ch > 14);

   if (band != g88_band)
      rtw_w32(REG_RRSR, band ? 0x00000150UL : g_rrsr24_22c);
   set_channel_bb_22c(ch, bw, idx);
   r88_set_channel_mac(ch, bw, idx);
   set_channel_rf_22c(ch, bw);
   toggle_igi_22c();
   txpower_22c(ch, bw);
   g88_channel = ch;
   g88_bw = bw;
   g88_band = band;
}

/* ---- IQ calibration (rtw8822c_rfk_power_save + rtw8822c_do_iqk) -------------------------------------------- */
static void rfk_power_save_22c(int save)
{
   UCHAR path;

   for (path = 0; path < 2; path++) {
      w32_mask(0x1B00, 0x00000006UL, (ULONG)path);
      w32_mask(0x1B08, 0x00000080UL, save ? 0UL : 1UL);
   }
}

void r22c_iqk(void)
{
   static UCHAR body[1];
   ULONG  t0;
   USHORT n;

   if (!g88_iqk_mode)
      return;
   rfk_power_save_22c(0);
   body[0] = 1;                                            /* IQK_SET_CLEAR = 1                                */
   g88_iqk_n++;
   t0 = dd_ms();
   if (h2c_pkt(0x0E, (UCHAR FAR *)body, 1)) {
      rfk_power_save_22c(1);
      return;
   }
   for (n = 0; n < 15; n++) {                              /* up to 300 ms (20 ms poll) for 0x2D9C == 0xAA     */
      if (rtw_r8(0x2D9C) == 0xAA)
         break;
      hw_service();
      r88_mdelay(20);
   }
   rtw_w8(0x1B10, 0x00);                                   /* REG_IQKSTAT                                      */
   rfk_power_save_22c(1);
   g88_iqk_ms = (USHORT)(dd_ms() - t0);
   if (n < 15)
      g88_iqk_ok++;
}

/* ---- DIG (0x1D70: path A bits 6:0, path B bits 14:8) ------------------------------------------------------- */
void r22c_dig_set(UCHAR v)
{
   if (v == g88_igi)
      return;
   w32_mask(0x1D70, 0x0000007FUL, (ULONG)v);
   w32_mask(0x1D70, 0x00007F00UL, (ULONG)v);
   g88_igi = v;
}
