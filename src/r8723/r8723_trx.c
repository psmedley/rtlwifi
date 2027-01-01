/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8723_trx.c - PCIe data path for the RTL8723AE back end: DMA descriptor rings, transmit, receive,
 * interrupt handler, and service path.
 *
 * Follows Linux rtlwifi rtl8723ae/trx.c, trx.h, and hw.c (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0):
 *   - 64-byte TX ring descriptors with 32-byte header (USB_HWDESC_HEADER_LEN = 32), dw7 = buf size,
 *     dw8 = buf phys addr, dw10 = next descriptor phys addr, doorbell bits in REG_PCIE_CTRL_REG (0x300).
 *   - 32-byte RX ring descriptors, dw0 = OWN | EOR | buf size, dw6 = buf phys addr.
 *   - PCIe interrupt registers at 0x3A0 (HISR), 0x3A4 (HISRE), 0x3A8 (HIMR), 0x3AC (HIMRE).
 */
#include "drv.h"
#include "r8723.h"

#define RX_N        32
#define RX_BUF      4096
#define TXQ_BE      0
#define TXQ_MG      1
#define TX_N_BE     32
#define TX_N_MG     8
#define TX_BUF_BE   1664
#define TX_BUF_MG   512

USHORT g8723_trx_on;
USHORT g8723_rx_frames, g8723_rx_crc, g8723_rx_rdu, g8723_rx_big, g8723_rx_fovw;
USHORT g8723_tx_ok[2], g8723_tx_full[2], g8723_tx_fovw;
USHORT g8723_svc_runs, g8723_isr_last;
ULONG  g8723_hisr_last;
UCHAR  g8723_rx_rate;

static DMA    g_rxd;
static DMA    g_rxb[RX_N];
static USHORT g_rxi;

typedef struct {
   DMA    ring;
   USHORT n, size, head, lock, bit;
   UCHAR  qsel;
} txq23_t;
static txq23_t g_txq[2];
static DMA    g_txb_be[TX_N_BE];
static DMA    g_txb_mg[TX_N_MG];
static DMA    g_dummy;

static USHORT g_svc_lock, g_svc_again, g_irq_masked;
static ULONG  g_imr  = R23_IMR_ROK | R23_IMR_RDU | R23_IMR_BEDOK | R23_IMR_MGNTDOK | R23_IMR_HISRE_IND;
static ULONG  g_imre = R23_IMRE_RXFOVW | R23_IMRE_TXFOVW;

static DMA *txbuf(USHORT q, USHORT i)
{
   return q == TXQ_BE ? &g_txb_be[i] : &g_txb_mg[i];
}

static int ring_alloc(USHORT q, USHORT n, USHORT bsize, UCHAR qsel, USHORT bit)
{
   USHORT i;
   txq23_t *t = &g_txq[q];

   if (dma_get_al((USHORT)(n * R23_TXD_SIZE), 256, &t->ring))
      return -1;
   for (i = 0; i < n; i++)
      if (dma_get_al(bsize, 64, txbuf(q, i)))
         return -1;
   t->n    = n;
   t->size = bsize;
   t->qsel = qsel;
   t->bit  = bit;
   return 0;
}

int r8723_trx_alloc(void)
{
   USHORT i;
   static USHORT done;

   if (done)
      return 0;
   if (dma_get_al(RX_N * R23_RXD_SIZE, 256, &g_rxd))
      return -1;
   for (i = 0; i < RX_N; i++)
      if (dma_get_al(RX_BUF, 64, &g_rxb[i]))
         return -2;
   if (ring_alloc(TXQ_BE, TX_N_BE, TX_BUF_BE, R23_QSLT_BE, R23_TXQ_BIT_BE))
      return -3;
   if (ring_alloc(TXQ_MG, TX_N_MG, TX_BUF_MG, R23_QSLT_MGNT, R23_TXQ_BIT_MGNT))
      return -4;
   if (dma_get_al(2 * R23_TXD_SIZE, 256, &g_dummy))
      return -5;
   done = 1;
   return 0;
}

static void rx_arm(USHORT i)
{
   UCHAR FAR *d = DPTR(g_rxd) + i * R23_RXD_SIZE;
   ULONG w0 = R23_DESC_OWN | (ULONG)RX_BUF;

   if (i == RX_N - 1)
      w0 |= R23_DESC_EOR;
   fmemset(d + 4, 0, R23_RXD_SIZE - 4);
   put32(d + 24, g_rxb[i].phys);             /* dw6: bufferaddress                                      */
   put32(d, w0);                             /* dw0: OWN last                                           */
}

