/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * m32.c - the MAC32 face of RTLWIF32.OS2: the pure 32-bit build.
 *
 * MAC32 (draft 0.4, OS2TCPIP project, mac32.h under 0BSD) replaces the NDIS 2.0.1 MAC layer (ndis.c, ndis16.asm,
 * startup16.asm, rt32.asm and their 16:16 tables, thunks and GDT selectors). The stack calls the MAC's chip
 * functions directly as flat 32-bit calls (struct mac32_ops); the MAC calls the stack (struct mac32_svc) for receive
 * buffers, frame delivery, link state, PCI, the interrupt, the deferred service, DMA memory and register mapping.
 * The only 16-bit code left is the template header (m32hdr.asm: device header WRND32$, strategy entry, registration
 * with \DEV\MAC32$); it hands every request to mac32_init / mac32_strategy below as a flat call.
 *
 * Life of the driver:
 *   DEVICE=RTLWIF32.OS2 /V  -> m32hdr INIT registers mac32_card with \DEV\MAC32$ (PROTMAN.OS2 of OS2TCPIP 1.0.0.15+)
 *   INITCOMPLETE           -> mac32_init: segments locked, PROTOCOL.INI read (svc->ini_get), DMA chunks, PCI search,
 *                             the interrupt and the deferred service attached, the (placeholder) MAC address set
 *   STARTUP.CMD            -> copy /b firmware \DEV\WRND32$ : mac32_strategy WRITE -> blob; hw_up brings the chip up
 *   AFINETK binds          -> ops->open; svc->link tells the stack when the station is associated and keyed
 *   frames                 -> ops->transmit (stack -> sta_tx); the deferred service receives (sta.c -> os_rx_get /
 *                             os_rx_put) and calls svc->rx_deliver
 *   wpa_supplicant / WLAN Monitor -> GenMAC OIDs through mac32_strategy GENIOCTL (join, scan, keys), unchanged
 *
 * Rules of MAC32 kept here (mac32.h Notes):
 *   - the interrupt handler only asks the chip, masks it (hw_irq) and arms the defer; the stack is called at task
 *     time only (the defer, poll, an op or a strategy request), never from the handler or from a timer;
 *   - two CPUs: the chip rings have their own spin locks (rtprim.asm rt_lock_*); the transmit bounce buffer has one;
 *   - transmit gets one contiguous frame; sta_tx edits its input (LLC header), so the frame is copied first.
 *
 * Not offered by MAC32 1.0 (questions 6 of the draft): MSI through ACPI.PSD, Resource Manager registration, a file
 * service for the firmware. The firmware still arrives by "copy /b ... \DEV\WRND32$"; the interrupt is the shared
 * legacy line; the MSI and RM options of PROTOCOL.INI are read and ignored.
 */
#include "drv.h"
#include "mac32.h"

#define MAX_FRAME_SIZE 1514

/* ---- the card -------------------------------------------------------------------------------------------- */
static int  MAC32_CALL m32_fw_name(struct mac32 *m, unsigned i, char *name, unsigned len);
static int  MAC32_CALL m32_open(struct mac32 *m);
static void MAC32_CALL m32_close(struct mac32 *m);
static int  MAC32_CALL m32_transmit(struct mac32 *m, const void *frame, unsigned len);
static void MAC32_CALL m32_poll(struct mac32 *m);

static const struct mac32_ops g_ops = {
   m32_open, m32_close, NULL, m32_transmit, NULL, NULL, m32_poll
};

struct mac32 MAC32_CALL mac32_card = {
   sizeof(struct mac32), MAC32_VERSION, DRV_M32NAME, &g_ops,
   .fw_name = m32_fw_name
};

#define M     (&mac32_card)
#define SVC   (mac32_card.svc)

UCHAR  g_cfgmac;
UCHAR  g_mac_late;                              /* 1 = the stack opened with the placeholder MAC */
USHORT g_lannum = 1;

