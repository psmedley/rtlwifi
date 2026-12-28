@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Build unified MAC32 (pure 32-bit) RTLWIFI32.OS2 (RTL8191SE/8192SE + RTL8723AE + RTL8821AE + RTL8821CE + RTL8822CE + RTL8852AE)
rem on OS/2 / ArcaOS with Open Watcom 2.0 (wcc386, wasm, wlink).
rem usage: build    (run in src\; objects go to obj\, the driver to RTLWIFI32.OS2)
if "%WATCOM%"=="" set WATCOM=C:\WATCOM
set PATH=%WATCOM%\binp;%PATH%
set beginlibpath=%WATCOM%\binp\dll
set INCLUDE=
if not exist obj mkdir obj
for %%f in (m32hdr rtprim end16) do wasm -5p -bt=os2 -zq -i=os2 -fo=obj\%%f.obj os2\%%f.asm
for %%f in (m32 pci mem genmac dbg) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -fo=obj\%%f.obj os2\%%f.c
for %%f in (sta) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -fo=obj\%%f.obj wlan\%%f.c
for %%f in (rtl_mux) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -fo=obj\%%f.obj %%f.c
for %%f in (rtw_io rtw_hal rtw_phy rtw_trx rtw_sta rtw_tbl) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -i=rtw -fo=obj\%%f.obj rtw\%%f.c
for %%f in (r88_io r88_hal r88_phy r88_trx r88_sta r88_tbl r8822c_phy r8822c_tbl) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -i=rtw88 -fo=obj\%%f.obj rtw88\%%f.c
for %%f in (r8723_io r8723_hal r8723_phy r8723_trx r8723_sta r8723_tbl) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -i=r8723 -fo=obj\%%f.obj r8723\%%f.c
for %%f in (r8192s_io r8192s_hal r8192s_phy r8192s_trx r8192s_sta r8192s_tbl) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -i=r8192s -fo=obj\%%f.obj r8192s\%%f.c
for %%f in (r89_io r89_fw r89_trx r89_phy r89_hal r89_sta) do wcc386 -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=wlan -i=%WATCOM%\h -i=rtw89 -fo=obj\%%f.obj rtw89\%%f.c
wlink @rtlwifi32.lnk