void r8723_trx_init(void)
{
   USHORT i, q;
   UCHAR FAR *d;

   for (i = 0; i < RX_N; i++)
      rx_arm(i);
   g_rxi = 0;

   for (q = 0; q < 2; q++) {
      txq23_t *t = &g_txq[q];

      fmemset(DPTR(t->ring), 0, (USHORT)(t->n * R23_TXD_SIZE));
      for (i = 0; i < t->n; i++) {
         USHORT nx = (USHORT)((i + 1) % t->n);

         d = DPTR(t->ring) + i * R23_TXD_SIZE;
         put32(d + 40, t->ring.phys + (ULONG)nx * R23_TXD_SIZE);   /* dw10: nextdescaddress (offset 40) */
      }
      t->head = 0;
      t->lock = 0;
   }

   fmemset(DPTR(g_dummy), 0, 2 * R23_TXD_SIZE);
   put32(DPTR(g_dummy) + 40, g_dummy.phys + R23_TXD_SIZE);
   put32(DPTR(g_dummy) + R23_TXD_SIZE + 40, g_dummy.phys);
}

void r8723_trx_desa(void)
{
   r23_w32(R23_BCNQ_DESA, g_dummy.phys);
   r23_w32(R23_HQ_DESA,   g_dummy.phys);
   r23_w32(R23_VOQ_DESA,  g_dummy.phys);
   r23_w32(R23_VIQ_DESA,  g_dummy.phys);
   r23_w32(R23_BKQ_DESA,  g_dummy.phys);
   r23_w32(R23_MGQ_DESA,  g_txq[TXQ_MG].ring.phys);
   r23_w32(R23_BEQ_DESA,  g_txq[TXQ_BE].ring.phys);
   r23_w32(R23_RX_DESA,   g_rxd.phys);
}

/* ---- transmit (rtl8723ae/trx.c rtl8723e_tx_fill_desc) --------------------------------------------- */
/* Room on the data ring (the oldest entry is sent); advisory, without the ring lock. */
int r8723_tx_room(void)
{
   txq23_t *t = &g_txq[TXQ_BE];

   if (!g8723_trx_on)
      return 1;
   return (get32(DPTR(t->ring) + t->head * R23_TXD_SIZE) & R23_DESC_OWN) ? 0 : 1;
}

int r8723_tx_frame(UCHAR qsel, UCHAR FAR *h, USHORT hl, UCHAR FAR *iv, UCHAR FAR *b, USHORT bl,
                   UCHAR rate, USHORT flags)
{
   USHORT qi = (qsel == R23_QSLT_MGNT) ? TXQ_MG : TXQ_BE;
   txq23_t *t = &g_txq[qi];
   USHORT fl, idx, total, ivl = iv ? 8 : 0;
   UCHAR FAR *d, FAR *p;
   DMA *buf;
   ULONG dw0, dw1, dw3, dw4, dw5;

   if (!g8723_trx_on)
      return -1;
   total = (USHORT)(hl + ivl + bl);
   if (total > t->size)
      return -1;

   fl = rt_irq_save();
   if (t->lock) {
      rt_irq_restore(fl);
      g8723_tx_full[qi]++;
      return -2;
   }
   t->lock = 1;
   idx = t->head;
   d   = DPTR(t->ring) + idx * R23_TXD_SIZE;
   if (get32(d) & R23_DESC_OWN) {
      t->lock = 0;
      rt_irq_restore(fl);
      g8723_tx_full[qi]++;
      return -2;
   }

   buf = txbuf(qi, idx);
   p   = DPTR(*buf);
   fmemcpy(p, h, hl);
   if (ivl)
      fmemcpy(p + hl, iv, ivl);
   if (bl)
      fmemcpy(p + hl + ivl, b, bl);

   /* Clear dw0..dw9 (40 bytes); preserve dw10 (nextdescaddress at byte 40). */
   fmemset(d, 0, 40);

   /* dw0: pktsize[15:0] | offset=32[23:16] | bmc[24] | lastseg[26] | firstseg[27] (OWN written last) */
   dw0 = (ULONG)total | ((ULONG)R23_TXD_HDR << 16) | 0x0C000000UL;
   if (flags & R23_TXF_BCAST)
      dw0 |= 0x01000000UL;

   /* dw1: macid=0[4:0] | queuesel[12:8] | rateid=7[19:16] | sectype[23:22] (3 = AES/CCMP) */
   dw1 = ((ULONG)(qsel & 0x1F) << 8) | (7UL << 16);
   if (flags & R23_TXF_SEC)
      dw1 |= (3UL << 22);

   /* dw3: seq[27:16] from 802.11 header; management uses HW seq (bit 31) */
   if (qsel == R23_QSLT_MGNT) {
      dw3 = 0x80000000UL;
   } else {
      USHORT sq = (USHORT)((get16(h + 22) >> 4) & 0x0FFF);
      dw3 = ((ULONG)sq << 16);
   }

   /* dw4: rts_rate=0 (1M) | use_rate[8] | disable_fb[10] */
   dw4 = 0x00000500UL;

   /* dw5: tx_rate[5:0] | data_rate_fb_limit=0x1F[12:8] | rts_rate_fb_limit=0xF[16:13] */
   dw5 = (ULONG)(rate & 0x3F) | (0x1FUL << 8) | (0x0FUL << 13);

   put32(d + 4,  dw1);
   put32(d + 12, dw3);
   put32(d + 16, dw4);
   put32(d + 20, dw5);
   put32(d + 28, (ULONG)total);              /* dw7: tx_buffer_size                                     */
   put32(d + 32, buf->phys);                 /* dw8: tx_buffer_address                                  */
   put32(d,      dw0 | R23_DESC_OWN);        /* dw0: OWN last                                           */

   t->head = (USHORT)((idx + 1) % t->n);
   g8723_tx_ok[qi]++;
   r23_w16(R23_PCIE_CTRL_REG, t->bit);       /* TX doorbell                                             */

   t->lock = 0;
   rt_irq_restore(fl);
   return 0;
}