static USHORT g_opt_v, g_opt_q, g_opt_b, g_opt_bad;
static volatile USHORT g_open;                  /* ops->open ran, ops->close not yet                */
static volatile USHORT g_txwait;                /* transmit answered BUSY: call tx_ready when there is room */
static volatile USHORT g_rxpend;                /* frames queued with rx_put, not delivered yet     */
static USHORT g_link_up, g_link_told;
static uint64_t g_link_bps;
static UCHAR  g_txbuf[MAX_FRAME_SIZE + 64];     /* the frame sta_tx may edit */
static USHORT g_txbuf_lk;
static USHORT g_ready;                          /* mac32_init finished OK                           */
USHORT g_tx_busy_n, g_tx_noaddr_n;

static KEEVMLock g_lock_code32, g_lock_data32;
ULONG  g_cs32_start, g_cs32_len, g_ds32_start, g_ds32_len;

/* ---- time -------------------------------------------------------------------------------------------------- */
ULONG dd_ms(void)
{
   volatile ULONG *sis = (volatile ULONG *)_KernSISData;
   return sis[1];                               /* SIS_MsCount at byte offset +4 in GINFOSEG */
}

#define EVT_SLEEP 0x51434101UL

void dd_msleep(USHORT ms)
{
   KernBlock(EVT_SLEEP, (ULONG)ms, KEE_BLOCK_NOSIGNALS, NULL, NULL);
}

/* ---- messages ------------------------------------------------------------------------------------------------ */
void dd_step(USHORT n)
{
   USHORT i;

   tcom_always('['); tcom_always('S'); tcom_always((char)('0' + n / 10)); tcom_always((char)('0' + n % 10));
   tcom_always(']');
   if (!g_opt_b)
      return;
   for (i = 0; i < n; i++) {
      dd_speaker(1);
      dd_iodelay(50000);
      dd_speaker(0);
      dd_iodelay(50000);
   }
   for (i = 0; i < 6; i++)
      dd_iodelay(60000);
}

/* A line to COM1 and to the stack's log (M32LOG.EXE shows it): boot output has no screen at INITCOMPLETE. */
void os_say(const char *s)
{
   const char *p;

   if (g_opt_q || !s)
      return;
   for (p = s; *p; p++)
      tcom_always(*p);
   tcom_always(13); tcom_always(10);
   if (SVC && SVC->log)
      SVC->log(M, "%s", s);
}

static char g_foundmsg[96];

static char *put_hex(char *d, ULONG v, USHORT digits)
{
   static const char hx[] = "0123456789ABCDEF";
   USHORT i;

   for (i = digits; i > 0; i--)
      *d++ = hx[(v >> ((i - 1) * 4)) & 0x0FUL];
   return d;
}

static char *put_str(char *d, const char *s)
{
   while (*s)
      *d++ = *s++;
   return d;
}

static void say_found(void)
{
   char *d = g_foundmsg;

   d = put_str(d, DRV_NAME ": found ");
   d = put_hex(d, g_pci_ven, 4);
   *d++ = ':';
   d = put_hex(d, g_pci_dev, 4);
   d = put_str(d, " bus ");
   d = put_hex(d, (USHORT)(g_pci_bdf >> 8), 2);
   d = put_str(d, " dev ");
   d = put_hex(d, (USHORT)((g_pci_bdf >> 3) & 0x1F), 2);
   d = put_str(d, " fn ");
   d = put_hex(d, (USHORT)(g_pci_bdf & 7), 1);
   d = put_str(d, " IRQ ");
   d = put_hex(d, g_pci_irq, 2);
   d = put_str(d, " registers at ");
   d = put_hex(d, g_bar0, 8);
   *d = 0;
   os_say(g_foundmsg);
}

