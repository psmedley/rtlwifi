# MAC32 build (branch `mac32` of rtlwifi)

This branch builds `RTLWIFI32.OS2` as a pure 32-bit driver on the **MAC32** interface (draft 0.6, interface 1.2, of the OS2TCPIP project;
the interface header `src/os2/mac32.h` and the template header are under 0BSD, copy in `docs/mac32/`).

**Status: builds and links with Open Watcom 2.0; not run on OS/2 hardware or against a MAC32 stack.** The host-side tests
(`tests/`) pass. Treat it as a first draft to be debugged on a real system.

## Layout

| File | Role |
|---|---|
| `src/os2/m32hdr.asm` | the only 16-bit code: device header `WRND32$`, strategy entry, ring-3 INIT that registers `mac32_card` with `\DEV\MAC32$`, 16:32 thunk. Ported from the template to wasm (the template needs JWasm). |
| `src/os2/m32.c` | `mac32_card`, `mac32_init`, `mac32_strategy`, the ops (`open`, `close`, `transmit`, `poll`), receive/link helpers (`os_*`), PROTOCOL.INI via `ini_get` |
| `src/os2/pci.c` | `svc->pci_find/pci_read/pci_write`, `mmio_map`, `irq_attach` (handler only masks the chip and arms the defer), `defer_add/defer` |
| `src/os2/mem.c` | `svc->dma_alloc/dma_free` pool; KEE only for the firmware blob |
| `src/os2/rtprim.asm` | spin locks, interrupt flags, COM1 trace, port I/O helpers |

The GenMAC device `WRND32$` (firmware copy, wpa_supplicant, WLAN Monitor, status text) still works: its requests
arrive through `mac32_strategy`.

## Behaviour

* `transmit` copies the frame (the station edits it), calls `sta_tx`; room-full answers `MAC32_BUSY` and `tx_ready` is
  called later; not associated/keyed answers `MAC32_NOLINK`.
* The stack is only called at task time (defer, `poll`, an op or a GenMAC request).
* `link(up)` means associated and keyed; the speed is nominal (433 / 150 / 72 / 54 Mbit/s).
* `media` is `MAC32_MEDIA_WIFI`; OS2TCPIP 1.0.0.15/.16 refuse it (use 1.0.0.17), and it may be filled in as late as `open`.
* The MAC address: `NETADDRESS` if set, else a placeholder until the eFuse is read; it can change only before `open`.

## Firmware (interface 1.2, OS2TCPIP 1.0.0.18; the test PROTMAN.OS2 of the firmware-test zip for 1.0.0.17)

The driver names its file in `fw_name` (INIT, ring 0: `pci_find` decides AE or CE), the template reads it at ring 3 and
hands it to PROTMAN, and `mac32_init` takes it with `file_get` into the same blob the old `copy /b` filled, then starts
the adapter (so the MAC address is known before the stack binds) and gives the file back.

The back end names its files (`hw_boot_fw_files`; the same names the 16-bit build read at boot). Put them in a folder
`RTLWIFI32` beside `RTLWIFI32.OS2`:

    C:\IBMCOM\MACS\RTLWIFI32.OS2
    C:\IBMCOM\MACS\RTLWIFI32\RTL8821AE.FW (or RTL8821AU.FW), RTL8821CE.FW, RTL8822CE.FW, RTL8723A.FW + RTL8723B.FW,
                              RTL8852AE.FW, the RTL8192SE file ...

Mode 0: one file. Mode 1: the second only if the first did not come (`fw_name` asks `file_get` before naming it).
Mode 2: both, into the two blobs (RTL8723).

With a PROTMAN that has no `file_get` (1.0.0.17 final or older) the old way still works: `copy /b ... \DEV\WRND32$`.

## Not available yet (feedback for the spec)

Resource Manager registration.

MSI: `irq_hook` first tries `irq_attach_msi` (interface 1.1, `MAC32_HAS`-checked), and on `-1` or an older PROTMAN falls back to `irq_attach` on the PCI line. PROTOCOL.INI `MSI = 0` forces the line. The status text shows `MSI=<on>/<rc>`. Not run on hardware (the first 7265 report says the vector delivers; a second attach after `irq_detach` is untried).

## Build

`make -C src` (Open Watcom 2.0, `WATCOM` set); `-i=$(WATCOM)/h` is needed for `stdint.h`.

## Chips

All back ends of rtlwifi (RTL8191SE/8192SE, RTL8723AE, RTL8821AE/CE, RTL8822CE, RTL8852AE) go through the same MAC32 layer;
only the RTL8821AE and RTL8821CE paths were ever run on hardware, and none of them on MAC32.
The `/F1../F3`, `/NOFW`, `/W` and `/S` switches of the 16-bit build are gone: the firmware comes from PROTMAN or from the
`\DEV\WRND32$` copy, and hw_up runs at the end of `mac32_init` when a file came.
