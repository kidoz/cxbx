# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $handle
    pushl %fs:0
    pushl $search
    pushl %esp
    addl $4, (%esp)
    movl %esp, %fs:0
breakpoint:
    int3
    cmpl $42, %eax
    jne failed
    movl $0xc000001d, code
    movl $invalid, address
    movl $2, skip
invalid:
    ud2
    cmpl $42, %eax
    jne failed
    movl $0xc0000094, code
    movl $divide, address
    xorl %ecx, %ecx
divide:
    divl %ecx
    cmpl $42, %eax
    jne failed
    cmpl $3, searched
    jne failed
    movl 8(%esp), %eax
    movl %eax, %fs:0
    addl $16, %esp
    cmpl %esp, %ebp
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    ud2
search:
    incl searched
    movl $1, %eax
    ret
handle:
    movl 4(%esp), %eax
    movl code, %edx
    cmpl %edx, (%eax)
    jne failed
    movl address, %edx
    cmpl %edx, 12(%eax)
    jne failed
    movl 12(%esp), %eax
    cmpl %edx, 0xb8(%eax)
    jne failed
    movl skip, %edx
    addl %edx, 0xb8(%eax)
    movl $42, 0xb0(%eax)
    xorl %eax, %eax
    ret
code: .long 0x80000003
address: .long breakpoint
skip: .long 1
searched: .long 0
message: .asciz "PASS portable exceptions\n"
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
.long 0
.org 0x2000
