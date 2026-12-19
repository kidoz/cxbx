xvs.1.1

; oPos = v0 * c0..c3, the diffuse colour passes through. Nothing here needs
; the CPU interpreter: the vs.1.1 translation expresses all of it, so this is
; a program the emulator used to hand to a host device it no longer has.
m4x4 oPos, v0, c0
mov oD0, v1
