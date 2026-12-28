/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * pci.c - PCI discovery and configuration (through the MAC32 services of PROTMAN), flat 32-bit
 * register-BAR MMIO (8/16/32-bit), the interrupt handler and the deferred (context hook) service.
 *
 * MAC32 build: no port I/O to the PCI configuration mechanism, no DevHlp, no 16-bit thunk. PCI
 * configuration, the interrupt, the context hook and the register mapping are services of the
 * stack (struct mac32_svc); the chip code above keeps calling the same functions.
 *
 * The back end names which BAR holds its registers via g_bar_cfg (10h = BAR0, 18h = BAR2)
 * and its size via g_bar_len; "g_bar0" holds the physical address of that register BAR.
 *
 * Interrupts (see mac32.h Notes): the handler asks the chip (hw_irq masks it) and arms the defer;
 * the defer runs the chip's service at task time, hands the received frames to the stack, and
 * unmasks the chip (hw_hook). The stack's calls are never made from the handler.
 */
#include "drv.h"
#include "mac32.h"

#define PCI_CMD_MEM     0x0002
#define PCI_CMD_MASTER  0x0004
#define PCI_CMD_INTXDIS 0x0400

extern struct mac32 MAC32_CALL mac32_card;
#define M     (&mac32_card)
#define SVC   (mac32_card.svc)

USHORT g_pci_bdf = 0xFFFF;
USHORT g_pci_ven, g_pci_dev, g_pci_subven, g_pci_subdev;
UCHAR  g_pci_rev, g_pci_irq, g_pci_pin;
ULONG  g_bar0;
UCHAR  g_bar_cfg = 0x10;                        /* configuration offset of register BAR (set by hw_pci_match) */
ULONG  g_bar_len = 0x00010000UL;

static volatile UCHAR *g_bar0_va;
static ULONG  g_loc;                            /* bus << 8 | device << 3 | function (the services' "loc") */
USHORT g_nbarsel;                               /* 1 when register BAR flat mapping is active */
USHORT g_irq_hooked, g_irq_count, g_irq_spurious;

/* ---- PCI configuration (svc->pci_read / pci_write) ---------------------------------- */
static ULONG cfg_rd(UCHAR reg, unsigned size)
{
   uint32_t v = 0xFFFFFFFFUL;

   if (!SVC || SVC->pci_read(M, g_loc, reg, size, &v) != 0)
      return 0xFFFFFFFFUL;
   return v;
}

static void cfg_wr(UCHAR reg, unsigned size, ULONG v)
{
   if (SVC)
      SVC->pci_write(M, g_loc, reg, size, v);
}

ULONG  pci_cfg_rd32(UCHAR reg)          { return cfg_rd(reg, 4); }
void   pci_cfg_wr32(UCHAR reg, ULONG v) { cfg_wr(reg, 4, v); }
USHORT pci_cfg_rd16(UCHAR reg)          { return (USHORT)cfg_rd(reg, 2); }
void   pci_cfg_wr16(UCHAR reg, USHORT v) { cfg_wr(reg, 2, v); }

/* The adapters this driver knows (the back ends' hw_pci_match() decides on the whole ID). */
static const struct { USHORT ven, dev; } g_ids[] = {
   { 0x10EC, 0x8821 },                          /* RTL8821AE */
   { 0x10EC, 0xC821 },                          /* RTL8821CE */
   { 0x10EC, 0xB821 },                          /* RTL8821CE (alternative ID) */
   { 0x10EC, 0xC822 },                          /* RTL8822CE */
   { 0x10EC, 0xC82F },                          /* RTL8822CE (alternative ID) */
   { 0x10EC, 0x8723 },                          /* RTL8723AE */
   { 0x10EC, 0x8171 },                          /* RTL8191SE / RTL8192SE */
   { 0x10EC, 0x8172 },
   { 0x10EC, 0x8173 },
   { 0x10EC, 0x8174 },
   { 0x10EC, 0x8192 },
   { 0x10EC, 0x8852 },                          /* RTL8852AE */
   { 0x10EC, 0xA85A },                          /* RTL8852AE (alternative ID) */
   { 0x10EC, 0x8812 },                          /* RTL8812AE: recognised, not supported (message only) */
};

