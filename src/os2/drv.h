/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * drv.h - OS/2 services shared by every module of the mixed 16/32-bit Realtek WiFi driver (RTLWIFI32.OS2).
 */
#ifndef DRV_H
#define DRV_H

#include "os2dd.h"

#define DRV_NAME        "RTLWIFI32"
#define DRV_CHIP        "Realtek PCIe WiFi (RTL8191SE/8192SE / RTL8723AE / RTL8821AE / RTL8821CE / RTL8822CE / RTL8852AE)"
#define DRV_VERSION     "0.1.0-mac32"
#define DRV_BUILD       "MAC32 32-bit"
#define DRV_NIF         "RTLWIFI_NIF"
#define DRV_NIF_LC      "rtlwifi_nif"
#define DRV_NIF_FILE    "RTLWIFI32.NIF"
#define DRV_DESC        "Realtek PCIe WLAN (OS/2 native)"
#define DRV_M32NAME     "WRND32$"                /* the MAC32 module name = DRIVERNAME in PROTOCOL.INI */

#ifndef TRACE
#define TRACE 1
#endif

/* ---- little helpers ---------------------------------------------------------------------------- */
typedef union { ULONG l; USHORT w[2]; UCHAR b[4]; } U32;
#define LO16(x)         ((USHORT)(x))
#define HI16(x)         ((USHORT)(((ULONG)(x)) >> 16))

ULONG  u32_div(ULONG n, ULONG d);
void   put16(UCHAR *p, USHORT v);
void   put32(UCHAR *p, ULONG v);
USHORT get16(UCHAR *p);
ULONG  get32(UCHAR *p);
void   fmemcpy(UCHAR *d, UCHAR *s, USHORT n);
void   fmemset(UCHAR *d, UCHAR c, USHORT n);
int    fmemeq(UCHAR *a, UCHAR *b, USHORT n);

/* ---- trace (dbg.c) ----------------------------------------------------------------------------- */
#if TRACE
#define tcom(c) tcom_always(c)
#else
#define tcom(c) ((void)(c))
#endif
void   tstr(const char *s);
void   th8(UCHAR b);
void   th16(USHORT w);
void   th32(ULONG v);
void   tnl(void);
void   dd_err(const char *what, ULONG v);
extern ULONG g_last_err;
extern char *g_last_err_txt;

void   dd_step(USHORT n);

/* ---- time (strat.c) ---------------------------------------------------------------------------- */
ULONG  dd_ms(void);
void   dd_msleep(USHORT ms);
#define dd_udelay(us) dd_iodelay(us)

/* ---- PCI and MMIO (pci.c; PCI configuration through the MAC32 services) ----------------------------- */
extern USHORT g_pci_bdf;
extern USHORT g_pci_ven, g_pci_dev, g_pci_subven, g_pci_subdev;
extern UCHAR  g_pci_rev, g_pci_irq, g_pci_pin;
extern ULONG  g_bar0;
extern UCHAR  g_bar_cfg;                        /* configuration offset of register BAR (18h = BAR2) */
extern ULONG  g_bar_len;
int    pci_find(void);
ULONG  pci_cfg_rd32(UCHAR reg);
void   pci_cfg_wr32(UCHAR reg, ULONG v);
USHORT pci_cfg_rd16(UCHAR reg);
void   pci_cfg_wr16(UCHAR reg, USHORT v);
int    pci_enable(void);
int    bar_map(void);
void   bar_unmap(void);
ULONG  mmio_rd(ULONG off);
void   mmio_wr(ULONG off, ULONG v);
UCHAR  mmio_rd8(ULONG off);
void   mmio_wr8(ULONG off, UCHAR v);
USHORT mmio_rd16(ULONG off);
void   mmio_wr16(ULONG off, USHORT v);
extern USHORT g_msi_want, g_msi;
extern short  g_msi_rc;
int    irq_hook(void);
void   irq_unhook(void);
void   hook_arm(void);
int    hook_init(void);
extern USHORT g_irq_hooked, g_irq_count, g_irq_spurious, g_nbarsel;