/* ---- receive (rtl8723ae/trx.c _rtl8723e_query_rxphystatus & rtl8723e_rx_query_desc) --------------- */
static short rx_rssi(UCHAR FAR *phy, UCHAR rate)
{
   if (rate <= 3) {                          /* CCK: phy[5] = cck_agc_rpt                               */
      UCHAR agc = phy[5];
      UCHAR rpt;
      short pwr;

      if (!g8723_cck_hipwr) {
         rpt = (UCHAR)((agc >> 6) & 3);
         switch (rpt) {
         case 3:  pwr = (short)(-46 - (short)(agc & 0x3E)); break;
         case 2:  pwr = (short)(-26 - (short)(agc & 0x3E)); break;
         case 1:  pwr = (short)(-12 - (short)(agc & 0x3E)); break;
         default: pwr = (short)( 16 - (short)(agc & 0x3E)); break;
         }
      } else {
         rpt = (UCHAR)((phy[5] >> 5) & 3);   /* cfosho[0] is byte 5 in rx_fwinfo_8723e                  */
         switch (rpt) {
         case 3:  pwr = (short)(-46 - (short)((agc & 0x1F) << 1)); break;
         case 2:  pwr = (short)(-26 - (short)((agc & 0x1F) << 1)); break;
         case 1:  pwr = (short)(-12 - (short)((agc & 0x1F) << 1)); break;
         default: pwr = (short)( 16 - (short)((agc & 0x1F) << 1)); break;
         }
      }
      if (pwr < -100) pwr = -100;
      if (pwr > -10)  pwr = -10;
      return pwr;
   } else {                                  /* OFDM / HT: phy[4] = pwdb_all                            */
      short pwr = (short)(((phy[4] >> 1) & 0x7F) - 110);

      if (pwr < -100) pwr = -100;
      if (pwr > -10)  pwr = -10;
      return pwr;
   }
}

