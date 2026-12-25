; SPDX-License-Identifier: GPL-2.0-only
;
; rtprim.asm - 32-bit runtime primitives of the MAC32 build: memory fill / move, atomic
; operations, interrupt flag, the CPU spin locks, COM1 trace, port I/O, delays. Ring 0 flat
; code only; no 16-bit code and no thunk (taken unchanged from the former rt32.asm).

        .586p

        include segments.inc

; Start markers for KernVMLock (FIRSTCODE32 and FIRSTDATA32 sort first; end16.asm has the end markers)
FIRSTCODE32 segment
        public __OffBeginCS32
__OffBeginCS32  label byte
FIRSTCODE32 ends

FIRSTDATA32 segment
        public __OffBeginDS32
__OffBeginDS32  label byte
FIRSTDATA32 ends

CODE32 segment
        assume cs:FLAT, ds:FLAT, es:FLAT

; void __cdecl rt_setmem(void *p, UCHAR c, USHORT n)
        align 4
        public _rt_setmem
_rt_setmem proc near
        push    ebp
        mov     ebp, esp
        push    edi
        mov     edi, dword ptr [ebp + 8]
        mov     al, byte ptr [ebp + 12]
        movzx   ecx, word ptr [ebp + 16]
        cld
        rep     stosb
        pop     edi
        pop     ebp
        ret
_rt_setmem endp

; void __cdecl rt_movmem(void *dst, const void *src, USHORT n): overlap-safe
        align 4
        public _rt_movmem
_rt_movmem proc near
        push    ebp
        mov     ebp, esp
        push    esi
        push    edi
        mov     edi, dword ptr [ebp + 8]
        mov     esi, dword ptr [ebp + 12]
        movzx   ecx, word ptr [ebp + 16]
        cld
        cmp     esi, edi
        jae     short @@mv_fwd
        std
        add     esi, ecx
        dec     esi
        add     edi, ecx
        dec     edi
        rep     movsb
        cld
        jmp     short @@mv_done
@@mv_fwd:
        mov     edx, ecx
        shr     ecx, 2
        rep     movsd
        mov     ecx, edx
        and     ecx, 3
        rep     movsb
@@mv_done:
        pop     edi
        pop     esi
        pop     ebp
        ret
_rt_movmem endp

; ===========================================================================================
; SMP / Atomic / Interrupt / Port I/O / Debug primitives (__cdecl)
; ===========================================================================================

; UCHAR __cdecl rt_tas(UCHAR *p)
        align 4
        public _rt_tas
_rt_tas proc near
        mov     edx, dword ptr [esp + 4]
        mov     al, 1
        xchg    al, byte ptr [edx]
        movzx   eax, al
        ret
_rt_tas endp

; void __cdecl rt_atomic_inc(USHORT *p)
        align 4
        public _rt_atomic_inc
_rt_atomic_inc proc near
        mov     edx, dword ptr [esp + 4]
        lock inc word ptr [edx]
        ret
_rt_atomic_inc endp

; void __cdecl rt_atomic_dec(USHORT *p)
        align 4
        public _rt_atomic_dec
_rt_atomic_dec proc near
        mov     edx, dword ptr [esp + 4]
        lock dec word ptr [edx]
        ret
_rt_atomic_dec endp

; USHORT __cdecl rt_atomic_dec_nz(USHORT *p)
        align 4
        public _rt_atomic_dec_nz
_rt_atomic_dec_nz proc near
        mov     ecx, dword ptr [esp + 4]
@@dnz_retry:
        mov     ax, word ptr [ecx]
        test    ax, ax
        jz      short @@dnz_zero
        mov     dx, ax
        dec     dx
        lock cmpxchg word ptr [ecx], dx
        jnz     short @@dnz_retry
        mov     eax, 1
        ret
@@dnz_zero:
        xor     eax, eax
        ret
_rt_atomic_dec_nz endp

        align 4
        public _rt_cli
_rt_cli proc near
        cli
        ret
_rt_cli endp

        align 4
        public _rt_sti
_rt_sti proc near
        sti
        ret
_rt_sti endp

; USHORT __cdecl rt_getif(void)
        align 4
        public _rt_getif
_rt_getif proc near
        pushfd
        pop     eax
        shr     eax, 9
        and     eax, 1
        ret
_rt_getif endp

; USHORT __cdecl rt_irq_save(void) (returns low 16 bits of EFLAGS, disables interrupts)
        align 4
        public _rt_irq_save
_rt_irq_save proc near
        pushfd
        pop     eax
        cli
        and     eax, 0FFFFh
        ret
_rt_irq_save endp

; void __cdecl rt_irq_restore(USHORT flags) (restores IF without touching upper EFLAGS/IOPL)
        align 4
        public _rt_irq_restore