/* ---- Lock 32-bit CODE32 and DGROUP permanently into physical RAM ---------------------------------------------- */
static int lock_segments32(void)
{
   ULONG b, e, sz;

   b = ((ULONG)_OffBeginDS32) & ~0xFFFUL;
   e = ((ULONG)_OffFinalDS32 + 0xFFFUL) & ~0xFFFUL;
   sz = (e > b) ? (e - b) : 4096UL;
   g_ds32_start = b;
   g_ds32_len   = sz;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)b, sz, &g_lock_data32, (KEEVMPageList *)-1, NULL))
      return -1;

   b = ((ULONG)_OffBeginCS32) & ~0xFFFUL;
   e = ((ULONG)_OffFinalCS32 + 0xFFFUL) & ~0xFFFUL;
   sz = (e > b) ? (e - b) : 4096UL;
   g_cs32_start = b;
   g_cs32_len   = sz;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)b, sz, &g_lock_code32, (KEEVMPageList *)-1, NULL))
      return -2;
   return 0;
}

/* ---- DEVICE= switches ------------------------------------------------------------------------------------------- */
static void parse_args(const char *p)
{
   char c;

   if (!p)
      return;
   while (*p) {
      if (*p == '/') {
         c = (char)(p[1] & 0xDF);
         if (c == 'V')      g_opt_v = 1;
         else if (c == 'Q') g_opt_q = 1;
         else if (c == 'B') g_opt_b = 1;
         else if (c == 'W') ;                   /* the 30 s boot pause: not possible at INITCOMPLETE */
         else if (c == 'S' && p[2] >= '1' && p[2] <= '9') ;   /* the early stops belonged to the 16-bit INIT */
         else if (c == 'A' && (p[2] & 0xDF) == 'A') ;
         else               g_opt_bad = 1;
      }
      p++;
   }
}

/* ---- PROTOCOL.INI (svc->ini_get: the keywords of the [RTLWIFI_NIF] section) ------------------------------------- */
static int ini_str(const char *key, char *val, unsigned len)
{
   char tmp[64];
   int  n;
   unsigned i, k = 0;

   if (!SVC || !SVC->ini_get)
      return -1;
   tmp[0] = 0;
   n = SVC->ini_get(M, key, tmp, sizeof(tmp));
   if (n < 0)
      return -1;
   tmp[sizeof(tmp) - 1] = 0;
   for (i = 0; tmp[i] == ' ' || tmp[i] == '\t' || tmp[i] == '"'; i++) ;
   while (tmp[i] && k + 1 < len)
      val[k++] = tmp[i++];
   val[k] = 0;
   return (int)k;
}

static ULONG ini_num(const char *key, ULONG dflt)
{
   char  v[24];
   ULONG w = 0;
   int   any = 0;
   USHORT i;

   if (ini_str(key, v, sizeof(v)) < 0)
      return dflt;
   for (i = 0; v[i]; i++)
      if (v[i] >= '0' && v[i] <= '9') {
         w = w * 10 + (ULONG)(v[i] - '0');
         any = 1;
      } else if (any)
         break;
   return any ? w : dflt;
}

static void read_ini(void)
{
   char   v[64];
   UCHAR  m[6];
   USHORT n = 0, i;
   char   c;
   ULONG  w;

   g_msi_want = (USHORT)(ini_num("MSI", 1UL) == 0 ? 0 : 1);
   w = ini_num("MAXWIDTH", 80UL);
   g_maxw = (UCHAR)(w >= 80 ? 2 : (w >= 40 ? 1 : 0));
   g_ampdu = (UCHAR)(ini_num("AMPDU", 1UL) == 0 ? 0 : 1);
   g_aggtx = (UCHAR)(ini_num("AGGTX", 1UL) == 0 ? 0 : 1);
   g_powersave = (UCHAR)(ini_num("POWERSAVE", 0UL) == 1 ? 1 : 0);
   g_rateadapt = (UCHAR)(ini_num("RATEADAPT", 1UL) == 0 ? 0 : 1);
   g_maxnss = (UCHAR)(ini_num("STREAMS", 2UL) == 1 ? 1 : 2);
   if (ini_str("BAND", v, sizeof(v)) > 0)
      g_bandmode = (UCHAR)(v[0] == '5' ? 5 : (v[0] == '2' ? 2 : 0));
   w = ini_num("CHANNEL", 0UL);
   g_forcech = (UCHAR)(w < 255 ? w : 0);
   if (ini_str("NETADDRESS", v, sizeof(v)) > 0) {
      for (i = 0; v[i] && n < 12; i++) {
         c = v[i];
         if (c >= '0' && c <= '9') c = (char)(c - '0');
         else if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 10);
         else if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 10);
         else continue;
         if (n & 1) m[n >> 1] = (UCHAR)((m[n >> 1] << 4) | c);
         else       m[n >> 1] = (UCHAR)c;
         n++;
      }
      if (n == 12 && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) && !(m[0] & 1)) {   /* all zeros = "the adapter's own" */
         for (n = 0; n < 6; n++)
            g_mymac[n] = m[n];
         g_cfgmac = 1;
      }
   }
}

