# SPDX-License-Identifier: MIT
.include "xbe.inc"
    # One contiguous 640x480 ARGB scanout followed by a page of commands.
    pushl $0x12d000
    call *allocate
    testl %eax, %eax
    je failed
    movl %eax, %ebx
    andl $0x03ffffff, %eax
    movl %eax, surface
    leal 0x12c000(%ebx), %edi
    movl $commands, %esi
    movl $(end_commands-commands)/4, %ecx
    rep movsl

    # Channel zero, RAMHT handle 1 points to a Kelvin object at 0x3000.
    movl $1, 0xfd700008
    movl $0x80010300, 0xfd70000c
    movl $0x97, 0xfd703000
    leal 0x12c000(%eax), %edx
    movl %edx, 0xfd003244
    addl $(end_commands-commands), %edx
    movl %edx, 0xfd003240
    movl %eax, 0xfd600800
    cmpl $0xffff0000, (%ebx)
    jne failed
    cmpl $0xff102030, 0x12bffc(%ebx)
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    ud2
message: .asciz "PASS portable graphics\n"
.balign 4
commands:
    .long 0x40000, 1
    .long (5<<18)|0x200, 640<<16, 480<<16, 0x108, 2560
surface:
    .long 0
    .long 0x41d90, 0xff102030
    .long 0x81d98, 639<<16, 479<<16
    .long 0x41d94, 0xf0
    # Position and diffuse color in an inline triangle list.
    .long 0x40358, 0x01010101
    .long 0x41760, 0x32, 0x4176c, 0x40
    .long 0x417fc, 5
    .long 0x40000000|(12<<18)|0x1818
    .float 0, 0, 0
    .long 0xffff0000
    .float 64, 0, 0
    .long 0xffff0000
    .float 0, 64, 0
    .long 0xffff0000
    .long 0x417fc, 0
end_commands:
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
allocate: .long 0x800000a5
.long 0
.org 0x2000