int pci_find(void)
{
   USHORT k, idx;
   uint32_t loc, v;

   for (k = 0; k < sizeof(g_ids) / sizeof(g_ids[0]); k++)
      for (idx = 0; idx < 8; idx++) {
         if (SVC->pci_find(M, g_ids[k].ven, g_ids[k].dev, idx, &loc) != 0)
            break;
         g_loc = loc;
         if (cfg_rd(0x2C, 4) == 0xFFFFFFFFUL)
            continue;
         v = cfg_rd(0x2C, 4);
         if (hw_pci_match(g_ids[k].ven, g_ids[k].dev, (USHORT)(v & 0xFFFF), (USHORT)(v >> 16))) {
            U32 r;

            g_pci_bdf    = (USHORT)loc;
            g_pci_ven    = g_ids[k].ven;
            g_pci_dev    = g_ids[k].dev;
            g_pci_subven = (USHORT)(v & 0xFFFF);
            g_pci_subdev = (USHORT)(v >> 16);
            r.l          = cfg_rd(0x08, 4);
            g_pci_rev    = r.b[0];
            r.l          = cfg_rd(0x3C, 4);
            g_pci_irq    = r.b[0];
            g_pci_pin    = r.b[1];
            r.l          = cfg_rd(g_bar_cfg, 4);
            g_bar0       = r.l & 0xFFFFFFF0UL;
            if (r.b[0] & 0x01) {
               dd_err("the register BAR is an I/O BAR", r.l);
               g_bar0 = 0;
            } else if ((r.b[0] & 0x06) == 0x04 && cfg_rd((UCHAR)(g_bar_cfg + 4), 4) != 0UL) {
               dd_err("the register BAR is above 4 GB, not reachable", cfg_rd((UCHAR)(g_bar_cfg + 4), 4));
               g_bar0 = 0;
            }
            return 0;
         }
      }
   return -1;
}

int pci_enable(void)
{
   USHORT cmd, st;
   UCHAR  cap;
   USHORT guard = 0;

   cmd = pci_cfg_rd16(0x04);
   cmd |= PCI_CMD_MEM | PCI_CMD_MASTER;
   cmd &= ~PCI_CMD_INTXDIS;
   pci_cfg_wr16(0x04, cmd);

   st = pci_cfg_rd16(0x06);
   if (!(st & 0x0010))
      return 0;
   cap = (UCHAR)(pci_cfg_rd16(0x34) & 0xFC);
   while (cap && guard++ < 48) {
      U32 c;

      c.l = pci_cfg_rd32(cap);
      if (c.b[0] == 0x10) {
         USHORT lc = pci_cfg_rd16((UCHAR)(cap + 0x10));

         pci_cfg_wr16((UCHAR)(cap + 0x10), (USHORT)(lc & ~0x0003));    /* ASPM off */
         break;
      }
      cap = (UCHAR)(c.b[1] & 0xFC);
   }
   return 0;
}

/* ---- Flat 32-bit BAR MMIO (8/16/32-bit) --------------------------------------------- */
int bar_map(void)
{
   if (g_bar0_va)
      return 0;
   if (!g_bar0)
      return -1;
   g_bar0_va = (volatile UCHAR *)SVC->mmio_map(M, g_bar0, g_bar_len ? g_bar_len : 0x10000UL);
   if (!g_bar0_va)
      return -2;
   g_nbarsel = 1;
   return 0;
}

void bar_unmap(void)
{
   if (g_bar0_va) {
      volatile UCHAR *p = g_bar0_va;

      g_bar0_va = NULL;
      g_nbarsel = 0;
      SVC->mmio_unmap(M, (void *)p, g_bar_len ? g_bar_len : 0x10000UL);
   }
}

ULONG mmio_rd(ULONG off)
{
   if (!g_bar0_va || off + 4 > g_bar_len)
      return 0xFFFFFFFFUL;
   return *(volatile ULONG *)(g_bar0_va + off);
}

void mmio_wr(ULONG off, ULONG v)
{
   if (!g_bar0_va || off + 4 > g_bar_len)
      return;
   *(volatile ULONG *)(g_bar0_va + off) = v;
}

USHORT mmio_rd16(ULONG off)
{
   if (!g_bar0_va || off + 2 > g_bar_len)
      return 0xFFFF;
   return *(volatile USHORT *)(g_bar0_va + off);
}

void mmio_wr16(ULONG off, USHORT v)
{
   if (!g_bar0_va || off + 2 > g_bar_len)
      return;
   *(volatile USHORT *)(g_bar0_va + off) = v;
}

UCHAR mmio_rd8(ULONG off)
{
   if (!g_bar0_va || off >= g_bar_len)
      return 0xFF;
   return *(volatile UCHAR *)(g_bar0_va + off);
}

void mmio_wr8(ULONG off, UCHAR v)
{
   if (!g_bar0_va || off >= g_bar_len)
      return;
   *(volatile UCHAR *)(g_bar0_va + off) = v;
}

/* ---- Deferred service (svc->defer_add / defer) -------------------------------------- */
static unsigned g_defid;
static USHORT   g_hook_ok;
USHORT          g_hook_runs, g_lat_max, g_lat_n;
ULONG           g_lat_sum, g_busy_tot, g_busy_win, g_win_t;
USHORT          g_busy_max, g_in_hook;
static ULONG    g_irq_t;

/* Microsecond timing with the processor's time-stamp counter (low 32 bits: intervals up to about a second). */
extern ULONG rdtsc_lo(void);
#pragma aux rdtsc_lo = "rdtsc" value [eax] modify [edx];
ULONG         g_tpms;                                      /* time-stamp counter ticks per millisecond (0 = not measured yet) */
ULONG         g_hk_d_sum, g_hk_d_max, g_hk_b_sum, g_hk_b_max;   /* IRQ to defer delay, defer run time: ticks (sums in units of 256) */
ULONG         g_hk_tn, g_hk_runs32;                       /* counts for the averages */
static ULONG  g_irq_tsc, g_irq_pend, g_cal_tsc, g_cal_ms;