/* ---- the MAC address ------------------------------------------------------------------------------------------- */
static void set_card_addr(const UCHAR *a)
{
   USHORT i;

   for (i = 0; i < 6; i++)
      M->perm_addr[i] = M->cur_addr[i] = a[i];
}

/* The adapter's own address, once the eFuse is read. 0 = taken. Once the stack has opened the card it has the address
 * it saw: a different one is refused (the radio then keeps using that address; see g_mac_late). */
int os_set_mac(UCHAR *m)
{
   USHORT i;

   if (g_open) {
      for (i = 0; i < 6; i++)
         if (M->cur_addr[i] != m[i])
            return -1;
      return 0;
   }
   set_card_addr(m);
   return 0;
}

/* Locally administered placeholder MAC if the stack opens before firmware brings up the chip (stable across boots). */
void os_default_mac(void)
{
   USHORT h[3], i, k;
   USHORT v[7];

   if (g_cfgmac)
      return;
   v[0] = g_pci_ven; v[1] = g_pci_dev; v[2] = g_pci_subven; v[3] = g_pci_subdev;
   v[4] = (USHORT)(g_pci_bdf ^ ((USHORT)g_pci_rev << 8));
   v[5] = LO16(g_bar0); v[6] = HI16(g_bar0);
   h[0] = 0x6A5B; h[1] = 0x2C71; h[2] = 0x93E5;
   for (k = 0; k < 4; k++)
      for (i = 0; i < 7; i++) {
         h[0] = (USHORT)(((h[0] << 5) | (h[0] >> 11)) ^ v[i] ^ h[2]);
         h[1] = (USHORT)(((h[1] << 3) | (h[1] >> 13)) + v[(i + 3) % 7] + h[0]);
         h[2] = (USHORT)(((h[2] << 7) | (h[2] >> 9)) ^ h[1] ^ (USHORT)(i + 1));
      }
   g_mymac[0] = 0x02;
   g_mymac[1] = (UCHAR)(h[0] >> 8);
   g_mymac[2] = (UCHAR)h[0];
   g_mymac[3] = (UCHAR)(h[1] >> 8);
   g_mymac[4] = (UCHAR)h[1];
   g_mymac[5] = (UCHAR)h[2];
   set_card_addr(g_mymac);
}

/* ---- receive: sta.c -> the stack ------------------------------------------------------------------------------------ */
static UCHAR *g_rx_cur;

UCHAR *os_rx_get(void **h)
{
   void *p;

   if (!g_open) {
      M->stats.rx_nobuf++;
      return NULL;
   }
   p = SVC->rx_get(M, h);
   if (!p) {
      M->stats.rx_nobuf++;
      return NULL;
   }
   g_rx_cur = (UCHAR *)p;
   return (UCHAR *)p;
}

void os_rx_free(void *h)
{
   if (h)
      SVC->rx_free(M, h);
}

void os_rx_put(void *h, USHORT len)
{
   UCHAR *d = g_rx_cur;

   if (!g_open || len < 14) {
      SVC->rx_free(M, h);
      return;
   }
   M->stats.rx_frames++;
   M->stats.rx_bytes += len;
   if (d && (d[0] & 1)) {
      if (d[0] == 0xFF && d[1] == 0xFF && d[2] == 0xFF && d[3] == 0xFF && d[4] == 0xFF && d[5] == 0xFF)
         M->stats.rx_bcast++;
      else
         M->stats.rx_mcast++;
   }
   SVC->rx_put(M, h, len);
   g_rxpend = 1;
}

