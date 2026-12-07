/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r89_io.c - MMIO, Baseband, RF, MAC indirect memory, and LTE coex I/O
 *            helpers for Realtek RTL8852AE.
 *
 * Derived from Linux drivers/net/wireless/realtek/rtw89/phy.c & mac.c.
 */
#include "r89.h"

static ULONG mask_shift(ULONG mask)
{
    ULONG sh = 0;
    if (!mask)
        return 0;
    while ((mask & 1UL) == 0) {
        mask >>= 1;
        sh++;
    }
    return sh;
}

UCHAR r89_r8(ULONG reg)
{
    return mmio_rd8(reg);
}

USHORT r89_r16(ULONG reg)
{
    return mmio_rd16(reg);
}

ULONG r89_r32(ULONG reg)
{
    return mmio_rd(reg);
}

void r89_w8(ULONG reg, UCHAR v)
{
    mmio_wr8(reg, v);
}

void r89_w16(ULONG reg, USHORT v)
{
    mmio_wr16(reg, v);
}

void r89_w32(ULONG reg, ULONG v)
{
    mmio_wr(reg, v);
}

void r89_w8_set(ULONG reg, UCHAR bits)
{
    mmio_wr8(reg, (UCHAR)(mmio_rd8(reg) | bits));
}

void r89_w8_clr(ULONG reg, UCHAR bits)
{
    mmio_wr8(reg, (UCHAR)(mmio_rd8(reg) & (UCHAR)~bits));
}

void r89_w8_mask(ULONG reg, UCHAR mask, UCHAR val)
{
    ULONG sh = mask_shift((ULONG)mask);
    UCHAR cur = mmio_rd8(reg);
    cur = (UCHAR)((cur & (UCHAR)~mask) | (((ULONG)val << sh) & (ULONG)mask));
    mmio_wr8(reg, cur);
}

void r89_w16_set(ULONG reg, USHORT bits)
{
    mmio_wr16(reg, (USHORT)(mmio_rd16(reg) | bits));
}

void r89_w16_clr(ULONG reg, USHORT bits)
{
    mmio_wr16(reg, (USHORT)(mmio_rd16(reg) & (USHORT)~bits));
}

void r89_w16_mask(ULONG reg, USHORT mask, USHORT val)
{
    ULONG sh = mask_shift((ULONG)mask);
    USHORT cur = mmio_rd16(reg);
    cur = (USHORT)((cur & (USHORT)~mask) | (((ULONG)val << sh) & (ULONG)mask));
    mmio_wr16(reg, cur);
}

void r89_w32_set(ULONG reg, ULONG bits)
{
    mmio_wr(reg, mmio_rd(reg) | bits);
}

void r89_w32_clr(ULONG reg, ULONG bits)
{
    mmio_wr(reg, mmio_rd(reg) & ~bits);
}

void r89_w32_mask(ULONG reg, ULONG mask, ULONG val)
{
    ULONG sh = mask_shift(mask);
    ULONG cur = mmio_rd(reg);
    cur = (cur & ~mask) | ((val << sh) & mask);
    mmio_wr(reg, cur);
}

ULONG r89_r32_mask(ULONG reg, ULONG mask)
{
    ULONG sh = mask_shift(mask);
    return (mmio_rd(reg) & mask) >> sh;
}

/* ---- Baseband registers sit at BAR2 + 0x10000 ---- */

ULONG r89_bb_r32(ULONG reg)
{
    return mmio_rd(R89_BB_BASE + reg);
}

void r89_bb_w32(ULONG reg, ULONG v)
{
    mmio_wr(R89_BB_BASE + reg, v);
}

void r89_bb_set(ULONG reg, ULONG bits)
{
    r89_w32_set(R89_BB_BASE + reg, bits);
}

void r89_bb_clr(ULONG reg, ULONG bits)
{
    r89_w32_clr(R89_BB_BASE + reg, bits);
}

void r89_bb_mask(ULONG reg, ULONG mask, ULONG val)
{
    r89_w32_mask(R89_BB_BASE + reg, mask, val);
}

/* ---- Direct RF access (8852A: path A = BB+0xC000, path B = BB+0xD000) ---- */

ULONG r89_rf_r(int path, ULONG addr, ULONG mask)
{
    ULONG base = (path == 0) ? R89_RF_BASE_A : R89_RF_BASE_B;
    ULONG direct = base + ((addr & 0xFFUL) << 2);
    mask &= R89_RFREG_MASK;
    return r89_r32_mask(R89_BB_BASE + direct, mask);
}

void r89_rf_w(int path, ULONG addr, ULONG mask, ULONG val)
{
    ULONG base = (path == 0) ? R89_RF_BASE_A : R89_RF_BASE_B;
    ULONG direct = base + ((addr & 0xFFUL) << 2);
    mask &= R89_RFREG_MASK;
    r89_w32_mask(R89_BB_BASE + direct, mask, val);
    dd_udelay(1);
}

/* ---- Indirect MAC internal memory access ---- */

ULONG r89_mac_mem_r32(ULONG base, ULONG off)
{
    r89_w32(R_AX_FILTER_MODEL_ADDR, base + off);
    return r89_r32(R_AX_INDIR_ACCESS_ENTRY);
}

void r89_mac_mem_w32(ULONG base, ULONG off, ULONG val)
{
    r89_w32(R_AX_FILTER_MODEL_ADDR, base + off);
    r89_w32(R_AX_INDIR_ACCESS_ENTRY, val);
}

/* ---- LTE coex indirect write (used for Wi-Fi-only grant) ---- */

int r89_write_lte(ULONG off, ULONG val)
{
    int rc = r89_poll8(R_AX_LTE_CTRL + 3UL, 0x20U, 0x20U, 50000UL);
    r89_w32(R_AX_LTE_WDATA, val);
    r89_w32(R_AX_LTE_CTRL, 0xC00F0000UL | (off & 0xFFFFUL));
    return rc;
}

int r89_poll32(ULONG reg, ULONG mask, ULONG expect, ULONG usec_max)
{
    ULONG i;
    ULONG steps = usec_max;
    if (steps < 10UL)
        steps = 10UL;
    for (i = 0; i < steps; i++) {
        if ((r89_r32(reg) & mask) == expect)
            return 0;
        dd_udelay(1);
    }
    return -1;
}

int r89_poll8(ULONG reg, UCHAR mask, UCHAR expect, ULONG usec_max)
{
    ULONG i;
    ULONG steps = usec_max;
    if (steps < 10UL)
        steps = 10UL;
    for (i = 0; i < steps; i++) {
        if ((r89_r8(reg) & mask) == expect)
            return 0;
        dd_udelay(1);
    }
    return -1;
}
