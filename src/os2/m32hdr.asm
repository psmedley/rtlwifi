; SPDX-License-Identifier: 0BSD
;
; m32hdr.asm - the 16-bit shell of the MAC32 build of RTL8821.OS2: the device header, the strategy
;              entry and the registration with \DEV\MAC32$ (Open Watcom WASM, LX PHYSDEVICE).
;
; This is the template mac32hdr.asm of the MAC32 draft 0.4 (OS2TCPIP project,
; SPDX-FileCopyrightText: 2026 Michael Greene <mikeos2@gmail.com>, 0BSD), ported from JWasm to
; Open Watcom WASM and to this tree's segment layout (segments.inc: DATA16 / CODE16 / CODE32).
; The logic is the template's:
;   - INIT (ring 3): keeps the DevHlp entry and the DEVICE= arguments, opens \DEV\MAC32$ and sends
;     the registration IOCtl (category 81h, function 70h) with the flat address of mac32_card.
;     Without MAC32$, or when it refuses: one line on the screen and a quiet failure (8115h).
;   - INITCOMPLETE (ring 0): m32_enter( 1, args ) = mac32_init( &mac32_card, args ) on a flat stack;
;     a result other than 0 calls mac32_card.svc->unregister.
;   - Every other request: m32_enter( 2, rp ) = mac32_strategy( &mac32_card, flat rp ). Until
;     mac32_init has returned 0 this file answers 810Ch itself.
; The only 16-bit code of the driver. The thunk is the repo's usual one: KernThunkStackTo32 /
; KernThunkStackTo16 around the C call; the high words of ESP and EBP are cleared first.
;
; The device is WRND32$ (the GenMAC device the Wireless LAN Monitor and wpa_supplicant open);
; the module name of the MAC32 card (PROTOCOL.INI) is RTL8821_NIF, set in m32.c.

        .586p

        include segments.inc

ATTR_DRV          equ 089C0h    ; char device, open/close, level 3, generic IOCtl
CAP_DRV           equ 00013h    ; IOCtl2, >16 MB buffers, InitComplete

STDON             equ 00100h
STERR             equ 08000h
ST_QUIETFAIL      equ 08115h    ; done, error, quiet init failure
ST_GENFAIL        equ 0810Ch

CMD_INIT          equ 00h
CMD_INITCOMPLETE  equ 1Fh

RP_CMD            equ 2
RP_STATUS         equ 3
RP_INIT_DEVHLP    equ 14
RP_INIT_CODEEND   equ 14
RP_INIT_DATAEND   equ 16
RP_INIT_ARGS      equ 18

MAC32_IOC_CAT     equ 81h
MAC32_IOC_REGISTER equ 70h

OPEN_EXISTS       equ 00001h
OPEN_MODE_RO      equ 00040h

THUNK_TO_32 macro
        push    eax
        push    ecx
        push    edx
        pushfd
        call    KernThunkStackTo32
        popfd
        pop     edx
        pop     ecx
        pop     eax
endm

THUNK_TO_16 macro
        push    eax
        push    ecx
        push    edx
        pushfd
        call    KernThunkStackTo16
        popfd
        pop     edx
        pop     ecx
        pop     eax
endm

DATA32 segment
        extrn   _mac32_card           : byte
DATA32 ends

DATA16 segment
        extrn   __OffFinalDS16        : byte
        extrn   DOS32FLATDS           : abs
DATA16 ends

CODE16 segment
        extrn   __OffFinalCS16        : byte
        extrn   DOSOPEN               : far
        extrn   DOSCLOSE              : far
        extrn   DOSWRITE              : far
        extrn   DOSDEVIOCTL           : far
CODE16 ends

; ===========================================================================================
; DATA16 (object 1): the device header MUST be at offset 0 (this file is linked first)
; ===========================================================================================
DATA16 segment

        public  devhdr
devhdr:
        dd      -1                      ; the only header
        dw      ATTR_DRV
        dw      offset CODE16:strategy_entry
        dw      0                       ; no IDC
        db      'WRND32$ '              ; the GenMAC device name
        db      8 dup (0)
        dw      CAP_DRV
        dw      0

