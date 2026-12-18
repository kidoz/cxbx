xvs.1.1

; v0 is clip-space position, v1 the diffuse colour. Keeping RCC live through
; oFog forces CXBX's CPU vertex-shader path (fog itself is disabled).
rcc r0.x, v0.w
mov oPos, v0
mov oFog.x, r0.x
mov oD0, v1