/* Task time: hand the queued frames to the stack, wake a transmit that was told BUSY. */
void os_rx_flush(void)
{
   if (!g_open)
      return;
   if (g_rxpend) {
      g_rxpend = 0;
      SVC->rx_deliver(M);
   }
   /* tx_ready means "there is room now" (MAC32 0.9): only when the data queue has a free entry, or the stack and the card go
    * round in a loop (BUSY, tx_ready, BUSY ...). The back ends answer from their ring's read pointer; m32_poll is the net
    * under this (about once a second, whatever the ring says). */
   if (g_txwait && hw_tx_room()) {
      g_txwait = 0;
      SVC->tx_ready(M);
   }
}

/* ---- link state: up = associated (and keyed, with WPA) ------------------------------------------------------------ */
static uint64_t nominal_bps(void)
{
   if (g_jht) {
      if (g_j80) return 433000000ULL;
      if (g_j40) return 150000000ULL;
      return 72000000ULL;
   }
   return 54000000ULL;
}

void os_link_check(void)
{
   int      up = (g_joined && g_authorized) ? 1 : 0;
   uint64_t bps = up ? nominal_bps() : 0ULL;

   if (!g_open)
      return;
   if (g_link_told && up == (int)g_link_up && bps == g_link_bps)
      return;
   g_link_told = 1;
   g_link_up = (USHORT)up;
   g_link_bps = bps;
   SVC->link(M, up, bps);
}

/* ---- transmit: the stack -> sta_tx ------------------------------------------------------------------------------------ */
static int MAC32_CALL m32_transmit(struct mac32 *m, const void *frame, unsigned len)
{
   USHORT fl, cid;
   int    r;
   UCHAR *d;

   (void)m;
   if (!g_open)
      return MAC32_NOLINK;
   if (len < 14 || len > MAX_FRAME_SIZE) {
      M->stats.tx_err++;
      return MAC32_OK;                          /* dropped: nothing a retry would change */
   }
   if (!g_joined || !g_authorized) {
      g_tx_noaddr_n++;
      return MAC32_NOLINK;
   }
   cid = (USHORT)(rt_cpu_id() + 1);
   fl = rt_irq_save();
   if (rt_lock_acquire(&g_txbuf_lk, cid)) {     /* this CPU is already in here (transmit from inside rx_deliver) */
      rt_irq_restore(fl);
      g_tx_busy_n++;
      g_txwait = 1;
      return MAC32_BUSY;
   }
   rt_movmem(g_txbuf, frame, (USHORT)len);
   d = g_txbuf;
   r = sta_tx(d, (USHORT)len);
   rt_lock_release(&g_txbuf_lk);
   rt_irq_restore(fl);
   if (r == 0) {
      M->stats.tx_frames++;
      M->stats.tx_bytes += len;
      if (d[0] & 1) {
         if (d[0] == 0xFF && d[1] == 0xFF && d[2] == 0xFF && d[3] == 0xFF && d[4] == 0xFF && d[5] == 0xFF)
            M->stats.tx_bcast++;
         else
            M->stats.tx_mcast++;
      }
      return MAC32_OK;
   }
   if (r == -2) {                               /* no room (or re-entered): the stack sends again after tx_ready */
      g_tx_busy_n++;
      g_txwait = 1;
      return MAC32_BUSY;
   }
   if (!g_joined || !g_authorized)
      return MAC32_NOLINK;
   M->stats.tx_err++;
   return MAC32_OK;
}

/* ---- ops ---------------------------------------------------------------------------------------------------------- */
static int MAC32_CALL m32_open(struct mac32 *m)
{
   (void)m;
   g_open = 1;
   g_link_told = 0;
   os_link_check();                             /* once after open */
   return 0;
}