_rt_irq_restore proc near
        test    word ptr [esp + 4], 0200h
        jz      short @@ir_keep_cli
        sti
        ret
@@ir_keep_cli:
        cli
        ret
_rt_irq_restore endp

; USHORT __cdecl rt_cpu_id(void): initial local APIC ID (CPUID leaf 1 EBX[31:24])
        align 4
        public _rt_cpu_id
_rt_cpu_id proc near
        push    ebx
        mov     eax, 1
        cpuid
        shr     ebx, 24
        movzx   eax, bl
        pop     ebx
        ret
_rt_cpu_id endp

; USHORT __cdecl rt_lock_try(USHORT *p, USHORT id): 0 = taken, 1 = held
        align 4
        public _rt_lock_try
_rt_lock_try proc near
        mov     ecx, dword ptr [esp + 4]
        mov     dx, word ptr [esp + 8]
        xor     ax, ax
        lock cmpxchg word ptr [ecx], dx
        jz      short @@lt_got
        mov     eax, 1
        ret
@@lt_got:
        xor     eax, eax
        ret
_rt_lock_try endp

; USHORT __cdecl rt_lock_acquire(USHORT *p, USHORT id): 0 = taken, 1 = re-entered by self
        align 4
        public _rt_lock_acquire
_rt_lock_acquire proc near
        mov     ecx, dword ptr [esp + 4]
        mov     dx, word ptr [esp + 8]
@@la_try:
        xor     ax, ax
        lock cmpxchg word ptr [ecx], dx
        jz      short @@la_got
        cmp     ax, dx
        je      short @@la_self
        db      0F3h, 090h              ; pause
        jmp     short @@la_try
@@la_got:
        xor     eax, eax
        ret
@@la_self:
        mov     eax, 1
        ret
_rt_lock_acquire endp

; void __cdecl rt_lock_release(USHORT *p)
        align 4
        public _rt_lock_release
_rt_lock_release proc near
        mov     ecx, dword ptr [esp + 4]
        xor     ax, ax
        xchg    ax, word ptr [ecx]
        ret
_rt_lock_release endp

; USHORT __cdecl rt_wait_zero(USHORT *p, USHORT rounds)
        align 4
        public _rt_wait_zero
_rt_wait_zero proc near
        mov     eax, dword ptr [esp + 4]
        movzx   edx, word ptr [esp + 8]
@@wz_outer:
        mov     ecx, 65536
@@wz_inner:
        cmp     word ptr [eax], 0
        je      short @@wz_zero
        db      0F3h, 090h              ; pause
        dec     ecx
        jnz     short @@wz_inner
        dec     edx
        jnz     short @@wz_outer
        mov     eax, 1
        ret
@@wz_zero:
        xor     eax, eax
        ret
_rt_wait_zero endp

; void __cdecl tcom_always(char c)
        align 4
        public _tcom_always
_tcom_always proc near
        mov     ecx, 0FFFFh
        mov     dx, 03FDh
@@tc_wait:
        in      al, dx
        test    al, 20h
        jnz     short @@tc_send
        dec     ecx
        jnz     short @@tc_wait
@@tc_send:
        mov     dx, 03F8h
        mov     al, byte ptr [esp + 4]
        out     dx, al
        ret
_tcom_always endp

; ULONG __cdecl dd_inpd(USHORT port)
        align 4
        public _dd_inpd
_dd_inpd proc near
        mov     dx, word ptr [esp + 4]
        in      eax, dx
        ret
_dd_inpd endp

; void __cdecl dd_outpd(USHORT port, ULONG v)
        align 4
        public _dd_outpd
_dd_outpd proc near
        mov     dx, word ptr [esp + 4]
        mov     eax, dword ptr [esp + 8]
        out     dx, eax
        ret
_dd_outpd endp

; void __cdecl dd_iodelay(USHORT us)
        align 4
        public _dd_iodelay
_dd_iodelay proc near
        movzx   ecx, word ptr [esp + 4]
        test    ecx, ecx
        jz      short @@id_done
@@id_loop:
        out     80h, al
        dec     ecx
        jnz     short @@id_loop
@@id_done:
        ret
_dd_iodelay endp

; void __cdecl dd_speaker(USHORT on)
        align 4
        public _dd_speaker
_dd_speaker proc near
        cmp     word ptr [esp + 4], 0
        je      short @@sp_off
        mov     al, 0B6h
        out     43h, al
        mov     al, 0A9h
        out     42h, al
        mov     al, 04h
        out     42h, al
        in      al, 61h
        or      al, 03h
        out     61h, al
        ret
@@sp_off:
        in      al, 61h
        and     al, 0FCh
        out     61h, al
        ret
_dd_speaker endp

CODE32 ends

        end
