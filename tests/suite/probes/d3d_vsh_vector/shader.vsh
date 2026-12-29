xvs.1.1

; v1.xy selects EXP on the left and LOG on the right.
mov oPos, v0
expp r0, c0.x
logp r1, c0.y
mul r2, r0, v1.x
mad r2, r1, v1.y, r2

; Compare against the corresponding reference vector before color clamping.
mul r3, c1, v1.x
mad r3, c2, v1.y, r3
add r4, r2, -r3
max r4, r4, -r4
sge r5, c3, r4
; RGB report XYZ separately. A wrong W turns the whole triangle black.
mul oD0, r5, r5.w
