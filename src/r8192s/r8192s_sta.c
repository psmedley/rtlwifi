/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * r8192s_sta.c - Station operations of wlan/hw.h for the RTL8191SE / RTL8192SE back end:
 * 2.4 GHz scan, join, leave, CAM keys, management and data frames, rate adaptation, and link supervision.
 *
 * Follows src/r8723/r8723_sta.c and Linux rtlwifi rtl8192se/hw.c + rtlwifi/cam.c
 * (Copyright(c) 2009-2012 Realtek Corporation, GPL-2.0).
 */
#include "drv.h"
#include "r8192s.h"

UCHAR  g92s_curch = 1;
UCHAR  g92s_ctlrate;
UCHAR  g92s_txrate = 8, g92s_txrate_auto = 1;
USHORT g92s_keys_p, g92s_keys_g, g92s_keys_dup, g92s_scan_n;

static USHORT g_pn[3];
static UCHAR  g_ptk_last[16];
static UCHAR  g_ptk_ok;
static UCHAR  g_zero16[16];
static ULONG  g_next_chk;

/* Rate ladder (hardware rate codes: 9=36M, 8=24M, 7=18M, 6=12M, 4=6M, 3=11M CCK, 0=1M CCK) */
static const UCHAR       g_ra_rate[7] = { 9, 8, 7, 6, 4, 3, 0 };
static const signed char g_ra_thr[6]  = { -55, -65, -72, -77, -82, -86 };
static UCHAR  g_ra_idx = 1;
static USHORT g_ra_cnt;

static UCHAR adapt_rate(void)
{
   short r;
   UCHAR t;

   if (!g92s_txrate_auto)
      return g92s_txrate;
   if ((g_ra_cnt++ & 31) == 0) {
      r = sta_rssi();
      for (t = 0; t < 6; t++)
         if (r >= g_ra_thr[t])
            break;
      if (t < g_ra_idx) {
         if (r >= g_ra_thr[t] + 3)
            g_ra_idx = t;
      } else if (t > g_ra_idx) {
         if (r < g_ra_thr[g_ra_idx] - 3)
            g_ra_idx = t;
      }
   }
   return g_ra_rate[g_ra_idx];
}

static UCHAR ctl_rate(void)
{
   return g92s_ctlrate ? g92s_ctlrate : R92S_RATE_1M;
}

static UCHAR rate_for(UCHAR FAR *b, USHORT bl, USHORT flags)
{
   if (flags & HWTX_EAPOL)
      return ctl_rate();
   if (bl >= 8 && b[0] == 0xAA && b[1] == 0xAA) {
      if (b[6] == 0x08 && b[7] == 0x06) return ctl_rate();          /* ARP                             */
      if (b[6] == 0x88 && b[7] == 0x8E) return ctl_rate();          /* EAPOL                           */
      if (bl > 8 + 24 && b[6] == 0x08 && b[7] == 0x00 && b[8 + 9] == 17 &&
          ((b[8 + 20] == 0 && (b[8 + 21] == 67 || b[8 + 21] == 68)) ||
           (b[8 + 22] == 0 && (b[8 + 23] == 67 || b[8 + 23] == 68))))
         return ctl_rate();                                         /* DHCP                            */
   }
   return adapt_rate();
}

/* ---- CAM keys (R92S_RWCAM 0x240, R92S_WCAMI 0x244, R92S_SECR 0x250) ------------------------------- */
static void cam_write(UCHAR entry, USHORT ctrl, UCHAR FAR *mac, UCHAR FAR *key)
{
   U32    v, c;
   int    j;
   USHORT i, k;

   for (j = 5; j >= 0; j--) {
      if (j == 0) {
         v.b[0] = (UCHAR)(ctrl & 0xFF); v.b[1] = (UCHAR)(ctrl >> 8);
         v.b[2] = mac[0];               v.b[3] = mac[1];
      } else if (j == 1) {
         for (k = 0; k < 4; k++) v.b[k] = mac[2 + k];
      } else {
         i = (USHORT)((j - 2) * 4);
         for (k = 0; k < 4; k++) v.b[k] = key[i + k];
      }
      r92s_w32(R92S_WCAMI, v.l);
      c.w[0] = (USHORT)(((USHORT)entry << 3) + (USHORT)j);
      c.w[1] = 0x8001;
      r92s_w32(R92S_RWCAM, c.l);
      for (k = 0; k < 100 && (r92s_r32(R92S_RWCAM) & 0x80000000UL); k++)
         dd_udelay(2);
   }
}

static void pn_reset(void)
{
   USHORT fl = rt_irq_save();

   g_pn[0] = 1; g_pn[1] = g_pn[2] = 0;
   rt_irq_restore(fl);
}

