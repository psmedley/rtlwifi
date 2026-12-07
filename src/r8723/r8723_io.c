/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8723_io.c - Register, baseband, and RF-6052 serial access for the RTL8723AE back end.
 *
 * Ported from Linux rtlwifi rtl8723com/phy_common.c (rtl8723_phy_query_bb_reg, rtl8723_phy_set_bb_reg,
 * rtl8723_phy_rf_serial_read, rtl8723_phy_rf_serial_write; Copyright(c) 2009-2014 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8723.h"

#define RFPGA0_XA_HSSI1      0x0820
#define RFPGA0_XA_HSSI2      0x0824
#define RFPGA0_XA_LSSI       0x0840
#define RFPGA0_XA_LSSI_RB    0x08A0
#define TRANSCEIVEA_HSPI_RB  0x08B8

void r8723_mdelay(USHORT ms)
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

void r8723_bb_set(USHORT reg, ULONG mask, ULONG data)
{
   if (mask != 0xFFFFFFFFUL) {
      ULONG v = r23_r32(reg);

      data = (v & ~mask) | ((data << bit_shift(mask)) & mask);
   }
   r23_w32(reg, data);
}

ULONG r8723_bb_get(USHORT reg, ULONG mask)
{
   ULONG v = r23_r32(reg);

   return (v & mask) >> bit_shift(mask);
}

/* 3-wire serial write to RF path A (20-bit data, 8-bit address at bits 27:20). */
void r8723_rf_write(UCHAR reg, ULONG data)
{
   ULONG v = (((ULONG)reg << 20) | (data & 0x000FFFFFUL)) & 0x0FFFFFFFUL;

   r23_w32(RFPGA0_XA_LSSI, v);
}

/* HSSI / PI read from RF path A (rtl8723_phy_rf_serial_read). */
ULONG r8723_rf_read(UCHAR reg)
{
   ULONG t, t2;

   t  = r23_r32(RFPGA0_XA_HSSI2);
   t2 = (t & ~0x7F800000UL) | ((ULONG)reg << 23) | 0x80000000UL;
   r23_w32(RFPGA0_XA_HSSI2, t & ~0x80000000UL);
   r23_w32(RFPGA0_XA_HSSI2, t2);
   r23_w32(RFPGA0_XA_HSSI2, t | 0x80000000UL);
   dd_udelay(120);
   if (r23_r32(RFPGA0_XA_HSSI1) & 0x00000100UL)
      return r23_r32(TRANSCEIVEA_HSPI_RB) & 0x000FFFFFUL;
   return r23_r32(RFPGA0_XA_LSSI_RB) & 0x000FFFFFUL;
}