/* ---- Flat 32-bit DMA & Physical Memory (mem.c) ------------------------------------------------- */
typedef struct {
   UCHAR *va;                                   /* flat 32-bit virtual address                      */
   ULONG  phys;                                 /* 32-bit physical (= device DMA) address           */
   ULONG  size;                                 /* dma_big_alloc: the size to give back             */
} DMA;
#define DPTR(d)         ((d).va)

int    mem_init(void);
void   mem_release(void);
int    dma_get(USHORT size, DMA *d);
int    dma_get_al(USHORT size, USHORT align, DMA *d);
USHORT dma_free_bytes(void);
USHORT dma_nchunks(void);
USHORT dma_chunk_free(USHORT c);
int    dma_big_alloc(ULONG size, USHORT align, DMA *d);
void   dma_big_free(DMA *d);
void  *phys_ioremap(ULONG phys, ULONG size);    /* task-time temporary physical mapping (KernVMAlloc) */
void   phys_iounmap(void *va);

/* Firmware blob (up to 4 MB in flat 64 KB KernVMAlloc blocks) */
#define BLOB_MAXBLK  64
typedef struct {
   ULONG  len;
   USHORT nblk;
   USHORT done;
   UCHAR *blk[BLOB_MAXBLK];
} BLOB;
extern BLOB g_fwblob, g_fwblob2;
int    blob_write(BLOB *b, ULONG src_phys, USHORT n);
int    blob_write_flat(BLOB *b, const UCHAR *src, ULONG n);
int    blob_read(BLOB *b, ULONG off, UCHAR *dst, USHORT n);
ULONG  blob_rd32(BLOB *b, ULONG off);
void   blob_reset(BLOB *b);

/* ---- MAC32 face (m32.c) and GenMAC (genmac.c) ------------------------------------------------------- */
extern USHORT g_lannum;
extern UCHAR  g_mymac[6];
extern UCHAR  g_cfgmac;
extern UCHAR  g_mac_late;                       /* 1 = the stack opened with the placeholder MAC    */
int    os_set_mac(UCHAR *m);                    /* the adapter's address, once the eFuse is read    */
void   os_default_mac(void);
void   os_adopt_hw_mac(const UCHAR *hw_mac);     /* the eFuse address, if the stack has not opened yet */
void   boot_irq_finish(void);
extern USHORT g_opt_f;
extern UCHAR  g_in_initdone, g_boot_irq_pend, g_boot_mac_set;
extern USHORT g_boot_fw_open_rc, g_boot_fw_err, g_boot_fw2_open_rc, g_boot_fw2_err, g_boot_fw_alt_mode;
extern ULONG  g_boot_fw_len, g_boot_fw2_len;
extern int    g_boot_up_rc;
UCHAR *os_rx_get(void **handle);                /* a receive buffer of the stack (max_frame bytes)  */
void   os_rx_put(void *handle, USHORT len);     /* the frame is in it: queue it                     */
void   os_rx_free(void *handle);
void   os_rx_flush(void);                       /* hand the queued frames to the stack (task time)  */
void   os_link_check(void);                     /* tell the stack when the link changes (task time) */
USHORT os_state(USHORT what);                   /* counters for the status text                     */
void   os_say(const char *s);
void   dd_genmac_ioctl(RP_GENIOCTL *rp);
void   dd_shutdown(void);
void   nic_lock(void);
void   nic_unlock(void);

/* ---- device read/write (dbg.c) ---------------------------------------------------------------- */
void   dd_dev_open(USHORT sfn);
void   dd_dev_close(USHORT sfn);
void   dd_dev_write(USHORT sfn, ULONG phys, USHORT n);
USHORT dd_dev_read(USHORT sfn, ULONG phys, USHORT n);

#include "hw.h"
#include "wlan.h"

#endif

