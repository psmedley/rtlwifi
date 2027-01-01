/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * rtl_mux.c - Runtime chipset dispatcher unifying all Realtek PCIe WiFi back ends
 * into a single RTLWIF32.OS2 driver binary.
 *
 * At INIT, pci_find() probes each PCI function through hw_pci_match():
 *   - 10EC:8821        -> g_rtw_ops    (RTL8821AE, rtlwifi back end, src/rtw/)
 *   - 10EC:C821 / B821 -> g_r88_ops    (RTL8821CE, rtw88 back end,   src/rtw88/)
 *   - 10EC:C822 / C82F -> g_r8822c_ops (RTL8822CE, rtw88 back end,   src/rtw88/)
 *   - 10EC:8723             -> g_r8723_ops  (RTL8723AE, rtlwifi back end, src/r8723/)
 *   - 10EC:8171..8174/8192  -> g_r8192s_ops (RTL8191SE/8192SE, rtlwifi back end, src/r8192s/)
 *   - 10EC:8852 / A85A      -> g_r89_ops    (RTL8852AE, rtw89 back end,   src/rtw89/)
 * All subsequent hw_* calls forward directly to the selected operations table.
 */
#include "drv.h"

USHORT g_hw_ready, g_hw_failed, g_hw_state;
UCHAR  g_hw_mac[6];
UCHAR  g_hw_nss = 1;

static const hw_ops_t *const g_backends[] = {
   &g_rtw_ops,
   &g_r88_ops,
   &g_r8822c_ops,
   &g_r8723_ops,
   &g_r8192s_ops,
   &g_r89_ops,
};
#define N_BACKENDS (sizeof(g_backends) / sizeof(g_backends[0]))

static const hw_ops_t *g_hw;
static char *g_unmatched_name = "no supported Realtek PCIe WiFi adapter";

int hw_pci_match(USHORT ven, USHORT dev, USHORT subven, USHORT subdev)
{
   USHORT i;

   for (i = 0; i < N_BACKENDS; i++) {
      g_hw_nss = 1;
      if (g_backends[i]->pci_match(ven, dev, subven, subdev)) {
         g_hw = g_backends[i];
         return 1;
      }
   }
   if (!g_hw && ven == 0x10EC && dev == 0x8812)
      g_unmatched_name = "Realtek RTL8812AE (2x2): recognised, not supported by this driver";
   return 0;
}

char *hw_name(void)
{
   return g_hw ? g_hw->name() : g_unmatched_name;
}

char *hw_fw_name(void)
{
   return g_hw ? g_hw->fw_name() : "RTL8192S.FW / RTL8723B.FW / RTL8821AE.FW / RTL8821CE.FW / RTL8822CE.FW / RTL8852AE.FW";
}

USHORT hw_boot_fw_files(const char **f1, const char **f2)
{
   return g_hw ? g_hw->boot_fw_files(f1, f2) : 0;
}

int hw_fw_is_mine(UCHAR *head, USHORT n)
{
   return g_hw ? g_hw->fw_is_mine(head, n) : 0;
}

int hw_fw_is_other(UCHAR *head, USHORT n)
{
   USHORT i;

   if (!g_hw)
      return 0;
   for (i = 0; i < N_BACKENDS; i++) {
      if (g_backends[i] != g_hw && g_backends[i]->fw_is_mine(head, n))
         return 1;
   }
   return 0;
}

UCHAR hw_vendor_oui(USHORT i)
{
   static const UCHAR rtk[3] = { 0x00, 0xE0, 0x4C };

   if (g_hw_mac[0] | g_hw_mac[1] | g_hw_mac[2])
      return g_hw_mac[i < 3 ? i : 0];
   return rtk[i < 3 ? i : 0];
}

int    hw_up(void)                                               { return g_hw ? g_hw->up() : -1; }
void   hw_down(void)                                             { if (g_hw) g_hw->down(); }
void   hw_service(void)                                          { if (g_hw) g_hw->service(); }
int    hw_wait(USHORT *flag, USHORT ms)                          { return g_hw ? g_hw->wait(flag, ms) : -1; }
USHORT hw_irq(void)                                              { return g_hw ? g_hw->irq() : 0; }
void   hw_hook(void)                                             { if (g_hw) g_hw->hook(); }
void   hw_irq_enable(void)                                       { if (g_hw) g_hw->irq_enable(); }
void   hw_status(void (*ps)(const char *), void (*ph)(ULONG v, USHORT digits), void (*nl)(void))
{
   if (g_hw) g_hw->status(ps, ph, nl);
}
int    hw_cmd(char *c)                                           { return g_hw ? g_hw->cmd(c) : 0; }
int    hw_scan(void)                                             { return g_hw ? g_hw->scan() : -1; }
int    hw_chan_vht80(UCHAR ch)                                   { return g_hw ? g_hw->chan_vht80(ch) : 0; }
int    hw_chan_ht40(UCHAR ch)                                    { return g_hw ? g_hw->chan_ht40(ch) : 0; }
int    hw_join_prepare(struct net_s *n)                          { return g_hw ? g_hw->join_prepare(n) : -1; }
int    hw_join_complete(void)                                    { return g_hw ? g_hw->join_complete() : -1; }
void   hw_leave(void)                                            { if (g_hw) g_hw->leave(); }
int    hw_mgmt_tx(UCHAR *frame, USHORT len)                      { return g_hw ? g_hw->mgmt_tx(frame, len) : -1; }
int    hw_key_set(UCHAR *key, USHORT klen, USHORT pw, UCHAR idx) { return g_hw ? g_hw->key_set(key, klen, pw, idx) : -1; }
int    hw_key_clear(USHORT pw, UCHAR idx)                        { return g_hw ? g_hw->key_clear(pw, idx) : -1; }
int    hw_data_tx(UCHAR *hdr, USHORT hlen, UCHAR *body, USHORT blen, USHORT flags)
{
   return g_hw ? g_hw->data_tx(hdr, hlen, body, blen, flags) : -1;
}

int hw_tx_room(void)
{
   return (g_hw && g_hw->tx_room) ? g_hw->tx_room() : 1;
}

/* Receive BA is handled autonomously by both chips' MACs + wlan/sta.c reorder buffer; TX aggregation is not offered. */
int    hw_ba_start(UCHAR tid, USHORT ssn, USHORT win)            { (void)tid; (void)ssn; (void)win; return 0; }
int    hw_ba_stop(UCHAR tid)                                     { (void)tid; return 0; }
int    hw_txagg_active(void)                                     { return 0; }
int    hw_txagg_ok(void)                                         { return 0; }
USHORT hw_qos_sn(void)                                           { return 0; }
void   hw_txagg_offer(UCHAR tid, USHORT win)                     { (void)tid; (void)win; }
void   hw_txagg_stop(UCHAR tid)                                  { (void)tid; }
