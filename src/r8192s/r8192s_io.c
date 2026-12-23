/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8192s_io.c - Baseband and RF-6052 3-wire serial access for the RTL8191SE / RTL8192SE back end.
 *
 * Ported from Linux rtlwifi rtl8192se/phy.c (rtl92s_phy_query_bb_reg, rtl92s_phy_set_bb_reg,
 * _rtl92s_phy_rf_serial_read, _rtl92s_phy_rf_serial_write; Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8192s.h"

static const USHORT g_hssi1[2]   = { 0x0820, 0x0828 };
static const USHORT g_hssi2[2]   = { 0x0824, 0x082C };
static const USHORT g_lssi[2]    = { 0x0840, 0x0844 };
static const USHORT g_lssi_rb[2] = { 0x08A0, 0x08A4 };
static const USHORT g_hspi_rb[2] = { 0x08B8, 0x08BC };

void r92s_mdelay(USHORT ms)
{
   dd_msleep(ms);
}

static USHORT bit_shift(ULONG mask)
{
   USHORT s = 0;

   if (!mask)
      return 0;
   while (!(mask & 1UL)) {
      mask >>= 1;
      s++;
   }
   return s;
}

void r92s_bb_set(USHORT reg, ULONG mask, ULONG data)
{
   if (mask != 0xFFFFFFFFUL) {
      ULONG v = r92s_r32(reg);

      data = (v & ~mask) | ((data << bit_shift(mask)) & mask);
   }
   r92s_w32(reg, data);
}

ULONG r92s_bb_get(USHORT reg, ULONG mask)
{
   ULONG v = r92s_r32(reg);

   return (v & mask) >> bit_shift(mask);
}

/* 3-wire serial write to RF path A (0) or B (1): 6-bit offset in bits [25:20], 20-bit data in [19:0]. */
void r92s_rf_write(UCHAR path, UCHAR reg, ULONG data)
{
   ULONG v;

   if (path > 1)
      return;
   reg &= 0x3F;
   v = (((ULONG)reg << 20) | (data & 0x000FFFFFUL)) & 0x0FFFFFFFUL;
   r92s_w32(g_lssi[path], v);
}

/* HSSI / PI read from RF path A (0) or B (1) (_rtl92s_phy_rf_serial_read). */
ULONG r92s_rf_read(UCHAR path, UCHAR reg)
{
   ULONG t, t2;

   if (path > 1)
      return 0;
   reg &= 0x3F;
   t  = r92s_r32(g_hssi2[0]);
   t2 = (path == 0) ? t : r92s_r32(g_hssi2[path]);
   t2 = (t2 & ~0x7F800000UL) | ((ULONG)reg << 23) | 0x80000000UL;

   r92s_w32(g_hssi2[0], t & ~0x80000000UL);
   r92s_mdelay(1);
   r92s_w32(g_hssi2[path], t2);
   r92s_mdelay(1);
   r92s_w32(g_hssi2[0], t | 0x80000000UL);
   r92s_mdelay(1);

   if (r92s_r32(g_hssi1[path]) & 0x00000100UL)
      return r92s_r32(g_hspi_rb[path]) & 0x000FFFFFUL;
   return r92s_r32(g_lssi_rb[path]) & 0x000FFFFFUL;
}