static void MAC32_CALL m32_close(struct mac32 *m)
{
   (void)m;
   g_open = 0;
   g_txwait = 0;
   g_rxpend = 0;
}

/* About once a second at task time: keep the chip serviced (a lost interrupt), the link and the stack in step. */
static void MAC32_CALL m32_poll(struct mac32 *m)
{
   (void)m;
   if (g_hw_ready)
      hw_service();
   if (g_open && g_txwait) {                    /* the safety net: a wake the ring check missed */
      g_txwait = 0;
      SVC->tx_ready(M);
   }
   os_rx_flush();
   os_link_check();
}

/* ---- firmware: PROTMAN reads the files at INIT (MAC32 1.2), we take them in mac32_init ------------------------------ */
/* The back end names its files (hw_boot_fw_files): alt 0 = one file; 1 = the second only if the first did not come; 2 = both
 * (slot 1 and slot 2). They sit in a folder RTLWIFI\ beside the driver (C:\IBMCOM\MACS\RTLWIFI\RTL8821AE.FW ...). fw_name runs
 * at INIT: pci_find has the back end chosen, nothing touches the card. */
static char   g_fwn1[64], g_fwn2[64];
static USHORT g_fw_alt;
static UCHAR  g_fwn2_set;                       /* the back end named a second file */

/* The boot-firmware state the status text shows (what the 16-bit build kept in INIT's data). */
USHORT g_opt_f = 3;                             /* the firmware comes at boot (MAC32: always) */
UCHAR  g_in_initdone;                           /* 0: hw_up never runs inside the boot sequence here */
UCHAR  g_boot_irq_pend;
UCHAR  g_boot_mac_set;
USHORT g_boot_fw_open_rc, g_boot_fw_err, g_boot_fw2_open_rc, g_boot_fw2_err, g_boot_fw_alt_mode;
ULONG  g_boot_fw_len, g_boot_fw2_len;
int    g_boot_up_rc;

void boot_irq_finish(void) { }                  /* the interrupt is attached in mac32_init already */

static void fw_set(char *dst, const char *f)
{
   static const char pfx[] = "RTLWIFI\\";
   unsigned i = 0, j = 0;

   while (pfx[j] && i < 62)
      dst[i++] = pfx[j++];
   for (j = 0; f && f[j] && i < 63; j++)
      dst[i++] = f[j];
   dst[i] = 0;
}

static int fw_names(void)
{
   const char *f1 = NULL, *f2 = NULL;

   if (pci_find() != 0)
      return -1;
   g_fw_alt = hw_boot_fw_files(&f1, &f2);
   if (!f1)
      return -1;
   fw_set(g_fwn1, f1);
   fw_set(g_fwn2, f2);
   g_fwn2_set = (UCHAR)(f2 && *f2);
   return 0;
}

static int MAC32_CALL m32_fw_name(struct mac32 *m, unsigned i, char *name, unsigned len)
{
   const char *s;
   unsigned    k;

   if (i == 0) {
      if (fw_names())
         return -1;
      s = g_fwn1;
   } else if (i == 1 && g_fw_alt && g_fwn2_set) {
      /* mode 1: the second file only when the first did not come; mode 2: always */
      if (g_fw_alt == 1 && m->svc->file_get(m, g_fwn1, NULL) != NULL)
         return -1;
      s = g_fwn2;
   } else
      return -1;
   for (k = 0; k + 1 < len && s[k]; k++)
      name[k] = s[k];
   name[k] = 0;
   return 0;
}

/* One file PROTMAN holds into a blob; 0 = in, else an error code for the status text. */
static USHORT load_file(const char *name, BLOB *b, ULONG *lenp)
{
   const void *p;
   uint32_t    n = 0;

   p = SVC->file_get(M, name, &n);
   if (!p)
      return 1;
   if (n < 64UL) {
      SVC->file_free(M, name);
      return 2;
   }
   blob_reset(b);
   if (blob_write_flat(b, (const UCHAR *)p, n)) {
      blob_reset(b);
      SVC->file_free(M, name);
      return 3;
   }
   b->done = 1;
   *lenp = n;
   SVC->file_free(M, name);
   return 0;
}

