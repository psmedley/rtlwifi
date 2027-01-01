/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8192s_trx.c - PCIe DMA rings, TX/RX/FWCMD descriptors, and interrupt/service path for the
 * RTL8191SE / RTL8192SE back end.
 *
 * Ported from Linux rtlwifi rtl8192se/{trx.c,def.h,hw.c,sw.c} and rtlwifi/pci.c
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8192s.h"

#define RX_N                  32
#define RX_BUF                4096
#define RXC_N                 2
#define RXC_BUF               256
#define TXQ_BE                0
#define TXQ_MG                1
#define TXQ_CMD               2
#define TX_BE_N               32
#define TX_BE_SZ              1792
#define TX_MG_N               16
#define TX_MG_SZ              512
#define TX_CMD_N              16

typedef struct {
   DMA    ring;
   USHORT n, size, head, bit;
   volatile USHORT lock;
} txq92s_t;

static DMA      g_rxd, g_rxb[RX_N];
static DMA      g_rxcd, g_rxcb[RXC_N];
static USHORT   g_rxi, g_rxci;
static txq92s_t g_txq[3];
static DMA      g_txbe_b[TX_BE_N], g_txmg_b[TX_MG_N];
static DMA      g_dummy;
static USHORT   g_alloc_ok;

static ULONG           g_imr;
static volatile USHORT g_irq_masked;
static USHORT          g_svc_lock;

volatile USHORT g92s_trx_on;
USHORT g92s_rx_frames, g92s_rx_crc, g92s_rx_rdu, g92s_rx_big, g92s_rx_fovw;
USHORT g92s_tx_ok[3], g92s_tx_full[3], g92s_tx_fovw, g92s_svc_runs;
ULONG  g92s_isr_last;
UCHAR  g92s_rx_rate;

static DMA *txbuf(USHORT q, USHORT i)
{
   return (q == TXQ_BE) ? &g_txbe_b[i] : &g_txmg_b[i];
}

int r8192s_trx_alloc(void)
{
   USHORT i;

   if (g_alloc_ok)
      return 0;

   if (dma_get_al((USHORT)(RX_N * R92S_RXD_SIZE), 256, &g_rxd))
      return -1;
   for (i = 0; i < RX_N; i++)
      if (dma_get_al(RX_BUF, 256, &g_rxb[i]))
         return -2;

   if (dma_get_al((USHORT)(RXC_N * R92S_RXD_SIZE), 256, &g_rxcd))
      return -3;
   for (i = 0; i < RXC_N; i++)
      if (dma_get_al(RXC_BUF, 64, &g_rxcb[i]))
         return -4;

   g_txq[TXQ_BE].n    = TX_BE_N;
   g_txq[TXQ_BE].size = TX_BE_SZ;
   g_txq[TXQ_BE].bit  = R92S_TPPOLL_BEQ;
   if (dma_get_al((USHORT)(TX_BE_N * R92S_TXD_SIZE), 256, &g_txq[TXQ_BE].ring))
      return -5;
   for (i = 0; i < TX_BE_N; i++)
      if (dma_get_al(TX_BE_SZ, 64, &g_txbe_b[i]))
         return -6;

   g_txq[TXQ_MG].n    = TX_MG_N;
   g_txq[TXQ_MG].size = TX_MG_SZ;
   g_txq[TXQ_MG].bit  = R92S_TPPOLL_MQ;
   if (dma_get_al((USHORT)(TX_MG_N * R92S_TXD_SIZE), 256, &g_txq[TXQ_MG].ring))
      return -7;
   for (i = 0; i < TX_MG_N; i++)
      if (dma_get_al(TX_MG_SZ, 64, &g_txmg_b[i]))
         return -8;

   g_txq[TXQ_CMD].n    = TX_CMD_N;
   g_txq[TXQ_CMD].size = 0;
   g_txq[TXQ_CMD].bit  = R92S_TPPOLL_CQ;
   if (dma_get_al((USHORT)(TX_CMD_N * R92S_TXD_SIZE), 256, &g_txq[TXQ_CMD].ring))
      return -9;

   if (dma_get_al((USHORT)(2 * R92S_TXD_SIZE), 256, &g_dummy))
      return -10;

   g_imr = R92S_IMR_ROK | R92S_IMR_RDU | R92S_IMR_RXFOVW |
           R92S_IMR_BEDOK | R92S_IMR_MGNTDOK | R92S_IMR_COMDOK | R92S_IMR_TXFOVW;
   g_alloc_ok = 1;
   return 0;
}

