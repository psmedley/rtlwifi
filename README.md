# RTLWIFI - Realtek PCIe WiFi for OS/2 and ArcaOS

One native mixed 16/32-bit OS/2 physical device driver (`RTLWIFI.OS2`) supporting four Realtek PCI Express WiFi chipsets (mini PCIe and M.2 cards):

| Adapter | PCI id | Band / PHY | Firmware | Back end | Status |
|---|---|---|---|---|---|
| Realtek **RTL8723AE** | `10EC:8723` | 2.4 GHz 802.11b/g/n (1x1) | `RTL8723A.FW` (A-cut) or `RTL8723B.FW` (B-cut) | `src/r8723/` | Untested |
| Realtek **RTL8821AE** | `10EC:8821` | 2.4 / 5 GHz 802.11ac (1x1) | `RTL8821AE.FW` | `src/rtw/` | Untested |
| Realtek **RTL8821CE** | `10EC:C821`, `10EC:B821` | 2.4 / 5 GHz 802.11ac (1x1) | `RTL8821CE.FW` | `src/rtw88/` | Hardware tested |
| Realtek **RTL8852AE** | `10EC:8852`, `10EC:A85A` | 2.4 / 5 GHz 802.11ax (2x2) | `RTL8852AE.FW` | `src/rtw89/` | Untested |

