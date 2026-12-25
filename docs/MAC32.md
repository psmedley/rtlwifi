# MAC32 build (branch `mac32`)

This branch builds `RTL8821.OS2` as a pure 32-bit driver on the **MAC32** interface (draft 0.4 of the OS2TCPIP project;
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
* The MAC address: `NETADDRESS` if set, else a placeholder until the eFuse is read; it can change only before `open`.

## Not available in MAC32 1.0 (feedback for the spec)

MSI, Resource Manager registration and a file service for the firmware (still `copy /b fw \DEV\WRND32$`).

## Build

`make -C src` (Open Watcom 2.0, `WATCOM` set); `-i=$(WATCOM)/h` is needed for `stdint.h`.