void r8192s_keys_reset(UCHAR secure)
{
   r92s_w32(R92S_RWCAM, 0xC0000000UL);
   /* SCR_TXENCENABLE (bit 2) | SCR_RXENCENABLE (bit 3) = 0x0C */
   r92s_w8(R92S_SECR, (UCHAR)(secure ? 0x0C : 0x00));
   g_ptk_ok = 0;
   fmemset((UCHAR FAR *)g_ptk_last, 0, 16);
   pn_reset();
}

int r8192s_hw_key_set(UCHAR FAR *key, USHORT klen, USHORT pairwise, UCHAR idx)
{
   static UCHAR k[16];
   static const UCHAR bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
   USHORT i;

   if (klen != 16)
      return -1;
   fmemcpy((UCHAR FAR *)k, key, 16);
   if (pairwise) {
      g92s_keys_p++;
      if (g_ptk_ok && fmemeq((UCHAR FAR *)g_ptk_last, (UCHAR FAR *)k, 16)) {
         g92s_keys_dup++;
         return 0;
      }
      /* CAM_PAIRWISE_KEY_POSITION = 4, CAM_AES = 4, CAM_VALID = 0x8000 */
      cam_write(4, (USHORT)(0x8000 | (4 << 2)), (UCHAR FAR *)g_jbssid, (UCHAR FAR *)k);
      pn_reset();
      for (i = 0; i < 16; i++) g_ptk_last[i] = k[i];
      g_ptk_ok = 1;
   } else {
      g92s_keys_g++;
      idx = (UCHAR)(idx & 3);
      /* Group key at entry idx with broadcast MAC (matches rtl92se_set_key cam_const_broad) */
      cam_write(idx, (USHORT)(0x8000 | (4 << 2) | idx), (UCHAR FAR *)bcast, (UCHAR FAR *)k);
   }
   /* SCR_TXENCENABLE | SCR_RXENCENABLE (0x0C) - clears SCR_NOSKMC so GTK CAM lookup works */
   r92s_w8(R92S_SECR, 0x0C);
   return 0;
}

int r8192s_hw_key_clear(USHORT pairwise, UCHAR idx)
{
   static UCHAR nomac[6];

   if (pairwise) {
      cam_write(4, 0, (UCHAR FAR *)nomac, (UCHAR FAR *)g_zero16);
      g_ptk_ok = 0;
   } else {
      cam_write((UCHAR)(idx & 3), 0, (UCHAR FAR *)nomac, (UCHAR FAR *)g_zero16);
   }
   return 0;
}

/* ---- frames --------------------------------------------------------------------------------------- */
int r8192s_hw_mgmt_tx(UCHAR FAR *f, USHORT len)
{
   USHORT fl = 0;

   if (len < 24)
      return -1;
   if (f[4] & 1)
      fl |= R92S_TXF_BCAST;
   return r8192s_tx_frame(R92S_QSLT_MGNT, f, 24, 0, f + 24, (USHORT)(len - 24), ctl_rate(), fl) ? -1 : 0;
}

int r8192s_hw_data_tx(UCHAR FAR *hdr, USHORT hlen, UCHAR FAR *body, USHORT blen, USHORT flags)
{
   static UCHAR iv[8];
   USHORT tf = 0;
   UCHAR  rate = rate_for(body, blen, flags);
   int    rc;

   if (hdr[4] & 1)
      tf |= R92S_TXF_BCAST;
   if (flags & HWTX_PROTECT) {
      iv[0] = (UCHAR)g_pn[0];        iv[1] = (UCHAR)(g_pn[0] >> 8);
      iv[2] = 0;                     iv[3] = 0x20;
      iv[4] = (UCHAR)g_pn[1];        iv[5] = (UCHAR)(g_pn[1] >> 8);
      iv[6] = (UCHAR)g_pn[2];        iv[7] = (UCHAR)(g_pn[2] >> 8);
      rc = r8192s_tx_frame(R92S_QSLT_BE, hdr, hlen, (UCHAR FAR *)iv, body, blen, rate,
                           (USHORT)(tf | R92S_TXF_SEC));
      if (rc == 0 && ++g_pn[0] == 0 && ++g_pn[1] == 0)
         g_pn[2]++;
   } else {
      rc = r8192s_tx_frame(R92S_QSLT_BE, hdr, hlen, 0, body, blen, rate, tf);
   }
   return rc;
}

