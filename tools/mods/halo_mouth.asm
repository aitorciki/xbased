; Halo (4D530004.9): a unit's mouth, moved towards its sound's (0x3B7A0, over
; the function itself). eax = the unit, [esp+4] = how open, 0 to 1; ret 4.
; The sound code calls it once a frame and it went up to 0.3 there, while the
; unit closes it by 0.1 a tick: at 60 fps the jaw moved twice as far a tick.
; The step now follows the frame's time: 0.3 a tick, at any frame rate.
BITS 32
ORG 0x3B7A0
OBJ_ARRAY   equ 0x2FC6AC
FRAME_DT    equ 0x2E3680        ; the frame's time (s)
MOUTH       equ 0x298

    mov ecx, [OBJ_ARRAY]
    mov ecx, [ecx+0x34]
    movzx eax, ax
    lea eax, [eax+eax*2]
    mov ecx, [ecx+eax*4+8]
    fld dword [FRAME_DT]
    fmul dword [c_step]         ; -limit
    fld dword [esp+4]
    fsub dword [ecx+MOUTH]      ; d, -limit
    fld st1
    fcomi st0, st1
    fcmovb st0, st1             ; m = max(-limit, d)
    fchs
    fstp st1
    fxch st1
    fcomi st0, st1
    fcmovb st0, st1             ; -min(limit, m)
    fsubr dword [ecx+MOUTH]
    fstp dword [ecx+MOUTH]
    fstp st0
    ret 4
c_step: dd -9.0                 ; 0.3 in 1/30 s
    times 0x5D - ($ - $$) db 0x90