static void rx_arm(USHORT i)
{
   UCHAR FAR *d = DPTR(g_rxd) + i * R92S_RXD_SIZE;
   ULONG w0 = (ULONG)RX_BUF | R92S_DESC_OWN;

   if (i == RX_N - 1)
      w0 |= R92S_DESC_EOR;
   fmemset(d + 4, 0, R92S_RXD_SIZE - 4);
   put32(d + 24, g_rxb[i].phys);             /* dw6: bufferaddress                                      */
   put32(d, w0);                             /* dw0: OWN last                                           */
}

static void rxc_arm(USHORT i)
{
   UCHAR FAR *d = DPTR(g_rxcd) + i * R92S_RXD_SIZE;
   ULONG w0 = (ULONG)RXC_BUF | R92S_DESC_OWN;

   if (i == RXC_N - 1)
      w0 |= R92S_DESC_EOR;
   fmemset(d + 4, 0, R92S_RXD_SIZE - 4);
   put32(d + 24, g_rxcb[i].phys);
   put32(d, w0);
}

void r8192s_trx_init(void)
{
   USHORT i, q;
   UCHAR FAR *d;

   for (i = 0; i < RX_N; i++)
      rx_arm(i);
   g_rxi = 0;

   for (i = 0; i < RXC_N; i++)
      rxc_arm(i);
   g_rxci = 0;

   for (q = 0; q < 3; q++) {
      txq92s_t *t = &g_txq[q];

      fmemset(DPTR(t->ring), 0, (USHORT)(t->n * R92S_TXD_SIZE));
      for (i = 0; i < t->n; i++) {
         USHORT nx = (USHORT)((i + 1) % t->n);

         d = DPTR(t->ring) + i * R92S_TXD_SIZE;
         /* RTL8192SE: nextdescaddress is dw9 at byte offset 36 (TX_DESC_NEXT_DESC_OFFSET = 36) */
         put32(d + 36, t->ring.phys + (ULONG)nx * R92S_TXD_SIZE);
      }
      t->head = 0;
      t->lock = 0;
   }

   fmemset(DPTR(g_dummy), 0, 2 * R92S_TXD_SIZE);
   put32(DPTR(g_dummy) + 36, g_dummy.phys + R92S_TXD_SIZE);
   put32(DPTR(g_dummy) + R92S_TXD_SIZE + 36, g_dummy.phys);
}

void r8192s_trx_desa(void)
{
   r92s_w32(R92S_RDQDA, g_rxd.phys);
   r92s_w32(R92S_RCDA,  g_rxcd.phys);
   r92s_w32(R92S_TBKDA, g_dummy.phys);
   r92s_w32(R92S_TBEDA, g_txq[TXQ_BE].ring.phys);
   r92s_w32(R92S_TVIDA, g_dummy.phys);
   r92s_w32(R92S_TVODA, g_dummy.phys);
   r92s_w32(R92S_TBDA,  g_dummy.phys);
   r92s_w32(R92S_TCDA,  g_txq[TXQ_CMD].ring.phys);
   r92s_w32(R92S_TMDA,  g_txq[TXQ_MG].ring.phys);
   r92s_w32(R92S_THPDA, g_dummy.phys);
   r92s_w32(R92S_HDA,   g_dummy.phys);
}