/* ---- scan (2.4 GHz channels 1-13) ----------------------------------------------------------------- */
static void tx_probe(UCHAR ch)
{
   static UCHAR f[64];
   static const UCHAR r24[8] = { 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24 };
   static const UCHAR x24[4] = { 0x30, 0x48, 0x60, 0x6C };
   static USHORT seq;
   USHORT i, n;

   fmemset((UCHAR FAR *)f, 0, sizeof(f));
   f[0] = 0x40;
   for (i = 0; i < 6; i++) {
      f[4 + i]  = 0xFF;
      f[10 + i] = g_mymac[i];
      f[16 + i] = 0xFF;
   }
   seq = (USHORT)((seq + 1) & 0x0FFF);
   f[22] = (UCHAR)(seq << 4);
   f[23] = (UCHAR)(seq >> 4);
   n = 24;
   f[n++] = 0; f[n++] = 0;
   f[n++] = 1; f[n++] = 8;
   for (i = 0; i < 8; i++) f[n++] = r24[i];
   f[n++] = 50; f[n++] = 4;
   for (i = 0; i < 4; i++) f[n++] = x24[i];
   f[n++] = 3; f[n++] = 1; f[n++] = ch;
   r8192s_hw_mgmt_tx((UCHAR FAR *)f, n);
}

int r8192s_hw_scan(void)
{
   UCHAR ch;

   if (!g_hw_ready)
      return -1;
   g92s_scan_n++;
   if (g_joined)
      return 0;
   r8192s_dig_set(0x17);
   r92s_w32(R92S_RCR, R92S_RCR_SCAN);
   for (ch = 1; ch <= 13; ch++) {
      ULONG t0;

      r8192s_set_channel(ch);
      g92s_curch = ch;
      r8192s_hw_service();
      dd_msleep(5);
      tx_probe(ch);
      t0 = dd_ms();
      while ((long)(dd_ms() - t0) < 110L) {
         r8192s_hw_service();
         dd_msleep(4);
      }
   }
   sta_age();
   return 0;
}

/* ---- join / leave --------------------------------------------------------------------------------- */
int r8192s_hw_chan_ht40(UCHAR ch)  { (void)ch; return 0; }
int r8192s_hw_chan_vht80(UCHAR ch) { (void)ch; return 0; }

static void set_media_status(UCHAR mode)
{
   UCHAR msr = (UCHAR)((r92s_r8(R92S_MSR) & ~0x03) | (mode & 0x03));
   ULONG tcr;

   r92s_w8(R92S_MSR, msr);
   tcr = r92s_r32(R92S_TCR);
   r92s_w32(R92S_TCR, tcr & ~0x00000100UL);  /* toggle TSFEN (rtl92se_set_media_status)                 */
   r92s_w32(R92S_TCR, tcr |  0x00000100UL);
}

int r8192s_hw_join_prepare(struct net_s *n)
{
   USHORT i;

   if (!g_hw_ready || n->ch < 1 || n->ch > 14)
      return -1;
   for (i = 0; i < 6; i++)
      r92s_w8((USHORT)(R92S_BSSIDR + i), 0);
   r92s_w32(R92S_RCR, R92S_RCR_SCAN);
   r8192s_keys_reset(0);
   r8192s_set_channel(n->ch);
   g92s_curch = n->ch;
   g_ra_idx = 1;
   g_ra_cnt = 0;
   dd_msleep(10);
   return 0;
}

int r8192s_hw_join_complete(void)
{
   USHORT i;

   for (i = 0; i < 6; i++)
      r92s_w8((USHORT)(R92S_BSSIDR + i), g_jbssid[i]);
   set_media_status(0x02);                   /* MSR_INFRA                                               */
   r92s_w32(R92S_RCR, R92S_RCR_LINKED);
   r92s_w16(R92S_BCN_INTERVAL, g_jbcn);
   r92s_w8(R92S_SECR, (UCHAR)(g_open_net ? 0x00 : 0x0C));
   g_jnss = g_hw_nss;
   g_next_chk = dd_ms() + 1000UL;
   return 0;
}

void r8192s_hw_leave(void)
{
   USHORT i;

   if (!g_hw_ready)
      return;
   for (i = 0; i < 6; i++)
      r92s_w8((USHORT)(R92S_BSSIDR + i), 0);
   set_media_status(0x00);                   /* MSR_NOLINK                                              */
   r92s_w32(R92S_RCR, R92S_RCR_SCAN);
   r8192s_keys_reset(0);
   r8192s_dig_set(0x20);
}

void r8192s_sta_reset(void)
{
   g_ptk_ok = 0;
   pn_reset();
   g_ra_idx = 1;
}

void r8192s_link_tick(void)
{
   ULONG  now = dd_ms();
   USHORT k, seen = 0;

   if ((long)(now - g_next_chk) < 0L)
      return;
   g_next_chk = now + 1000UL;
   r8192s_dig_tick();
   if (!g_joined)
      return;
   for (k = 0; k < g_nnet; k++)
      if (fmemeq((UCHAR FAR *)g_net[k].bssid, (UCHAR FAR *)g_jbssid, 6)) {
         if ((long)(now - g_net[k].seen) < 10000L)
            seen = 1;
         break;
      }
   if ((long)(now - g_ap_seen) < 10000L)
      seen = 1;
   if (!seen)
      sta_lost();
}
