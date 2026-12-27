# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $0
    pushl $1
    pushl $0
    pushl $event
    call *create
    testl %eax, %eax
    jne failed
    # Synchronize at the interrupt IRQL, then restore the caller's level.
    pushl $0
    pushl $0
    pushl $20
    pushl $0x36
    pushl $0
    pushl $0
    pushl $interrupt
    call *init_interrupt
    pushl $77
    pushl $synchronized
    pushl $interrupt
    call *synchronize
    testb %al, %al
    je failed
    call *irql
    testb %al, %al
    jne failed
    call *raise_synch
    testb %al, %al
    jne failed
    call *irql
    cmpb $2, %al
    jne failed
    xorl %ecx, %ecx
    call *lower
    pushl $1
    pushl $routine
    pushl $first
    call *init
    pushl $2
    pushl $routine
    pushl $second
    call *init
    pushl $3
    pushl $routine
    pushl $third
    call *init
    # While the processor reports an active DPC, an insertion at passive
    # level remains queued. A duplicate cannot replace its arguments.
    movl $1, %fs:0x58
    pushl $53
    pushl $0
    pushl $third
    call *enqueue
    testb %al, %al
    je failed
    pushl $0
    pushl $0
    pushl $third
    call *enqueue
    testb %al, %al
    jne failed
    call *raise
    xorl %ecx, %ecx
    call *lower
    cmpl $53, third+24
    jne failed
    cmpb $1, third+2
    jne failed
    pushl $third
    call *remove
    testb %al, %al
    je failed
    movl $0, %fs:0x58
    cmpl $0, order
    jne failed
    call *raise
    testb %al, %al
    jne failed
    pushl $12
    pushl $11
    pushl $first
    call *enqueue
    testb %al, %al
    je failed
    pushl $0
    pushl $0
    pushl $first
    call *enqueue
    testb %al, %al
    jne failed
    pushl $0
    pushl $0
    pushl $third
    call *enqueue
    pushl $third
    call *remove
    testb %al, %al
    je failed
    pushl $0
    pushl $0
    pushl $second
    call *enqueue
    testb %al, %al
    je failed
    cmpl $0, order
    jne failed
    xorl %ecx, %ecx
    call *lower
    call wait_event
    cmpl $123, order
    jne failed
    call *active
    testb %al, %al
    jne failed
    call *irql
    testb %al, %al
    jne failed

    # Replace a long one-shot with a periodic timer, cancel on tick two.
    pushl $1
    pushl $timer
    call *init_timer
    pushl $4
    pushl $routine
    pushl $tick
    call *init
    pushl $0
    pushl $-1
    pushl $-100000000
    pushl $timer
    call *set_timer
    testb %al, %al
    jne failed
    pushl $tick
    pushl $10
    pushl $-1
    pushl $-10000
    pushl $timer
    call *set_periodic
    testb %al, %al
    je failed
    call wait_event
    cmpl $2, ticks
    jne failed
    pushl $timer
    call *cancel
    testb %al, %al
    jne failed
    # A notification timer wakes waiters without a DPC. Cancelling an
    # already expired one-shot must preserve its notification.
    pushl $0
    pushl $timer
    call *init_timer
    pushl $0
    pushl $-1
    pushl $-10000
    pushl $timer
    call *set_timer
    testb %al, %al
    jne failed
    pushl $timeout
    call wait_timer
    pushl $timer
    call *cancel
    testb %al, %al
    jne failed
    pushl $immediate
    call wait_timer
    cmpl %esp, %ebp
    jne failed
    pushl $success
    jmp finish
failed:
    pushl $error
finish:
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
wait_timer:
    pushl 4(%esp)
    pushl $0
    pushl $0
    pushl $0
    pushl $timer
    call *ke_wait
    testl %eax, %eax
    jne failed
    ret $4
wait_event:
    pushl $timeout
    pushl $0
    pushl event
    call *wait
    testl %eax, %eax
    jne failed
    ret
synchronized:
    cmpl $77, 4(%esp)
    jne failed
    call *irql
    cmpb $20, %al
    jne failed
    movl $1, %eax
    ret $4
routine:
    call *active
    testb %al, %al
    je failed
    call *irql
    cmpb $2, %al
    jne failed
    movl 8(%esp), %eax
    cmpl $4, %eax
    je periodic
    imull $10, order, %edx
    addl %eax, %edx
    movl %edx, order
    cmpl $3, %eax
    je notify
    cmpl $1, %eax
    jne done
    cmpl $11, 12(%esp)
    jne failed
    cmpl $12, 16(%esp)
    jne failed
    pushl $0
    pushl $0
    pushl $third
    call *enqueue
    testb %al, %al
    je failed
    cmpl $1, order
    jne failed
done:
    ret $16
periodic:
    incl ticks
    cmpl $2, ticks
    jne done
    pushl $timer
    call *cancel
    testb %al, %al
    je failed
notify:
    pushl $0
    pushl event
    call *signal
    ret $16
.balign 4
event: .long 0
order: .long 0
ticks: .long 0
immediate: .quad 0
timeout: .quad -20000000
interrupt: .zero 112
timer: .zero 40
first: .zero 28
second: .zero 28
third: .zero 28
tick: .zero 28
success: .asciz "PASS portable deferred\n"
error: .asciz "FAIL portable deferred\n"
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
cancel: .long 0x80000061
irql: .long 0x80000067
init: .long 0x8000006b
init_interrupt: .long 0x8000006d
init_timer: .long 0x80000071
enqueue: .long 0x80000077
active: .long 0x80000079
raise: .long 0x80000081
raise_synch: .long 0x80000082
remove: .long 0x80000089
set_timer: .long 0x80000095
set_periodic: .long 0x80000096
synchronize: .long 0x80000099
ke_wait: .long 0x8000009f
lower: .long 0x800000a1
create: .long 0x800000bd
signal: .long 0x800000e1
wait: .long 0x800000e9
.long 0
.org 0x2000
