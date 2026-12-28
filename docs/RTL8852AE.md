# RTL8852AE back end (src/rtw89/)

The RTL8852AE (PCI `10EC:8852`, `10EC:A85A`) is a dual-band 2x2 WiFi 6 (802.11ax) + Bluetooth PCIe adapter driven by
Linux **rtw89**. It is linked into `RTLWIFI32.OS2` and selected at run time via `src/rtl_mux.c` (`g_r89_ops` behind
`wlan/hw.h`).

Because `wlan/sta.c` is an 802.11a/b/g/n/ac station, the RTL8852AE currently associates as 802.11ac (VHT up to 80 MHz
on 5 GHz) or 802.11n (HT up to 40 MHz on 2.4 GHz), which all WiFi 6 and WiFi 5 access points support natively.

## 1. Architecture & differences from rtw88 (`src/rtw88/`)

| | RTL8821CE (`src/rtw88/`) | RTL8852AE (`src/rtw89/`) |
|---|---|---|
| BAR2 MMIO window | 16 KB | **1 MB** (`0x00100000UL`; BB registers at `0x10000+`, RF direct-mapped at `0x1C000` / `0x1D000`) |
| Firmware | Single 136 KB blob (`RTL8821CE.FW`), DDMA over beacon ring | **1.96 MB multi-FW container** (`RTL8852AE.FW` = `rtw8852a_fw-1.bin`): selects B-cut (`cv=1`) or C-cut (`cv=2`) WCPU image downloaded over PCIe **CH12** (`FWDL`), plus 10 trailing `RTW89_FW_ELEMENT_*` blocks |
| PHY / RF register tables | Compiled into `DGROUP` (`r88_tbl.c`) | **Streamed directly from `g_fwblob`** in 64-entry chunks (`BB_REG`, `RADIO_A`, `RADIO_B`, `RF_NCTL`), saving ~480 KB of locked `DGROUP` |
| Packet engine & DMA | Single MAC + auto-LLT; 8-byte TX/RX BDs | Split **DMAC** + **CMAC** + **DLE** (WDE/PLE) + **HFC**; PCIe 8-byte `TXBD` / `RXBD` rings (`RXQ`, `RPQ`, `ACH0` data, `CH8` mgmt, `CH12` FWDL/H2C, plus dummy rings for unused TX channels) |
| TX descriptor | 48-byte TXD | 64-byte `TXWD` (24B body + 24B info + 8B WP + 8B TXADDR) |
| Firmware control | Legacy mailbox + H2C ring | Structured 8-byte-header **H2C** packets over CH12 (`ROLE_MAINTAIN`, `JOININFO`, `ADDR_CAM`/`BSSID_CAM`, `DEFAULT/ASSOC_CMAC_TBL`, `SEC_CAM`) |
| Hardware CCMP | Direct CAM register writes | `SEC_CAM` H2C + `ADDR_CAM` key binding (`hw_sec_hdr = 0`: driver inserts 8-byte CCMP IV, hardware adds MIC and decrypts RX) |
| Signal strength | Inline PHY status in RX buffer | Separate **PPDU status** packets (`pkt_type = 1`) on `RXQ`, parsed for path-A/B RSSI |

## 2. Files

| File | Role | rtw89 source |
|---|---|---|
| `r89.h` | registers, DLE/HFC constants, TX/RX BD & TXWD structs, H2C headers, shared state | `reg.h`, `pci.h`, `fw.h`, `txrx.h`, `rtw8852a.h` |
| `r89_io.c` | MMIO read/write/mask/poll helpers, direct BB-space RF path-A/B read/write (`0x1C000`/`0x1D000`) | `rtw89.h`, `rtw8852a.c` |
| `r89_fw.c` | `rtw8852a_fw-1.bin` multi-FW header parser, trailing `RTW89_FW_ELEMENT_*` scanner, CH12 WCPU download, H2C builder/sender, host unit-testable (`-DR89_HOST_TEST`) | `fw.c`, `fw.h`, `mac.c` |
| `r89_hal.c` | PCI match (`10EC:8852`, `10EC:A85A`), power on/off, DLE (DLFW & SCC), HFC, DMAC/CMAC init, eFuse logical map (`MAC` at `0x400`, `rfe_type` at `0x2CA`, `xtal_k` at `0x2B9`), WiFi-only BT coex, `hw_up`/`hw_down`, status & debug commands | `mac.c`, `efuse.c`, `coex.c`, `rtw8852a.c`, `rtw8852ae.c` |
| `r89_phy.c` | streaming `BB_REG`/`RADIO_A`/`RADIO_B`/`RF_NCTL` loader with RFE/CV conditional evaluation, RCK, dual-band 20/40/80 MHz channel switch, TX power control | `phy.c`, `rtw8852a.c`, `rtw8852a_rfk.c` |
| `r89_trx.c` | PCIe ring allocation (~235 KB DMA), RXQ/RPQ/ACH0/CH8/CH12/dummy ring init, TXWD + WP + TXADDR formatting, RXQ data/PPDU/C2H and RPQ TX-release drain, MSI/INTx IRQ & service path | `pci.c`, `core.c` |
| `r89_sta.c` | Port 0 VIF init, H2C `ROLE_MAINTAIN`/`JOININFO`/`ADDR_CAM`/`BSSID_CAM`/`CMAC_TBL`/`SEC_CAM`, scan, join/leave, CCMP keys, rate ladder, 10 s link supervision | `mac80211.c`, `cam.c`, `fw.c` |