/* mac32_init: the files PROTMAN holds go into the blobs the hal reads (as the copy to \DEV\WRND32$ would); they are given
 * back. Returns 1 if some firmware is in. */
static int take_firmware(void)
{
   USHORT rc1, rc2 = 0;

   if (!MAC32_HAS(M, file_get) || !g_fwn1[0])
      return 0;
   g_boot_fw_alt_mode = g_fw_alt;
   rc1 = load_file(g_fwn1, &g_fwblob, &g_boot_fw_len);
   g_boot_fw_open_rc = rc1;
   g_boot_fw_err = rc1;
   if (g_fw_alt == 1 && rc1) {                  /* the second file in slot 1 */
      rc2 = load_file(g_fwn2, &g_fwblob, &g_boot_fw_len);
      g_boot_fw2_open_rc = g_boot_fw2_err = rc2;
      return rc2 == 0;
   }
   if (g_fw_alt == 2) {
      rc2 = load_file(g_fwn2, &g_fwblob2, &g_boot_fw2_len);
      g_boot_fw2_open_rc = g_boot_fw2_err = rc2;
   }
   return rc1 == 0 || (g_fw_alt == 2 && rc2 == 0);
}

void os_adopt_hw_mac(const UCHAR *hw_mac)
{
   if (!hw_mac || !(hw_mac[0] | hw_mac[1] | hw_mac[2] | hw_mac[3] | hw_mac[4] | hw_mac[5]) || (hw_mac[0] & 1) || g_cfgmac)
      return;
   /* The adapter's own address, only while the stack has not opened the card (MAC32: until ops->open); after that the
    * radio keeps the address the stack holds, or its frames would carry another source address. */
   if (os_set_mac((UCHAR *)hw_mac) == 0) {
      rt_movmem(g_mymac, (void *)hw_mac, 6);
      g_boot_mac_set = 1;
      g_mac_late = 0;
   } else
      g_mac_late = 1;
}

/* ---- the card's setup: INITCOMPLETE ------------------------------------------------------------------------------------ */
int MAC32_CALL mac32_init(struct mac32 *m, const char *args)
{
   if (!m->svc || m->svc->size < sizeof(struct mac32_svc) || (m->svc->version >> 8) != (MAC32_VERSION >> 8)) {
      tcom_always('['); tcom_always('V'); tcom_always(']');
      return -1;
   }
   parse_args(args);
   dd_step(1);
   if (lock_segments32()) {
      os_say(DRV_NAME ": could not be loaded: KernVMLock failed on the 32-bit objects.");
      return -2;
   }
   read_ini();
   dd_step(2);
   if (mem_init()) {
      os_say(DRV_NAME ": could not be loaded: no memory for DMA buffers.");
      return -3;
   }
   dd_step(3);
   if (pci_find()) {
      os_say(DRV_NAME ": could not be loaded: no " DRV_CHIP " adapter found.");
      os_say(hw_name());
      mem_release();
      return -4;
   }
   if (!g_bar0) {
      os_say(DRV_NAME ": could not be loaded: the adapter's registers are above 4 GB or not memory-mapped (BAR2).");
      mem_release();
      return -5;
   }
   say_found();
   dd_step(4);
   /* The deferred service and the interrupt line are attached now (as MAC32 intends); the chip stays masked until hw_up
    * and the handler asks it only when it is up. hw_up calls both again: they do nothing the second time. */
   if (hook_init())
      os_say(DRV_NAME ": warning - the deferred service could not be added.");
   else if (irq_hook())
      os_say(DRV_NAME ": warning - the interrupt could not be attached (the chip is polled).");
   else
      os_say(g_msi ? DRV_NAME ": interrupt: MSI (a vector of its own)." : DRV_NAME ": interrupt: the shared legacy line.");
   os_default_mac();                            /* the placeholder, unless PROTOCOL.INI has NETADDRESS */
   if (g_cfgmac)
      set_card_addr(g_mymac);
   m->max_frame = MAX_FRAME_SIZE;
   m->caps = 0;
   m->media = MAC32_MEDIA_WIFI;
   dd_step(5);
   if (g_opt_bad)
      os_say(DRV_NAME ": warning - unknown option ignored (valid: /V /Q /B).");
   if (g_opt_v) {
      os_say(DRV_NAME ": " DRV_CHIP " PCIe WLAN driver (MAC32, 32-bit) for OS/2.");
      os_say(hw_name());
      os_say(DRV_NAME ": Version " DRV_VERSION "  Build " DRV_BUILD "  Date " __DATE__ " " __TIME__ ".");
      os_say(DRV_NAME ": MAC32 module " DRV_M32NAME "; GenMAC device WRND32$. Copy the firmware file to it at boot:");
      os_say(hw_fw_name());
   }
   if (take_firmware()) {
      os_say(DRV_NAME ": firmware loaded by PROTMAN; starting the adapter.");
      g_boot_up_rc = 0;
      nic_lock();
      g_hw_failed = 0;
      hw_up();
      nic_unlock();
   } else
      os_say(DRV_NAME ": no firmware from PROTMAN; copy the firmware file to \\DEV\\WRND32$ (STARTUP.CMD).");
   g_ready = 1;
   return 0;
}