static void rx_drain(void)
{
   USHORT n;

   for (n = 0; n < RX_N; n++) {
      UCHAR FAR *d = DPTR(g_rxd) + g_rxi * R23_RXD_SIZE;
      ULONG dw0 = get32(d);

      if (dw0 & R23_DESC_OWN)
         break;

      {
         USHORT plen   = (USHORT)(dw0 & 0x3FFFUL);
         USHORT crc    = (USHORT)((dw0 >> 14) & 1);
         USHORT icv    = (USHORT)((dw0 >> 15) & 1);
         USHORT drvin  = (USHORT)(((dw0 >> 16) & 0x0FUL) * 8);
         USHORT shift  = (USHORT)((dw0 >> 24) & 3);
         USHORT physt  = (USHORT)((dw0 >> 26) & 1);
         USHORT swdec  = (USHORT)((dw0 >> 27) & 1);
         ULONG  dw3    = get32(d + 12);
         ULONG  tsfl   = get32(d + 20);
         UCHAR  rate   = (UCHAR)(dw3 & 0x3FUL);
         USHORT off    = (USHORT)(drvin + shift);
         UCHAR FAR *buf = DPTR(g_rxb[g_rxi]);

         if (crc || icv) {
            g8723_rx_crc++;
         } else if (plen < 10 || (ULONG)off + plen > RX_BUF) {
            g8723_rx_big++;
         } else {
            UCHAR FAR *f = buf + off;
            short rssi = (physt && drvin >= 8) ? rx_rssi(buf + shift, rate) : -60;
            USHORT rxf = 0;

            g8723_rx_frames++;
            if ((f[0] & 0x0C) == 0x08)       /* data frame                                              */
               g8723_rx_rate = rate;
            if (!swdec && (f[1] & 0x40))     /* Protected bit set and HW decrypted                      */
               rxf |= RXF_DECRYPTED;
            sta_rx_frame(f, plen, g8723_curch, rssi, rxf, tsfl);
         }
      }

      rx_arm(g_rxi);
      g_rxi = (USHORT)((g_rxi + 1) % RX_N);
   }
}

/* ---- interrupts & service ------------------------------------------------------------------------- */
void r8723_irq_enable(void)
{
   g_irq_masked = 0;
   r23_w32(R23_HISR,  0xFFFFFFFFUL);
   r23_w32(R23_HISRE, 0xFFFFFFFFUL);
   r23_w32(R23_HIMR,  g_imr);
   r23_w32(R23_HIMRE, g_imre);
}

void r8723_irq_disable(void)
{
   g_irq_masked = 1;
   r23_w32(R23_HIMR,  0UL);
   r23_w32(R23_HIMRE, 0UL);
}

USHORT r8723_hw_irq(void)
{
   ULONG s, se;

   if (!g8723_trx_on || g_irq_masked)
      return 0;
   s  = r23_r32(R23_HISR)  & g_imr;
   se = r23_r32(R23_HISRE) & g_imre;
   if (!s && !se)
      return 0;
   g_irq_masked = 1;
   r23_w32(R23_HIMR,  0UL);
   r23_w32(R23_HIMRE, 0UL);
   return 1;
}

void r8723_hw_service(void)
{
   USHORT fl;

   if (!g8723_trx_on)
      return;
   fl = rt_irq_save();
   if (g_svc_lock) {
      g_svc_again = 1;
      rt_irq_restore(fl);
      return;
   }
   g_svc_lock = 1;
   rt_irq_restore(fl);

   for (;;) {
      ULONG s, se;

      g8723_svc_runs++;
      s  = r23_r32(R23_HISR);
      se = r23_r32(R23_HISRE);
      if (s)  r23_w32(R23_HISR, s);
      if (se) r23_w32(R23_HISRE, se);
      if (s || se) {
         g8723_hisr_last = s;
         g8723_isr_last  = (USHORT)(s & 0xFFFFUL);
      }
      if (s  & R23_IMR_RDU)      g8723_rx_rdu++;
      if (se & R23_IMRE_RXFOVW)  g8723_rx_fovw++;
      if (se & R23_IMRE_TXFOVW)  g8723_tx_fovw++;

      rx_drain();
      r8723_link_tick();
      sta_rx_tick();

      fl = rt_irq_save();
      if (!g_svc_again) {
         g_svc_lock = 0;
         rt_irq_restore(fl);
         break;
      }
      g_svc_again = 0;
      rt_irq_restore(fl);
   }
}

void r8723_hw_hook(void)
{
   r8723_hw_service();
   if (g8723_trx_on) {
      g_irq_masked = 0;
      r23_w32(R23_HIMR,  g_imr);
      r23_w32(R23_HIMRE, g_imre);
   }
}

int r8723_hw_wait(USHORT *flag, USHORT ms)
{
   ULONG t0 = dd_ms();

   while (!*flag) {
      r8723_hw_service();
      if (*flag)
         return 0;
      if ((long)(dd_ms() - t0) >= (long)ms)
         return -1;
      dd_msleep(2);
   }
   return 0;
}

USHORT r8723_trx_state(USHORT what)
{
   if (what == 0) return g_rxi;
   if (what == 1) return g_txq[TXQ_BE].head;
   if (what == 2) return g_txq[TXQ_MG].head;
   return 0;
}