> **Hardware testing status:** Only the **RTL8821CE** has been tested on real hardware so far. **RTL8723AE**, **RTL8821AE**, and **RTL8852AE** are implemented and compile cleanly, but are **untested on hardware**. If you test one of the untested cards, please capture `copy \DEV\WRND32$ con > rtlwifi.txt` (and COM1 output if available) using the bring-up checklists in [docs/RTL8723AE.md](docs/RTL8723AE.md), [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#7-what-to-look-at-first-open-questions-for-the-first-hardware-runs), or [docs/RTL8852AE.md](docs/RTL8852AE.md).

At boot the driver detects which card is installed by PCI device ID and dispatches all hardware operations to the matching back end at run time (`src/rtl_mux.c`).

Built as a mixed 16/32-bit LX `PHYSDEVICE` driver (following the `exp/mixed-16-32` architecture of [psmedley/iwlwifi](https://github.com/psmedley/iwlwifi)), all 16-bit OS/2 and NDIS 2.0.1 entry points live in a small `DATA16`/`CODE16` shim while all OS/2 plumbing, `wlan/sta.c`, and all four chipset back ends run as flat 32-bit Ring-0 code (`CODE32`/`DGROUP`, locked with `KernVMLock`) with no 64 KB segment limit. It shows the adapter to the system in two ways:

* a **GenMAC-compatible device** (`\DEV\WRND32$`), so the ArcaOS **Wireless LAN Monitor** and `wpa_supplicant` manage it,
* an **NDIS 2.0.1 MAC** (`RTLWIFI_NIF`), so the OS/2 TCP/IP stack binds to it as `lanN`.

## Where each part comes from

| Part | Comes from |
|---|---|
| Mixed 16/32-bit OS/2 plumbing (`src/os2/`): LX `PHYSDEVICE` headers (`RTWHLP$` -> `WRND32$`), SMP-safe 16/32-bit thunks, KEE memory/locks, PCI configuration, flat BAR2 MMIO (8/16/32-bit, sized per back end), interrupt and serialized 16-bit context hook, NDIS MAC, GenMAC OIDs, status and debug channel | the **iwlwifi** OS/2 driver ([psmedley/iwlwifi](https://github.com/psmedley/iwlwifi), `exp/mixed-16-32` branch), itself modeled on `uniaud32` / MultiMac and derived from the QCA6174 and RTL88EU drivers |
| The chip-independent station (`src/wlan/`): scan table, authentication / association, WPA2 keys from the supplicant, EAPOL queue, Ethernet <-> 802.11, Block Ack reorder buffer (4 sessions), 5 GHz band preference | the same iwlwifi driver plus Realtek additions (`BAND`, 4 BA sessions, `EV` log, `hw_cmd`) |
| Runtime chipset dispatcher (`src/rtl_mux.c`) | unifies `rtw/`, `rtw88/`, `r8723/`, and `rtw89/` behind `wlan/hw.h` (`hw_ops_t`) |
| RTL8723AE back end (`src/r8723/`): A/B-cut detection, power sequences, LLT, 8051 firmware download, MAC/BB/AGC/RF tables, 2.4 GHz channel/IQK/LCK, eFuse, single-antenna coexistence path, OWN-bit DMA rings, CAM keys | Linux **rtlwifi** (`rtl8723ae/*`, `rtl8723com/*`, `pci.c`, `efuse.c`, `cam.c`); station steps and rate ladder as in `src/rtw/` |
| RTL8821AE back end (`src/rtw/`): power-on, LLT, firmware download, MAC / BB / AGC / RF tables, band and channel, 5 GHz transmit power, eFuse, firmware IQ calibration, receiver gain, CAM keys, TX descriptor, RX status, rate ladder | the **RTL8821AU** USB driver of OS2World's [DRV-NET-RTLUSBWifi](https://github.com/OS2World/DRV-NET-RTLUSBWifi) ([`rtl8821au/`](https://github.com/OS2World/DRV-NET-RTLUSBWifi/tree/main/rtl8821au)) + PCIe DMA/power from Linux **rtlwifi** `rtl8821ae` |
| RTL8821CE back end (`src/rtw88/`): power sequences, firmware download through the reserved page and the DDMA engine, FIFO / LLT / H2C queue set-up, MAC init, register tables, channel switch (20/40/80 MHz), eFuse, WiFi-only Bluetooth coexistence, buffer-descriptor rings, keys, port registers | Linux **rtw88** (`main.c`, `mac.c`, `pci.c`, `fw.c`, `phy.c`, `efuse.c`, `tx.c`, `sec.c`, `coex.c`, `rtw8821c.c`, `rtw8821c_table.c`); the station steps and the rate ladder as in the 8821AE back end |
| RTL8852AE back end (`src/rtw89/`): multi-FW container & trailing element parser (streaming BB/Radio/NCTL tables directly from `RTL8852AE.FW`), WCPU download over CH12, DLE/HFC/DMAC/CMAC init, WiFi-only BT coex, dual-band 20/40/80 MHz channel switch, RCK, eFuse, Port 0 VIF + H2C CAM/CMAC tables, hardware CCMP, PPDU RSSI | Linux **rtw89** (`mac.c`, `mac80211.c`, `pci.c`, `fw.c`, `phy.c`, `efuse.c`, `cam.c`, `coex.c`, `core.c`, `rtw8852a.c`, `rtw8852a_rfk.c`) |

## What it does

* Scan of 2.4 GHz (1-13) and, on dual-band cards (RTL8821AE / RTL8821CE / RTL8852AE), 5 GHz (36-64, 100-140 passive, 149-165), shown in the Wireless LAN Monitor.
* Join an open or WPA2-PSK (CCMP) network: open authentication, association (HT, plus 40 MHz and 80 MHz VHT channels on RTL8821CE and RTL8852AE; RTL8723AE and RTL8821AE stay at 20 MHz; WMM), the 4-way and group handshakes through `wpa_supplicant`, keys in hardware CAM (hardware CCMP).
* IP over WiFi through the normal TCP/IP stack: configure `lanN` for DHCP or a static address as for any adapter (unlike the USB drivers, there is no DHCP client inside this driver).
* Receive aggregation (A-MPDU): the chip answers with block acks, `wlan/sta.c` puts frames back in order (up to 4 concurrent sessions).
* Transmit rates from signal strength (OFDM up to 36 Mbit/s, CCK at the edge of 2.4 GHz), handshake / ARP / DHCP frames at 1 Mbit/s (6 Mbit/s on 5 GHz); receiver gain follows the signal.
* Beacon loss (10 s) is reported to the station, which leaves; the supplicant or the monitor rejoins.
* Interrupts: MSI when the ACPI PSD driver offers it (shows on its own IRQ in the hardware manager), otherwise the legacy line; the driver registers with the Resource Manager. `MSI = 0` / `RM = 0` in `PROTOCOL.INI` turn these off.
* Coexistence: RTL8821CE and RTL8852AE grant the radio to WiFi ("WiFi only"); RTL8723AE selects the main antenna by default (`ant 0` / `ant 1` switches paths for single-antenna laptops).

Band: a 5 GHz access point of the wanted SSID is preferred when its signal is good (-65 dBm or better), with a fall back to 2.4 GHz if joining it fails; `BAND = 5` or `BAND = 2.4` in `[RTLWIFI_NIF]` in `PROTOCOL.INI` restricts the choice (see `install/PROTOCOL.INI.example`).

Measured: 5.2 MB/s download on 5 GHz (VHT80) on an RTL8821CE, equal to Windows on the same laptop; about 2.6-2.8 MB/s on 20 MHz 2.4 GHz.

Not done: 40 / 80 MHz on RTL8723AE and RTL8821AE, transmit at HT / VHT / HE rates and transmit aggregation, HE (802.11ax) association IEs on RTL8852AE (it associates as 802.11ac/n), power save, Bluetooth (these chips are WiFi + Bluetooth combos; the Bluetooth half is not used), WEP / TKIP / WPA3, the RTL8812AE / RTL8822 / RTL8852BE / RTL8852CE families.

## Install

1. Copy `bin\RTLWIFI.OS2`, `install\RTLWIFI.NIF`, and the firmware file(s) for your card(s) to `C:\IBMCOM\MACS`:
   * RTL8723AE: `bin\RTL8723A.FW` and `bin\RTL8723B.FW`
   * RTL8821AE: `bin\RTL8821AE.FW`
   * RTL8821CE: `bin\RTL8821CE.FW`
   * RTL8852AE: `bin\RTL8852AE.FW`
2. `CONFIG.SYS`: `DEVICE=C:\IBMCOM\MACS\RTLWIFI.OS2 /V`. Only one `WRND32$` driver can be loaded: remove or `REM` GenMAC, the RTL USB drivers, the older `RTL8821.OS2` / `RTL8821AE.OS2` / `RTL8821CE.OS2`, the iwlwifi or the QCA6174 driver line.
3. `PROTOCOL.INI`: bind `RTLWIFI_NIF` as in `install\PROTOCOL.INI.example` (MPTS can do it too, with `RTLWIFI.NIF`).
4. `STARTUP.CMD`: add the `copy /b` line(s) from `install\STARTUP.CMD.example` (once per boot). You can copy just the `.FW` for your card or keep all `if exist ... copy /b` lines — the driver recognises which chipset (and, for RTL8723AE, which silicon cut) is present and cleanly ignores firmware for other chipsets.
5. Reboot. `copy \DEV\WRND32$ con` shows the state; `STATE=0064 READY` means the chip is up. The `MAC=` line says which address is on the air: the adapter's own (`(adapter)`), the one from `PROTOCOL.INI` (`NETADDRESS`), or - when TCP/IP bound before the firmware was copied in - a placeholder the driver made up at boot (`02:...`, the same at every boot; it works, but it is not the card's own). To use the card's own address, run `RTWMAC.CMD` once (it writes `NETADDRESS` into `PROTOCOL.INI`) and reboot, or make the firmware `copy` run before NETBIND.
6. Use the Wireless LAN Monitor, or for a first test of an open network: `echo join MyNetwork > \DEV\WRND32$`.

**Where to run the firmware copy.** It must run before anything uses the adapter: before the interface is configured (`lanN` up, DHCP), the Wireless LAN Monitor or `wpa_supplicant`. `STARTUP.CMD` does that, and so does a script that runs before TCP/IP starts (e.g. `B4TCP.CMD`). The copy is safe to run again: if the adapter is already running, the driver ignores it and keeps what it has (`[firmware copy ignored]` on COM1); if an earlier start failed, a new copy retries it. It takes about a second (a couple of seconds for the ~1.9 MB `RTL8852AE.FW`). With `NETADDRESS` set by `RTWMAC.CMD`, the order against NETBIND no longer matters.

Firmware, all Realtek's from linux-firmware (the files Linux loads for these chips), redistributed under `bin\LICENCE.rtlwifi_firmware.txt`:

* `RTL8723A.FW` = `rtlwifi/rtl8723fw.bin` (A-cut, signature `0x2301`).
* `RTL8723B.FW` = `rtlwifi/rtl8723fw_B.bin` (B-cut, signature `0x2302`).
* `RTL8821AE.FW` = `rtlwifi/rtl8821aefw_29.bin`. The RTL8821AU driver's `RTL8821AU.FW` (Realtek's version 42 "nic" image) is accepted as well; with it the firmware IQ calibration runs after 5 GHz joins.
* `RTL8821CE.FW` = `rtw88/rtw8821c_fw.bin` (version 24.11).
* `RTL8852AE.FW` = `rtw89/rtw8852a_fw-1.bin` (multi-FW container v0.13.36.2 with embedded BB/Radio/NCTL tables).

## If nothing happens at boot

The driver prints its findings at boot without `/V` (silence them with `/Q`):

```
RTLWIFI: found 10EC:8852 bus 03 dev 00 fn 0 IRQ 0B registers at F7D00000
RTLWIFI: ready; copy the firmware file to \DEV\WRND32$ (STARTUP.CMD).
```

* **No `RTLWIFI:` line at all**: the driver was not loaded or did not get as far as printing. Check the `DEVICE=` line (full path) and that it comes after `PROTMAN.OS2` and the other NDIS lines. `/B` makes the driver beep the number of the step it reached (n short beeps, a pause, again) - the last group counted is where it stopped; `/S1` ... `/S9` end the start-up after that step (to find a step that hangs the boot).
* **"no supported Realtek adapter found"**: OS/2 does not see a supported card (`pci.exe` / Hardware Manager will confirm the PCI ID).
* **Loaded, but `STATE=0000 DOWN` and `FWFILE ... missing` after the STARTUP.CMD copy**: the firmware was not accepted. The `WRITE` line of `copy \DEV\WRND32$ con` says why: `head=` is the first four bytes of what was written (`0123` = 8723A A-cut, `0223` = 8723A B-cut, `0121` = 8821AE, `2188` = 8821CE, `FF..` = 8852AE multi-FW container), `kind=1` is matching firmware, `kind=2` is firmware for another chipset/cut (ignored), `kind=3` is text, `err=1 rc=2` means no memory for it. No `WRITE streams=0001` at all means the copy never reached the driver.
* **Joins, then drops**: the `EV` lines of the status text are a log of the link (time in ms, code, argument; the codes are in `src/wlan/wlan.h`): who asked to leave (the host, the AP with its reason code, or the driver's own beacon timeout) and what happened before. Send the whole status text taken right after a drop.
* **"NDIS MAC is not registered"**: `[RTLWIFI_NIF]` is missing in `PROTOCOL.INI` or `PROTMAN$` is loaded after the driver. The adapter still works as a GenMAC device, but TCP/IP cannot bind it.

## Reading the state

`copy \DEV\WRND32$ con` (or `> file`) prints `KEY=VALUE` lines. The general ones are those of the iwlwifi driver (`MIXED32`, `STATE`, `MAC`/`HWMAC`, `LINK`, `BAND`, `DATA`, `NDIS`, `BA`, `EV`, `NET=` per network, the last GenMAC requests). The active back end adds:

RTL8723AE (details in [docs/RTL8723AE.md](docs/RTL8723AE.md)):

| Line | Meaning |
|---|---|
| `R8723 step= warm= SYSCFG= cut= pwrfail= lltfail=` | bring-up step, warm boot flag, `REG_SYS_CFG`, silicon cut (`A` or `B`), failing power/LLT step |
| `FW ver= sub= tries= chksum= ready= MCUFWDL=` | 8051 firmware header, download tries, checksum report, `WINTINI_RDY`, `MCUFWDL` register |
| `EFUSE ok= used= regd= thermal= ant=` | eFuse decode status, logical bytes used, regulatory domain, thermal meter, selected antenna (`0` main / `1` aux) |
| `PHY ch= igi= iqk_ok= cckhp=` | 2.4 GHz channel, receiver gain, IQK status, CCK high-power flag |
| `REGS`, `TRX`, `RX`, `TX` | live registers, ring positions, interrupt status, receive and transmit counters |

RTL8821AE (details in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)):

| Line | Meaning |
|---|---|
| `RTW step= warm= SYSCFG= cut= pwrfail= lltfail=` | bring-up step, whether the chip was still on, `REG_SYS_CFG`, failing power-sequence or LLT entry |
| `FW ver= sub= tries= chksum= ready= MCUFWDL= H2CBUSY=` | firmware version, download attempts, checksum report, `WINTINI_RDY`, register, H2C busy count |
| `EFUSE ok= used= xtal= rfe= pa2g/lna2g/pa5g/lna5g= thermal=` | eFuse fields: crystal trim, RFE type, external amplifiers |
| `PHY ch= band= igi= txp5= ofdm= ht= grp= IQK ...` | channel, band, receiver gain, 5 GHz power indexes, IQ calibration counters |
| `CHK`, `REGS`, `TRX`, `RX`, `TX` | read-backs after bring-up, live registers, ring positions and counters |

RTL8821CE (details in [docs/RTL8821CE.md](docs/RTL8821CE.md)):

| Line | Meaning |
|---|---|
| `R88 step= warm= SYSCFG1= cut= pwrfail=` | bring-up step, whether the chip was still on, `REG_SYS_CFG1`, failing power-sequence entry |
| `FW ver= sub= h2cfmt= FWERR= MCUFW= FWDBG7= H2CBUSY= H2CSEQ=` | firmware header, download error code, `REG_MCUFW_CTRL` (`xxxxC078` = running), `REG_FW_DBG7` |
| `EFUSE ok= rfe= pkg1= btg= tables= xtal= board= bt= swing= thermal= ant=` | eFuse fields, table variant in use, antenna switch status |
| `PHY ch= width= band= igi= txp cck/ofdm/ht= IQK ...` | channel, width, receiver gain, transmit power indexes, IQK counters |
| `REGS`, `TRX`, `RX`, `RXRATE`, `TX` | live registers (ring indexes included), ring positions, RX rate histogram and bandwidth counts |

RTL8852AE (details in [docs/RTL8852AE.md](docs/RTL8852AE.md)):

| Line | Meaning |
|---|---|
| `R89 step= cv= rfe= xtal= ef=` | bring-up step, chip version (`1`=B-cut, `2`=C-cut), eFuse RFE type, crystal trim, eFuse decode ok |
| `FW ver= ok= elm= h2c=` | WCPU firmware version, download ok, trailing firmware element blocks found (10), H2C packets sent |
| `PHY ch= cen= bw= rssi=` | primary channel, central channel, bandwidth (`20`/`40`/`80`), last PPDU RSSI |
| `REGS FWCTL= DMAC= CMAC=` / `IDX RXQ= RPQ= ACH0= CH8=` | live WCPU/DMAC/CMAC registers and PCIe BD host/hardware ring indexes |
| `RX ok= ppdu= c2h= crc= irq= svc=` / `TX ok= err= rpq= keys= scans=` | receive/PPDU/C2H/IRQ counters and transmit/RPQ/key/scan counters |

All chipsets also report `LATUS`, `NDISIND`, and `DMAPOOL` (driver latency in microseconds, frames indicated to NDIS, DMA pool usage).

## Debug commands

`echo <command> > \DEV\WRND32$` (note the space before `>`). Values are hexadecimal; results go to COM1.

* General: `up` (retry a failed start), `scan`, `join <ssid>` (open network), `leave`, `ch <channel>` (not while joined; `ch 24` = channel 36), `rate <code>` / `rate ff` (fixed / automatic data rate), `ctl <code>`, `down`.
* RTL8723AE / RTL8821AE / RTL8821CE: `r <reg>` (32-bit read), `r1 <reg>`, `w1|w2|w4 <reg> <value>`, `rf <reg> [value]`, `iqk [mode]`, `dig <igi>` / `dig 0`.
* RTL8723AE only: `ant 0|1` (switch main/aux antenna), `lck`.
* RTL8821AE only: `txp 0|1` (5 GHz eFuse power), `bsw 0|1` (external antenna band switch), `lck`.
* RTL8852AE only: `r4 <reg>` (32-bit MMIO read), `w4 <reg> <value>`, `rf <path> <reg>` (`path` 0 or 1).

## Building

Linux (cross): Open Watcom 2.0 (`wcc386`, `wasm`, `wlink`, `binl64` on `PATH`, `WATCOM` set, `INCLUDE` empty), then `make -C src`. OS/2: `build.cmd` in `src`. No NASM or IBM DDK required. Flags and rules: [BUILD.md](BUILD.md). Register tables: `src/rtw/rtw_tbl.c` (`tools/gen_tbl.py ... pcie`), `src/rtw88/r88_tbl.c` (`tools/gen_tbl88.py`), `src/r8723/r8723_tbl.c` (`tools/gen_tbl8723.py`); RTL8852AE streams its tables directly out of `RTL8852AE.FW` at init time. Host tests: `sh tests/llc/run.sh`, `sh tests/ba_reorder/run.sh`, `sh tests/r89_fw/run.sh`.

## Layout

```
src/os2/       Mixed 16/32-bit OS/2 plumbing (from iwlwifi exp/mixed-16-32; BAR2 selection and 8/16/32-bit MMIO)
src/wlan/      Chip-independent station (wlan/sta.c) and hw.h (hw_ops_t back-end contract)
src/rtl_mux.c  Runtime PCI dispatcher selecting rtw/, rtw88/, r8723/, or rtw89/
src/r8723/     RTL8723AE back end (g_r8723_ops)
src/rtw/       RTL8821AE back end (g_rtw_ops)
src/rtw88/     RTL8821CE back end (g_r88_ops)
src/rtw89/     RTL8852AE back end (g_r89_ops)
install/       RTLWIFI.NIF, PROTOCOL.INI.example, STARTUP.CMD.example, RTWMAC.CMD
bin/           RTLWIFI.OS2, RTL8723A.FW, RTL8723B.FW, RTL8821AE.FW, RTL8821CE.FW, RTL8852AE.FW, firmware licence
docs/          ARCHITECTURE.md, RTL8723AE.md, RTL8821CE.md, RTL8852AE.md
tests/         Host tests (wlan/sta.c LLC + BA reorder, rtw89 firmware container parser)
tools/         gen_tbl.py (8821AE), gen_tbl88.py (8821CE), gen_tbl8723.py (8723AE)
```

Source comments that name `rtl8821au/src/...` mean the RTL8821AU driver in [OS2World/DRV-NET-RTLUSBWifi](https://github.com/OS2World/DRV-NET-RTLUSBWifi/tree/main/rtl8821au/src), where the RTL8821AE driver started.

## Licence

GPL-2.0-only (`COPYING`). The chip code derives from Realtek's Linux drivers: the vendor 8821au driver (GPL-2.0, through `rtl8821au/`), rtlwifi (GPL-2.0), rtw88 (GPL-2.0 OR BSD-3-Clause, used here under the GPL), and rtw89 (GPL-2.0 OR BSD-3-Clause, used here under the GPL); the OS/2 and station code is the iwlwifi driver's (GPL-2.0-only). The firmware files are Realtek's binaries, redistributable under their own licence. See [PROVENANCE.md](PROVENANCE.md).
