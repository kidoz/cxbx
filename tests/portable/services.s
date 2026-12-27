# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $message
    pushl $string
    call *ansi
    cmpl $(msg_length | ((msg_length + 1) << 16)), string
    jne failed
    cmpl $message, string+4
    jne failed
    pushl $message
    call *save
    call *saved
    cmpl $message, %eax
    jne failed
    pushl $0
    call *save
    pushl $caps
    pushl $0
    pushl $6
    pushl $0
    call *encoder
    cmpl $0x400101, caps
    jne failed
    movl $target, %ecx
    call *inc
    cmpl $1, %eax
    jne failed
    movl $target, %ecx
    movl $3, %edx
    call *exchange
    cmpl $1, %eax
    jne failed
    movl $target, %ecx
    movl $4, %edx
    pushl $3
    call *compare
    cmpl $3, %eax
    jne failed
    movl $target, %ecx
    movl $2, %edx
    call *add
    cmpl $4, %eax
    jne failed
    movl $target, %ecx
    call *dec
    cmpl $5, %eax
    jne failed
    movl hardware, %esi
    cmpw $0xd1a1, 4(%esi)
    jne failed
    movl version, %esi
    cmpw $5838, 4(%esi)
    jne failed
    movl 0xfd000000, %eax
    cmpl $0x02a000a1, %eax
    jne failed
    pushl $100
    call *stall
    call *frequency
    cmpl $3375000, %eax
    jne failed
    testl %edx, %edx
    jne failed
    call *counter
    movl %eax, first
    call *interrupt_time
    movl %eax, start
    pushl $time
    call *system_time
    cmpl $0, time+4
    je failed
    movl increment, %esi
    cmpl $10000, (%esi)
    jne failed
    # The worker waits on an empty semaphore, then exhausts a CPU time slice.
    pushl $1
    pushl $0
    pushl $0
    pushl $semaphore
    call *create
    testl %eax, %eax
    jne failed
    pushl $0
    pushl $alias
    pushl semaphore
    call *duplicate
    testl %eax, %eax
    jne failed
    pushl $worker
    pushl $0
    pushl $1
    pushl $22
    pushl $11
    pushl $tid
    pushl $64
    pushl $0x4000
    pushl $0
    pushl $thread
    call *create_thread
    testl %eax, %eax
    jne failed
    pushl $previous
    pushl thread
    call *suspend
    testl %eax, %eax
    jne failed
    cmpl $1, previous
    jne failed
    pushl $previous
    pushl thread
    call *resume
    cmpl $2, previous
    jne failed
    pushl $previous
    pushl thread
    call *resume
    cmpl $1, previous
    jne failed
    call *yield
    pushl $previous
    pushl $1
    pushl alias
    call *release
    testl %eax, %eax
    jne failed
    cmpl $0, previous
    jne failed
    movl $1, ready
    pushl $timeout
    pushl $0
    pushl thread
    call *wait
    testl %eax, %eax
    jne failed
    cmpl $1, done
    jne failed
    pushl alias
    call *close
    pushl semaphore
    call *close
    pushl thread
    call *close
    pushl $delay
    pushl $0
    pushl $0
    call *sleep
    call *counter
    subl first, %eax
    cmpl $3375, %eax
    jb failed
    call *interrupt_time
    subl start, %eax
    cmpl $10000, %eax
    jb failed
    movl ticks, %esi
    cmpl $0, (%esi)
    je failed
    movl irq_global, %esi
    movl (%esi), %eax
    orl 4(%esi), %eax
    je failed
    movl time_global, %esi
    cmpl $0, 4(%esi)
    je failed
    cmpl %esp, %ebp
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    ud2
worker:
    cmpl $11, 4(%esp)
    jne failed
    cmpl $22, 8(%esp)
    jne failed
    movl %fs:0x28, %eax
    movl 0x28(%eax), %esi
    cmpl $0, (%esi)
    jne failed
    cmpl $0, 60(%esi)
    jne failed
    movl $123, (%esi)
    movl $456, 60(%esi)
    addl $64, %esi
    cmpl %fs:4, %esi
    jne failed
    pushl $timeout
    pushl $0
    pushl $0
    pushl semaphore
    call *wait_ex
    testl %eax, %eax
    jne failed
spin:
    cmpl $0, ready
    je spin
    movl %fs:4, %esi
    cmpl $123, -64(%esi)
    jne failed
    cmpl $456, -4(%esi)
    jne failed
    movl $1, done
    ret $8
.balign 4
ready: .long 0
done: .long 0
tid: .long 0
thread: .long 0
semaphore: .long 0
alias: .long 0
previous: .long 0
first: .long 0
start: .long 0
time: .quad 0
timeout: .quad -10000000
# Allow for the native tick granularity when checking interrupt time.
delay: .quad -320000
target: .long 0
string: .quad 0
caps: .long 0
message: .asciz "PASS portable services\n"
.set msg_length, .-message-1
.org 0x1f00
saved: .long 0x80000001
encoder: .long 0x80000002
save: .long 0x80000004
compare: .long 0x80000033
dec: .long 0x80000034
inc: .long 0x80000035
exchange: .long 0x80000036
add: .long 0x80000037
stall: .long 0x80000097
ansi: .long 0x80000121
irq_global: .long 0x80000078
time_global: .long 0x8000009a
debug: .long 0x80000008
exit: .long 0x80000031
sleep: .long 0x80000063
interrupt_time: .long 0x8000007d
counter: .long 0x8000007e
frequency: .long 0x8000007f
system_time: .long 0x80000080
ticks: .long 0x8000009c
increment: .long 0x8000009d
close: .long 0x800000bb
create: .long 0x800000c1
duplicate: .long 0x800000c5
release: .long 0x800000de
resume: .long 0x800000e0
suspend: .long 0x800000e7
wait: .long 0x800000e9
wait_ex: .long 0x800000ea
yield: .long 0x800000ee
create_thread: .long 0x800000ff
hardware: .long 0x80000142
version: .long 0x80000144
.long 0
.org 0x2000