/* ---- firmware download TXCMD descriptor (rtl8192se/trx.c rtl92se_tx_fill_cmddesc) ----------------- */
int r8192s_tx_fw_chunk(ULONG phys, USHORT len, UCHAR last_ini)
{
   txq92s_t *t = &g_txq[TXQ_CMD];
   USHORT idx = t->head;
   UCHAR FAR *d = DPTR(t->ring) + idx * R92S_TXD_SIZE;
   ULONG dw0;

   if (get32(d) & R92S_DESC_OWN) {
      g92s_tx_full[TXQ_CMD]++;
      return -2;
   }
   /* Clear dw0..dw8 (36 bytes); preserve dw9 (nextdescaddress at byte 36) */
   fmemset(d, 0, 36);
   /* dw0: pkt_size[15:0] | last_seg[26] | first_seg[27] | linip[28] (OWN written last) */
   dw0 = (ULONG)len | 0x0C000000UL | (last_ini ? 0x10000000UL : 0UL);
   put32(d + 28, (ULONG)len);                /* dw7: tx_buffer_size                                     */
   put32(d + 32, phys);                      /* dw8: tx_buffer_address                                  */
   put32(d,      dw0 | R92S_DESC_OWN);       /* dw0: OWN last                                           */

   t->head = (USHORT)((idx + 1) % t->n);
   g92s_tx_ok[TXQ_CMD]++;
   return 0;
}

/* ---- transmit (rtl8192se/trx.c rtl92se_tx_fill_desc) ---------------------------------------------- */
/* Room on the data ring (the oldest entry is sent); advisory, without the ring lock. */
int r8192s_tx_room(void)
{
   txq92s_t *t = &g_txq[TXQ_BE];

   if (!g92s_trx_on)
      return 1;
   return (get32(DPTR(t->ring) + t->head * R92S_TXD_SIZE) & R92S_DESC_OWN) ? 0 : 1;
}

int r8192s_tx_frame(UCHAR qsel, UCHAR FAR *h, USHORT hl, UCHAR FAR *iv, UCHAR FAR *b, USHORT bl,
                    UCHAR rate, USHORT flags)
{
   USHORT qi = (qsel == R92S_QSLT_MGNT) ? TXQ_MG : TXQ_BE;
   txq92s_t *t = &g_txq[qi];
   USHORT fl, idx, total, ivl = iv ? 8 : 0;
   UCHAR FAR *d, FAR *p;
   DMA *buf;
   ULONG dw0, dw1, dw3, dw4, dw5;

   if (!g92s_trx_on)
      return -1;
   total = (USHORT)(hl + ivl + bl);
   if (total > t->size)
      return -1;

   /* A-cut silicon does not support CCK TX rates (rtl8192se/trx.c lines 372-379) */
   if (g92s_cut == R92S_CUT_A && rate <= 3)
      rate = R92S_RATE_12M;

   fl = rt_irq_save();
   if (t->lock) {
      rt_irq_restore(fl);
      g92s_tx_full[qi]++;
      return -2;
   }
   t->lock = 1;
   idx = t->head;
   d   = DPTR(t->ring) + idx * R92S_TXD_SIZE;
   if (get32(d) & R92S_DESC_OWN) {
      t->lock = 0;
      rt_irq_restore(fl);
      g92s_tx_full[qi]++;
      return -2;
   }

   buf = txbuf(qi, idx);
   p   = DPTR(*buf);
   fmemcpy(p, h, hl);
   if (ivl)
      fmemcpy(p + hl, iv, ivl);
   if (bl)
      fmemcpy(p + hl + ivl, b, bl);

   /* Clear dw0..dw8 (36 bytes); preserve dw9 (nextdescaddress at byte 36) */
   fmemset(d, 0, 36);

   /* dw0: pkt_size[15:0] | offset=32[23:16] | last_seg[26] | first_seg[27] */
   dw0 = (ULONG)total | ((ULONG)R92S_TXD_HDR << 16) | 0x0C000000UL;

   /* dw1: macid=0[4:0] | queuesel[12:8] | non_qos[16] | sec_type[23:22] (3 = AES/CCMP) */
   dw1 = ((ULONG)(qsel & 0x1F) << 8);
   if ((h[0] & 0x8C) != 0x88)                /* non-QoS frame                                           */
      dw1 |= 0x00010000UL;
   if (flags & R92S_TXF_SEC)
      dw1 |= (3UL << 22);

   /* dw3: seq[27:16] from 802.11 header */
   dw3 = ((ULONG)((get16(h + 22) >> 4) & 0x0FFF) << 16);

   /* dw4: rts_rate=0[5:0] | txht[16] | user_rate[31]=1 */
   dw4 = 0x80000000UL;
   if (rate >= 12)
      dw4 |= 0x00010000UL;

   /* dw5: packet_id=0[8:0] | tx_rate[14:9] | data_rate_fb_limit=0x1F[20:16] */
   dw5 = ((ULONG)(rate & 0x3F) << 9) | (0x1FUL << 16);

   put32(d + 4,  dw1);
   put32(d + 12, dw3);
   put32(d + 16, dw4);
   put32(d + 20, dw5);
   put32(d + 28, (ULONG)total);              /* dw7: tx_buffer_size                                     */
   put32(d + 32, buf->phys);                 /* dw8: tx_buffer_address                                  */
   put32(d,      dw0 | R92S_DESC_OWN);       /* dw0: OWN last                                           */

   t->head = (USHORT)((idx + 1) % t->n);
   g92s_tx_ok[qi]++;
   r92s_w16(R92S_TP_POLL, t->bit);           /* TX doorbell                                             */

   t->lock = 0;
   rt_irq_restore(fl);
   return 0;
}

