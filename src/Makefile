# SPDX-License-Identifier: GPL-2.0-only
# Unified mixed 16/32-bit LX PHYSDEVICE build with Open Watcom 2.0 (wcc386, wasm, wlink).
# Cross build on Linux (binl64 on PATH, WATCOM set):  make
# Native build on OS/2 / ArcaOS:  build.cmd
#
# One driver binary comes out of this tree:
#   RTLWIFI32.OS2   Unified Realtek PCIe WiFi driver:
#                 RTL8821AE (PCI 10EC:8821,       back end rtw/)
#                 RTL8821CE (PCI 10EC:C821/B821,  back end rtw88/)
#                 RTL8822CE (PCI 10EC:C822/C82F,  back end rtw88/)
#                 RTL8723AE (PCI 10EC:8723,           back end r8723/)
#                 RTL8191SE / RTL8192SE (PCI 10EC:8171..8174/8192, back end r8192s/)
#                 RTL8852AE (PCI 10EC:8852/A85A,      back end rtw89/)
#                 dispatched at run time through rtl_mux.c.
CFLAGS = -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=$(WATCOM)/h
AFLAGS = -5p -bt=os2 -zq -i=os2

ASM    = m32hdr rtprim end16
OS2C   = m32 pci mem genmac dbg
WLANC  = sta
MUXC   = rtl_mux
RTWC   = rtw_io rtw_hal rtw_phy rtw_trx rtw_sta rtw_tbl
R88C   = r88_io r88_hal r88_phy r88_trx r88_sta r88_tbl r8822c_phy r8822c_tbl
R8723C = r8723_io r8723_hal r8723_phy r8723_trx r8723_sta r8723_tbl
R8192SC = r8192s_io r8192s_hal r8192s_phy r8192s_trx r8192s_sta r8192s_tbl
R89C   = r89_io r89_fw r89_trx r89_phy r89_hal r89_sta
HDRS   = os2/kee.h os2/drv.h os2/os2dd.h os2/mac32.h wlan/hw.h wlan/wlan.h

OBJS   = $(addprefix obj/,$(addsuffix .obj,$(ASM) $(OS2C) $(WLANC) $(MUXC) $(RTWC) $(R88C) $(R8723C) $(R8192SC) $(R89C)))

all: RTLWIFI32.OS2

RTLWIFI32.OS2: obj $(OBJS) rtlwifi32.lnk
	wlink @rtlwifi32.lnk

obj:
	mkdir -p obj

obj/%.obj: os2/%.asm os2/segments.inc
	wasm $(AFLAGS) -fo=$@ $<

obj/%.obj: os2/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: wlan/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: %.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: rtw/%.c $(HDRS) rtw/rtw.h
	wcc386 $(CFLAGS) -i=rtw -fo=$@ $<

obj/%.obj: rtw88/%.c $(HDRS) rtw88/r88.h
	wcc386 $(CFLAGS) -i=rtw88 -fo=$@ $<

obj/%.obj: r8723/%.c $(HDRS) r8723/r8723.h
	wcc386 $(CFLAGS) -i=r8723 -fo=$@ $<

obj/%.obj: r8192s/%.c $(HDRS) r8192s/r8192s.h
	wcc386 $(CFLAGS) -i=r8192s -fo=$@ $<

obj/%.obj: rtw89/%.c $(HDRS) rtw89/r89.h
	wcc386 $(CFLAGS) -i=rtw89 -fo=$@ $<

clean:
	rm -rf obj RTLWIFI32.OS2 RTLWIFI32.map RTL8821.OS2 RTL8821.map

.PHONY: all clean
