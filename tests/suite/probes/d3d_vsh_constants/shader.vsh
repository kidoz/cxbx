xvs.1.1

; oPos = v0 * c0..c3, the diffuse colour passes through. The constants come
; from the setters under test; a missed upload leaves the matrix incomplete
; and the triangle without a clip w.
m4x4 oPos, v0, c0
mov oD0, v1