/* ---- receive (rtl8192se/trx.c _rtl92se_query_rxphystatus & rtl92se_rx_query_desc) ----------------- */
static short rx_rssi(UCHAR FAR *phy, UCHAR rate)
{
   if (rate <= 3) {                          /* CCK: phy[5] = cck_agc_rpt                               */
      UCHAR agc = phy[5];
      UCHAR rpt;
      short pwr;

      if (!g92s_cck_hipwr) {
         rpt = (UCHAR)((agc >> 6) & 3);
         switch (rpt) {
         case 3:  pwr = (short)(-40 - (short)(agc & 0x3E)); break;
         case 2:  pwr = (short)(-20 - (short)(agc & 0x3E)); break;
         case 1:  pwr = (short)( -2 - (short)(agc & 0x3E)); break;
         default: pwr = (short)( 14 - (short)(agc & 0x3E)); break;
         }
      } else {
         rpt = (UCHAR)((phy[5] >> 5) & 3);   /* cfosho[0] is byte 5 in rx_fwinfo                        */
         switch (rpt) {
         case 3:  pwr = (short)(-40 - (short)((agc & 0x1F) << 1)); break;
         case 2:  pwr = (short)(-20 - (short)((agc & 0x1F) << 1)); break;
         case 1:  pwr = (short)( -2 - (short)((agc & 0x1F) << 1)); break;
         default: pwr = (short)( 14 - (short)((agc & 0x1F) << 1)); break;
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
      UCHAR FAR *d = DPTR(g_rxd) + g_rxi * R92S_RXD_SIZE;
      ULONG dw0 = get32(d);

      if (dw0 & R92S_DESC_OWN)
         break;

      {
         USHORT plen  = (USHORT)(dw0 & 0x3FFFUL);
         USHORT crc   = (USHORT)((dw0 >> 14) & 1);
         USHORT icv   = (USHORT)((dw0 >> 15) & 1);
         USHORT drvin = (USHORT)(((dw0 >> 16) & 0x0FUL) * 8);
         USHORT shift = (USHORT)((dw0 >> 24) & 3);
         USHORT physt = (USHORT)((dw0 >> 26) & 1);
         USHORT swdec = (USHORT)((dw0 >> 27) & 1);
         ULONG  dw3   = get32(d + 12);
         ULONG  tsfl  = get32(d + 20);
         UCHAR  rate  = (UCHAR)(dw3 & 0x3FUL);
         USHORT off   = (USHORT)(drvin + shift);
         UCHAR FAR *buf = DPTR(g_rxb[g_rxi]);

         if (crc || icv) {
            g92s_rx_crc++;
         } else if (plen < 10 || (ULONG)off + plen > RX_BUF) {
            g92s_rx_big++;
         } else {
            UCHAR FAR *f = buf + off;
            short rssi = (physt && drvin >= 8) ? rx_rssi(buf + shift, rate) : -60;
            USHORT rxf = 0;

            g92s_rx_frames++;
            if ((f[0] & 0x0C) == 0x08)       /* data frame                                              */
               g92s_rx_rate = rate;
            if (!swdec && (f[1] & 0x40))     /* Protected bit set and HW decrypted                      */
               rxf |= RXF_DECRYPTED;
            sta_rx_frame(f, plen, g92s_curch, rssi, rxf, tsfl);
         }
      }

      rx_arm(g_rxi);
      g_rxi = (USHORT)((g_rxi + 1) % RX_N);
   }

   /* Re-arm any completed RX_CMD_QUEUE descriptors so the HW ring never stalls */
   for (n = 0; n < RXC_N; n++) {
      UCHAR FAR *d = DPTR(g_rxcd) + g_rxci * R92S_RXD_SIZE;

      if (get32(d) & R92S_DESC_OWN)
         break;
      rxc_arm(g_rxci);
      g_rxci = (USHORT)((g_rxci + 1) % RXC_N);
   }
}

/* ---- interrupts & service ------------------------------------------------------------------------- */
void r8192s_irq_enable(void)
{
   g_irq_masked = 0;
   r92s_w32(R92S_ISR,       0xFFFFFFFFUL);
   r92s_w32(R92S_ISR + 4,   0xFFFFFFFFUL);
   r92s_w32(R92S_INTA_MASK, g_imr);
   r92s_w32(R92S_INTA_MASK + 4, 0UL);
}

void r8192s_irq_disable(void)
{
   g_irq_masked = 1;
   r92s_w32(R92S_INTA_MASK,     0UL);
   r92s_w32(R92S_INTA_MASK + 4, 0UL);
}

USHORT r8192s_hw_irq(void)
{
   ULONG isr;

   if (!g92s_trx_on || g_irq_masked)
      return 0;
   isr = r92s_r32(R92S_ISR);
   if (isr == 0xFFFFFFFFUL)
      return 0;
   isr &= g_imr;
   if (!isr)
      return 0;
   g_irq_masked = 1;
   r92s_w32(R92S_INTA_MASK, 0UL);
   r92s_w32(R92S_ISR, isr);
   g92s_isr_last = isr;
   if (isr & R92S_IMR_RDU)    g92s_rx_rdu++;
   if (isr & R92S_IMR_RXFOVW) g92s_rx_fovw++;
   if (isr & R92S_IMR_TXFOVW) g92s_tx_fovw++;
   return 1;
}

void r8192s_hw_service(void)
{
   if (!g92s_trx_on)
      return;
   if (rt_lock_try(&g_svc_lock, (USHORT)(rt_cpu_id() + 1)))
      return;
   g92s_svc_runs++;
   {
      ULONG isr = r92s_r32(R92S_ISR);

      if (isr != 0xFFFFFFFFUL) {
         isr &= g_imr;
         if (isr) {
            r92s_w32(R92S_ISR, isr);
            g92s_isr_last = isr;
            if (isr & R92S_IMR_RDU)    g92s_rx_rdu++;
            if (isr & R92S_IMR_RXFOVW) g92s_rx_fovw++;
            if (isr & R92S_IMR_TXFOVW) g92s_tx_fovw++;
         }
      }
   }
   rx_drain();
   r8192s_link_tick();
   rt_lock_release(&g_svc_lock);
}

void r8192s_hw_hook(void)
{
   r8192s_hw_service();
   if (g92s_trx_on) {
      g_irq_masked = 0;
      r92s_w32(R92S_INTA_MASK, g_imr);
   }
}

int r8192s_hw_wait(USHORT *flag, USHORT ms)
{
   ULONG t0 = dd_ms();

   while (!*flag) {
      r8192s_hw_service();
      if (*flag)
         return 0;
      if ((long)(dd_ms() - t0) >= (long)ms)
         return -1;
      dd_msleep(4);
   }
   return 0;
}

USHORT r8192s_trx_state(USHORT what)
{
   if (what == 0) return g_rxi;
   if (what == 1) return g_txq[TXQ_BE].head;
   if (what == 2) return g_txq[TXQ_MG].head;
   return g_txq[TXQ_CMD].head;
}