/* ---- every other request packet (flat) ---------------------------------------------------------------------------------- */
unsigned MAC32_CALL mac32_strategy(struct mac32 *m, void *rpv)
{
   RPH *rph = (RPH *)rpv;

   (void)m;
   rph->Status = 0;
   switch (rph->Cmd) {
   case CMD_OPEN:
      dd_dev_open(((RP_OPENCLOSE *)rpv)->sfn);
      break;
   case CMD_CLOSE:
      dd_dev_close(((RP_OPENCLOSE *)rpv)->sfn);
      break;
   case CMD_WRITE: {
      RP_RW *rw = (RP_RW *)rpv;

      dd_dev_write(rw->sfn, rw->Xfer, rw->Count);
      break;
   }
   case CMD_READ: {
      RP_RW *rw = (RP_RW *)rpv;

      rw->Count = dd_dev_read(rw->sfn, rw->Xfer, rw->Count);
      break;
   }
   case CMD_GENIOCTL:
      dd_genmac_ioctl((RP_GENIOCTL *)rpv);
      os_rx_flush();                            /* frames the request path received; a link that changed */
      os_link_check();
      break;
   case CMD_SHUTDOWN:
      dd_shutdown();
      break;
   default:
      break;
   }
   rph->Status |= STDON;
   return rph->Status;
}

/* ---- called by m32hdr.asm (the thunk to the flat stack) ------------------------------------------------------------------ */
ULONG __cdecl m32_enter(ULONG fn, ULONG a1)
{
   if (fn == 1) {                               /* INITCOMPLETE: a1 = flat pointer to the DEVICE= arguments (DevHlp VirtToLin in m32hdr.asm) */
      int rc = mac32_init(M, (const char *)a1);

      if (rc && SVC && SVC->unregister)
         SVC->unregister(M);
      return (ULONG)rc;
   }
   return (ULONG)mac32_strategy(M, (void *)a1);
}

/* ---- for the status text ----------------------------------------------------------------------------------------------------- */
USHORT os_state(USHORT what)
{
   switch (what) {
   case 0:  return g_ready;
   case 1:  return g_open;
   case 2:  return g_link_up;
   case 3:  return (USHORT)M->stats.tx_frames;
   case 4:  return g_tx_busy_n;
   case 5:  return (USHORT)M->stats.rx_frames;
   case 6:  return (USHORT)M->stats.rx_nobuf;
   case 7:  return (USHORT)M->stats.tx_err;
   case 8:  return g_tx_noaddr_n;
   case 9:  return g_txwait;
   }
   return 0;
}