## 3. Bring-up (`hw_up`; `STATE=` / `R89 step=`)

| Step | What |
|---|---|
| 1 | `RTL8852AE.FW` present in `g_fwblob` |
| 2 | PCI bus master + memory enable, INTx on, ASPM off |
| 3 | BAR2 mapped (1 MB) |
| 4 | DMA rings allocated (~235 KB), IRQ hooked (or polled fallback) |
| 5 | chip version read from `R_AX_SYS_CFG1` (`cv=1` B-cut or `cv=2` C-cut); multi-FW container and 10 trailing elements parsed |
| 6 | `r89_pwr_on` (MAC power-on sequence) |
| 7 | `r89_dmac_pre_init` (DLE DLFW mode) + `r89_pci_mac_pre_init` (BD base addresses, CH12 enabled) |
| 8 | WCPU firmware download over CH12, wait for `FWDL_WCPU_FWDL_RDY` |
| 9 | BB/RF enable, `r89_sys_init`, `r89_dmac_init` (DLE SCC + HFC + STA scheduler), `r89_cmac_init` (Band 0 CMAC + RX/TX filters), `r89_pci_mac_post_init` |
| 10 | eFuse logical decode (`MAC` at `0x400`, `rfe_type`, `xtal_k`), crystal trim applied |
| 11 | streaming PHY init (`BB_REG`, `RADIO_A`, `RADIO_B`, `RF_NCTL`), WiFi-only BT coex grant, RCK, TX power control |
| 12 | channel 1 (20 MHz), Port 0 VIF init (`ROLE_MAINTAIN` + `ADDR_CAM` + `DEFAULT_CMAC_TBL`), PPDU status enabled |
| 64 | PCIe interrupts enabled, **READY** |

## 4. First hardware test checklist

When testing on a real RTL8852AE card for the first time, capture `copy \DEV\WRND32$ con > r8852.txt` after
`STARTUP.CMD` copies `RTL8852AE.FW` (and again after a scan or join attempt):

1. **Firmware memory & parse (`step=05`)**: `RTL8852AE.FW` is ~1.96 MB (`~30` flat 64 KB blocks in `g_fwblob`). Verify
   `FW ver=00.0D.24 ok=1 elm=0A` (v0.13.36, 10 elements). If `WRITE` shows `err=1 rc=2`, `g_fwblob` ran out of
   high/low memory during `copy /b`. Check `cv=` (`1` or `2`).
2. **Power-on / DMAC pre-init / FWDL (`step=06..08`)**:
   * Stops at `step=06`: check `r89 pwr_on` value on COM1 (`R_AX_IC_PWR_STATE`).
   * Stops at `step=07`: DLE DLFW init or PCIe ring setup failed (`R_AX_WDE_INI_STATUS` / `R_AX_PCIE_INIT_CFG1`).
   * Stops at `step=08`: check `REGS FWCTL=` (`R_AX_WCPU_FW_CTRL`; bits `6:4` are FWDL status: `6` = WCPU ready).
3. **DMAC / CMAC init (`step=09`)**: Check `REGS DMAC=` and `CMAC=`.
4. **eFuse (`step=10`)**: Check `R89 ... rfe= xtal= ef=1` and `HWMAC=` matches the card's printed/BIOS MAC address.
5. **VIF H2C (`step=12`)**: `FW ... h2c=` should be non-zero after step 12.
6. **Scan & RX/TX rings**:
   * After a scan, check `IDX RXQ=`, `RPQ=`, `ACH0=`, `CH8=` (low 12 bits = host index, bits 27:16 = hardware index).
   * `RX ok=` counts received 802.11 frames, `ppdu=` counts PPDU RSSI packets, `c2h=` counts firmware C2H reports.
   * `TX ok=` counts transmitted frames and `rpq=` counts hardware TX-release completions returned on `RPQ`.
   * If `TX ok=` grows but `rpq=` stays `0`, the hardware is not completing TX packets on `CH8`/`ACH0`.
7. **Live register probes** (output on COM1):
   * `echo r4 00000188 > \DEV\WRND32$` — read `R_AX_WCPU_FW_CTRL`
   * `echo rf 0 18 > \DEV\WRND32$` — read RF path A channel register `0x18`
   * `echo rf 1 18 > \DEV\WRND32$` — read RF path B channel register `0x18`

Please send the complete `r8852.txt` (plus COM1 log if available) from the first run so any bring-up discrepancy can
be pinpointed immediately.