rpsave          dd      0               ; INIT's packet: the DOS calls may change ES and BX
initok          dw      0               ; 1 once mac32_init returned 0
cardflat        dd      offset FLAT:_mac32_card   ; the IOCtl's parameter (flat)
hfile           dw      0
action          dw      0
nwritten        dw      0
dname           db      '\DEV\MAC32$', 0
m_name          db      'RTL8821: '
m_nomac         db      'no \DEV\MAC32$ (PROTMAN.OS2 of OS2TCPIP must load first): not installed', 13, 10
m_nomac_len     equ     $ - m_nomac
m_refused       db      'MAC32$ refused the registration, rc '
m_refused_len   equ     $ - m_refused
m_rc            db      '0000', 13, 10
argsbuf         db      128 dup (0)     ; the DEVICE= arguments

DATA16 ends

; ===========================================================================================
; CODE16 (object 2)
; ===========================================================================================
CODE16 segment
        assume  cs:CODE16, ds:DATA16

        align   2
strategy_entry proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp

        movzx   eax, byte ptr es:[bx + RP_CMD]
        cmp     eax, CMD_INIT
        je      @@st_init
        cmp     eax, CMD_INITCOMPLETE
        je      @@st_initc
        cmp     word ptr initok, 0      ; no card: the MAC is not asked
        je      @@st_gen
        mov     ax, es                  ; any other request: the 16:16 pointer; flat in C
        shl     eax, 16
        mov     ax, bx
        mov     edx, 2                  ; mac32_strategy
        call    far ptr FLAT:M32_ENTRY_
        mov     word ptr es:[bx + RP_STATUS], ax
        jmp     short @@st_out

@@st_gen:
        mov     word ptr es:[bx + RP_STATUS], ST_GENFAIL
        jmp     short @@st_out

@@st_initc:
        mov     eax, offset DATA16:argsbuf
        mov     dx, DATA16
        shl     edx, 16
        or      eax, edx                ; 16:16 pointer to the arguments; flat in C
        mov     edx, 1                  ; mac32_init
        call    far ptr FLAT:M32_ENTRY_
        or      eax, eax
        jnz     short @@st_ic1
        mov     word ptr initok, 1
@@st_ic1:
        mov     word ptr es:[bx + RP_STATUS], STDON
        jmp     short @@st_out

@@st_init:
        call    init

@@st_out:
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
strategy_entry endp

; INIT at ring 3 (ES:BX the packet): DevHlp, the arguments, the registration.
        align   2
init    proc near
        mov     word ptr rpsave, bx
        mov     word ptr rpsave+2, es
        push    es
        push    bx
        mov     si, es:[bx + RP_INIT_ARGS]      ; the DEVICE= line
        mov     ax, es:[bx + RP_INIT_ARGS + 2]
        mov     di, offset DATA16:argsbuf
        or      ax, ax
        jz      @@in_cpend
        mov     es, ax
@@in_skipn:                                     ; the file name
        mov     al, es:[si]
        or      al, al
        jz      @@in_cpend
        cmp     al, ' '
        je      short @@in_skips
        cmp     al, 9
        je      short @@in_skips
        inc     si
        jmp     short @@in_skipn
@@in_skips:                                     ; the blanks after it
        inc     si
        mov     al, es:[si]
        cmp     al, ' '
        je      short @@in_skips
        cmp     al, 9
        je      short @@in_skips
        mov     cx, 127
@@in_copy:
        mov     al, es:[si]
        or      al, al
        jz      short @@in_cpend
        cmp     al, 13
        je      short @@in_cpend
        cmp     al, 10
        je      short @@in_cpend
        mov     [di], al
        inc     si
        inc     di
        loop    @@in_copy
