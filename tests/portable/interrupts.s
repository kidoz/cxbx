# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $0
    pushl $0
    pushl $0
    pushl $event
    call *create
    testl %eax, %eax
    jne failed
    pushl $42
    pushl $deferred
    pushl $dpc
    call *initialize_dpc
    pushl $level
    pushl $3
    call *vector
    cmpl $0x33, %eax
    jne failed
    pushl $1
    pushl $0
    pushl level
    pushl %eax
    pushl $77
    pushl $handler
    pushl $interrupt
    call *initialize
    pushl $interrupt
    call *connect
    testb %al, %al
    je failed
    movl $1, 0xfd000140
    movl $1, 0xfd600140
    pushl $deadline
    pushl $0
    pushl event
    call *wait
    testl %eax, %eax
    jne failed
    cmpl $1, delivered
    jne failed
    pushl $interrupt
    call *disconnect
    testb %al, %al
    je failed
    call *irql
    testb %al, %al
    jne failed
    cmpl %ebp, %esp
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    ud2
handler:
    cmpl $interrupt, 4(%esp)
    jne failed
    cmpl $77, 8(%esp)
    jne failed
    call *irql
    cmpb level, %al
    jne failed
    movl $0, 0xfd600140
    movl $1, 0xfd600100
    pushl $9
    pushl $7
    pushl $dpc
    call *enqueue
    testb %al, %al
    je failed
    pushl $0
    pushl $0
    pushl $dpc
    call *enqueue
    testb %al, %al
    jne failed
    movl $1, %eax
    ret $8
deferred:
    cmpl $dpc, 4(%esp)
    jne failed
    cmpl $42, 8(%esp)
    jne failed
    cmpl $7, 12(%esp)
    jne failed
    cmpl $9, 16(%esp)
    jne failed
    call *irql
    cmpb $2, %al
    jne failed
    incl delivered
    pushl $0
    pushl event
    call *signal
    ret $16
.balign 4
deadline: .quad -10000000
event: .long 0
delivered: .long 0
level: .long 0
interrupt: .zero 112
dpc: .zero 28
message: .asciz "PASS portable interrupts\n"
.org 0x1f00
debug: .long 0x80000008
vector: .long 0x8000002c
exit: .long 0x80000031
connect: .long 0x80000062
disconnect: .long 0x80000064
irql: .long 0x80000067
initialize_dpc: .long 0x8000006b
initialize: .long 0x8000006d
enqueue: .long 0x80000077
create: .long 0x800000bd
signal: .long 0x800000e1
wait: .long 0x800000e9
.long 0
.org 0x2000
