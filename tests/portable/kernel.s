# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    # FP state is owned by the active guest thread.
    movl $0x1234, %eax
    movd %eax, %xmm0
    fld1
    pushl $fp
    call *save
    testl %eax, %eax
    jne failed
    pxor %xmm0, %xmm0
    fldz
    pushl $fp
    call *restore
    testl %eax, %eax
    jne failed
    movd %xmm0, %eax
    cmpl $0x1234, %eax
    jne failed
    fistpl integer
    cmpl $1, integer
    jne failed

    # Execute a callback at the interrupt's level and restore caller IRQL.
    movl $2, %ecx
    call *raise
    testb %al, %al
    jne failed
    pushl $42
    pushl $synchronized
    pushl $interrupt
    call *synchronize
    cmpb $1, %al
    jne failed
    call *irql
    cmpb $2, %al
    jne failed
    xorl %ecx, %ecx
    call *lower

    pushl $1
    pushl $timer
    call *initialize_timer
    pushl $0
    pushl $-1
    pushl $-100000000
    pushl $timer
    call *set_timer
    testb %al, %al
    jne failed
    pushl $timer
    call *cancel
    cmpb $1, %al
    jne failed
    pushl $timer
    call *cancel
    testb %al, %al
    jne failed
    pushl $42
    pushl $deferred
    pushl $dpc
    call *initialize_dpc
    pushl $dpc
    pushl $-1
    pushl $-20000
    pushl $timer
    call *set_timer
    pushl $timeout
    pushl $0
    pushl $0
    pushl $0
    pushl $timer
    call *wait
    testl %eax, %eax
    jne failed
    cmpl $1, fired
    jne failed
    cmpl $0, timer+4
    jne failed

    # Verify both deregistration and callback ordering during firmware exit.
    pushl $1
    pushl $removed
    call *register
    pushl $0
    pushl $removed
    call *register
    pushl $1
    pushl $last
    call *register
    pushl $1
    pushl $first
    call *register
    cmpl %ebp, %esp
    jne failed
    pushl $2
    call *exit
failed:
    ud2
synchronized:
    cmpl $42, 4(%esp)
    jne failed
    call *irql
    cmpb $5, %al
    jne failed
    movl $1, %eax
    ret $4
deferred:
    cmpl $42, 8(%esp)
    jne failed
    call *irql
    cmpb $2, %al
    jne failed
    incl fired
    ret $16
shutdown:
    call *pending
    testb %al, %al
    je failed
    movl 4(%esp), %eax
    cmpl $first, %eax
    jne check_last
    incl seen
    ret $4
check_last:
    cmpl $last, %eax
    jne failed
    cmpl $1, seen
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    ret $4
.balign 4
fp: .zero 32
integer: .long 0
interrupt: .long 0,0,0,5
timer: .zero 40
timeout: .quad -10000000
dpc: .zero 28
fired: .long 0
seen: .long 0
removed: .long failed, 100, 0, 0
first: .long shutdown, 99, 0, 0
last: .long shutdown, 1, 0, 0
message: .asciz "PASS portable kernel\n"
.org 0x1f00
debug: .long 0x80000008
register: .long 0x8000002f
exit: .long 0x80000031
cancel: .long 0x80000061
irql: .long 0x80000067
initialize_dpc: .long 0x8000006b
initialize_timer: .long 0x80000071
restore: .long 0x8000008b
save: .long 0x8000008e
set_timer: .long 0x80000095
synchronize: .long 0x80000099
wait: .long 0x8000009f
raise: .long 0x800000a0
lower: .long 0x800000a1
pending: .long 0x80000166
.long 0
.org 0x2000
