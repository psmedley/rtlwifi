# Building

Open Watcom C 2.0 (`wcc386`, `wasm`, `wlink`). Nothing from the IBM DDK and no NASM required.

## Linux (cross build)

```sh
source /usr/bin/watcom/owsetenv.sh    # or set WATCOM and PATH=$WATCOM/binl64:$WATCOM/binl:$PATH
export INCLUDE=
make -C src
```

The output is a single unified mixed 16/32-bit LX `PHYSDEVICE` driver: `src/RTLWIFI32.OS2` (with its link map `src/RTLWIFI32.map`), containing all five Realtek PCIe chipsets across four back ends: RTL8723AE (`src/r8723/`), RTL8821AE (`src/rtw/`), RTL8821CE & RTL8822CE (`src/rtw88/`), and RTL8852AE (`src/rtw89/`). Objects go to `src/obj/`. `make -C src clean` removes `obj/` and the outputs.

## OS/2 / ArcaOS

Open Watcom `binp` on the `PATH`, `WATCOM` set, `INCLUDE` empty; in `src` run `build.cmd`.

## Flags and rules

* C (`wcc386`): `-bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32`
* ASM (`wasm`): `-5p -bt=os2 -zq -i=os2`
* Link (`wlink @rtlwifi32.lnk`): `system os2v2 physdevice`, `option ... int,tog,dosseg,eliminate,nodefaultlibs,alignment=16`.
* **4-object LX layout** (modeled on `uniaud32`, MultiMac, and `psmedley/iwlwifi` `exp/mixed-16-32`):
  * Object 1 (`DATA16`, 16-bit shared): `RTWHLP$` -> `WRND32$` device headers at offset 0, NDIS 2.0.1 tables, INIT buffers (~3.3 KB).
  * Object 2 (`CODE16`, 16-bit): strategy/INIT/IRQ/context-hook/NDIS 16-bit stubs and `DevHlp` trampoline (~1.3 KB).
  * Object 3 (`CGROUP`, 32-bit flat `CODE32`): permanently locked with `KernVMLock` during INIT (~127 KB for all five chipsets).
  * Object 4 (`DGROUP`, 32-bit flat `DATA`/`CONST`/`BSS`): permanently locked with `KernVMLock` during INIT (~145 KB including the 8723AE / 8821AE / 8821CE / 8822CE register tables, 16 KB status buffer, and 9 KB ioctl bounce buffer; RTL8852AE streams its PHY/RF tables out of `RTL8852AE.FW` instead of embedding them in `DGROUP`).
* `startup16.obj` MUST be linked first (`RTWHLP$` header at `DATA16:0000`), `end16.obj` MUST be linked last (resident-end and `KernVMLock` end markers).
* No C runtime (`-zl`, `nodefaultlibs`). All KEE32 ordinals and Ring-3 INIT `DOSCALLS` ordinals are imported directly in `src/rtlwifi32.lnk`.
* In 32-bit flat mode `FAR` expands to empty; 16:16 selector:offset pointers inside OS/2 request packets and NDIS wire structures are typed explicitly as `FARPTR16` (`ULONG`).

## Generated tables

RTL8723AE: `src/r8723/r8723_tbl.c` is written by `tools/gen_tbl8723.py` from Linux rtlwifi's `rtl8723ae/table.c`:

```sh
python3 tools/gen_tbl8723.py <linux>/drivers/net/wireless/realtek/rtlwifi/rtl8723ae/table.c src/r8723/r8723_tbl.c
```

RTL8821CE: `src/rtw88/r88_tbl.c` is written by `tools/gen_tbl88.py` from Linux rtw88's `rtw8821c_table.c`:

```sh
python3 tools/gen_tbl88.py <linux>/drivers/net/wireless/realtek/rtw88/rtw8821c_table.c src/rtw88/r88_tbl.c
```

RTL8822CE: `src/rtw88/r8822c_tbl.c` is written by `tools/gen_tbl8822c.py` from Linux rtw88's `rtw8822c_table.c`:

```sh
python3 tools/gen_tbl8822c.py <linux>/drivers/net/wireless/realtek/rtw88/rtw8822c_table.c src/rtw88/r8822c_tbl.c
```

RTL8821AE: `src/rtw/rtw_tbl.c` is written by `tools/gen_tbl.py` from the Realtek vendor tables (`hal/phydm/rtl8821a/halhwimg8821a_mac.c`, `_bb.c`, `_rf.c` of morrownr/8821au-20210708), evaluated for a PCIe interface:

```sh
python3 tools/gen_tbl.py <8821au-20210708>/hal/phydm/rtl8821a src/rtw/rtw_tbl.c pcie
```

RTL8852AE: no generated C table file is needed; `src/rtw89/r89_fw.c` parses the trailing `RTW89_FW_ELEMENT_*` blocks (`BB_REG`, `RADIO_A`, `RADIO_B`, `RF_NCTL`) directly out of `bin/firmware/RTL8852AE.FW` in `g_fwblob` at init time.

## Host tests

* `sh tests/llc/run.sh` (gcc): Ethernet <-> 802.11 LLC conversion in `src/wlan/sta.c`.
* `sh tests/ba_reorder/run.sh` (gcc): Block Ack reorder buffer in `src/wlan/sta.c`.
* `sh tests/r89_fw/run.sh` (gcc): `src/rtw89/r89_fw.c` multi-FW container and trailing element parser against the real `bin/firmware/RTL8852AE.FW`.