static void MAC32_CALL defer_fn(struct mac32 *m);
static int  MAC32_CALL irq_fn(struct mac32 *m);

int hook_init(void)
{
   if (g_hook_ok)
      return 0;
   if (SVC->defer_add(M, defer_fn, &g_defid) != 0)
      return -1;
   g_hook_ok = 1;
   return 0;
}

void hook_arm(void)
{
   if (g_hook_ok)
      SVC->defer(M, g_defid);                   /* any time, interrupt time too; armed twice it runs once */
}

/* The defer function: runs at task time on a flat stack, under the kernel's 16-bit driver lock. */
static void MAC32_CALL defer_fn(struct mac32 *m)
{
   USHORT d = (USHORT)(dd_ms() - g_irq_t);
   ULONG  t0, t1, k0, k1, tn;

   (void)m;
   if (d < 1000) {
      if (d > g_lat_max) g_lat_max = d;
      g_lat_sum += d;
      g_lat_n++;
   }
   g_hook_runs++;
   g_hk_runs32++;
   t0 = dd_ms();
   k0 = rdtsc_lo();
   if (g_irq_pend) {                                       /* delay from the first interrupt since the last run */
      tn = k0 - g_irq_tsc;
      if (tn > g_hk_d_max) g_hk_d_max = tn;
      g_hk_d_sum += tn >> 8;
      g_irq_pend = 0;
      g_hk_tn++;
   }
   if (g_cal_ms == 0 || (long)(t0 - g_cal_ms) > 1000L) {   /* ticks per ms, from two runs 200 ms to 1 s apart */
      g_cal_ms = t0;
      g_cal_tsc = k0;
   } else if ((long)(t0 - g_cal_ms) >= 200L) {
      g_tpms = (k0 - g_cal_tsc) / (t0 - g_cal_ms);
      g_cal_ms = t0;
      g_cal_tsc = k0;
   }
   g_in_hook = 1;
   hw_hook();
   g_in_hook = 0;
   os_rx_flush();                                          /* received frames to the stack, a send waiting for room, the link */
   os_link_check();
   t1 = dd_ms();
   k1 = rdtsc_lo() - k0;
   if (k1 > g_hk_b_max) g_hk_b_max = k1;
   g_hk_b_sum += k1 >> 8;
   g_busy_tot += t1 - t0;
   g_busy_win += t1 - t0;
   if ((long)(t1 - g_win_t) >= 1000L) {
      if (g_busy_win > g_busy_max && g_busy_win < 1000UL * 2)
         g_busy_max = (USHORT)g_busy_win;
      g_busy_win = 0;
      g_win_t = t1;
   }
}

/* Interrupt time: 1 = the interrupt was ours (PROTMAN sends the EOI). Only the chip's interrupt mask (hw_irq),
 * the defer and counters here: nothing of the stack's. */
static int MAC32_CALL irq_fn(struct mac32 *m)
{
   (void)m;
   if (!g_bar0_va || !hw_irq()) {
      g_irq_spurious++;
      return 0;
   }
   g_irq_count++;
   g_irq_t = dd_ms();
   if (!g_irq_pend) {
      g_irq_tsc = rdtsc_lo();
      g_irq_pend = 1;
   }
   hook_arm();
   return 1;
}

/* ---- Interrupt: MSI (svc->irq_attach_msi, MAC32 1.1) with the legacy line as the way out ------------------ */
USHORT g_msi_want = 1;                          /* PROTOCOL.INI MSI = 0 turns MSI off */
USHORT g_msi;                                   /* 1 = the card is on its own message vector                  */
short  g_msi_rc = 99;                           /* the last irq_attach_msi result (99: not tried)               */

int irq_hook(void)
{
   if (g_irq_hooked)
      return 0;
   /* The chip is masked here (hw_irq answers 0 until the radio is up), as MAC32 asks before the attach. */
   if (g_msi_want && MAC32_HAS(M, irq_attach_msi)) {
      g_msi_rc = (short)SVC->irq_attach_msi(M, g_loc, irq_fn);
      if (g_msi_rc == 0) {
         g_msi = 1;
         g_irq_hooked = 1;
         return 0;
      }                                         /* -1: no MSI for this card or system: the line, below */
   }
   if (g_pci_irq == 0 || g_pci_irq == 0xFF)
      return -1;
   if (SVC->irq_attach(M, g_pci_irq, irq_fn) != 0)
      return -2;
   g_irq_hooked = 1;
   return 0;
}

void irq_unhook(void)
{
   if (g_irq_hooked) {
      SVC->irq_detach(M);
      g_irq_hooked = 0;
      g_msi = 0;
   }
}
