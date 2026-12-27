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
    movl $0xe0001234, code
    movl $continuation, address
    movl $0, skip
    pushl $record
    call *raise_exception
continuation:
    cmpl $42, %eax
    jne failed
    cmpl $4, searched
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
    cmpl $0xe0001234, (%eax)
    jne context
    cmpl $1, 16(%eax)
    jne failed
    cmpl $777, 20(%eax)
    jne failed
context:
    movl 12(%esp), %eax
    cmpl %edx, 0xb8(%eax)
    jne failed
    movl skip, %edx
    addl %edx, 0xb8(%eax)
    movl $42, 0xb0(%eax)
    xorl %eax, %eax
    ret
record: .long 0xe0001234, 0, 0, 0, 1, 777
.zero 56
code: .long 0x80000003
address: .long breakpoint
skip: .long 1
searched: .long 0
message: .asciz "PASS portable exceptions\n"
.org 0x1f00
raise_exception: .long 0x8000012e
debug: .long 0x80000008
exit: .long 0x80000031
.long 0
.org 0x2000