@@in_cpend:
        mov     byte ptr [di], 0
        pop     bx
        pop     es

        push    seg DATA16              ; DosOpen( name, &h, &action, 0, 0, 1, 40h, 0 )
        push    offset DATA16:dname
        push    seg DATA16
        push    offset DATA16:hfile
        push    seg DATA16
        push    offset DATA16:action
        push    dword ptr 0
        push    word ptr 0
        push    word ptr OPEN_EXISTS
        push    word ptr OPEN_MODE_RO
        push    dword ptr 0
        call    DOSOPEN
        or      ax, ax
        jz      short @@in_open
        mov     si, offset DATA16:m_nomac
        mov     cx, m_nomac_len
        jmp     @@in_fail

@@in_open:
        push    dword ptr 0             ; DosDevIOCtl( NULL, &cardflat, 70h, 81h, h )
        push    seg DATA16
        push    offset DATA16:cardflat
        push    word ptr MAC32_IOC_REGISTER
        push    word ptr MAC32_IOC_CAT
        push    word ptr hfile
        call    DOSDEVIOCTL
        push    ax
        push    word ptr hfile
        call    DOSCLOSE
        pop     ax
        or      ax, ax
        jz      short @@in_ok
        mov     di, offset DATA16:m_rc + 4      ; rc in hex
        mov     cx, 4
@@in_hex:
        dec     di
        mov     dl, al
        and     dl, 0Fh
        add     dl, '0'
        cmp     dl, '9'
        jbe     short @@in_hex1
        add     dl, 'A' - '9' - 1
@@in_hex1:
        mov     [di], dl
        shr     ax, 4
        loop    @@in_hex
        mov     si, offset DATA16:m_refused
        mov     cx, m_refused_len + 6           ; with m_rc after it
        jmp     short @@in_fail

@@in_ok:
        les     bx, dword ptr rpsave
        mov     word ptr es:[bx + RP_INIT_CODEEND], offset CODE16:__OffFinalCS16
        mov     word ptr es:[bx + RP_INIT_DATAEND], offset DATA16:__OffFinalDS16
        mov     word ptr es:[bx + RP_STATUS], STDON
        ret

@@in_fail:                                      ; SI, CX: the text after the name
        push    si
        push    cx
        push    word ptr 1              ; DosWrite( 1, name, 9, &n )
        push    seg DATA16
        push    offset DATA16:m_name
        push    word ptr 9
        push    seg DATA16
        push    offset DATA16:nwritten
        call    DOSWRITE
        pop     cx
        pop     si
        push    word ptr 1              ; DosWrite( 1, text, len, &n )
        push    seg DATA16
        push    si
        push    cx
        push    seg DATA16
        push    offset DATA16:nwritten
        call    DOSWRITE
        les     bx, dword ptr rpsave
        mov     word ptr es:[bx + RP_INIT_CODEEND], 0
        mov     word ptr es:[bx + RP_INIT_DATAEND], 0
        mov     word ptr es:[bx + RP_STATUS], ST_QUIETFAIL
        ret
init    endp

CODE16 ends

; ===========================================================================================
; CODE32 (object 3): 16 -> 32 thunk. EDX = function (1 init, 2 strategy), EAX = its 16:16 argument.
; ===========================================================================================
CODE32 segment
        assume  cs:FLAT, ds:FLAT, es:FLAT

        extrn   KernThunkStackTo16    : near
        extrn   KernThunkStackTo32    : near
        extrn   _m32_enter            : near

        align   4
        public  M32_ENTRY_
M32_ENTRY_ proc far
        movzx   esp, sp                 ; KernThunkStackTo32 adds the stack's base to ESP and EBP
        push    ds
        push    es
        push    fs
        push    gs
        push    ebx
        push    esi
        push    edi
        push    ebp
        movzx   ebp, bp
        mov     ebx, eax
        mov     esi, edx
        push    eax
        mov     eax, DOS32FLATDS
        mov     ds, ax
        mov     es, ax
        pop     eax
        THUNK_TO_32
        cld
        push    ebx                     ; the 16:16 argument
        push    esi                     ; the function
        call    _m32_enter
        add     esp, 8
        mov     ebx, eax
        THUNK_TO_16
        mov     eax, ebx
        pop     ebp
        pop     edi
        pop     esi
        pop     ebx
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
M32_ENTRY_ endp

CODE32 ends

        end
