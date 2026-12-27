# SPDX-License-Identifier: MIT
.set with_tls, 1
.include "xbe.inc"
    movl %esp, %ebp
    call *irql
    testb %al, %al
    jne failed
    cmpl $1, attached
    jne failed
    call check_tls
    movl $9, 4(%esi)
    movl %esi, parent
    pushl $0
    pushl $4
    pushl $device
    pushl $0
    pushl $0
    pushl $1
    call *pci
    cmpl $0x02a010de, device
    jne failed
    pushl $0
    pushl $1
    pushl $0
    pushl $event
    call *create_event
    testl %eax, %eax
    jne failed
    pushl $0
    pushl event
    call *signal
    pushl event
    call *clear
    testl %eax, %eax
    jne failed
    pushl $1
    pushl $0x1234
    pushl $worker
    pushl $0
    pushl $thread
    call *create_thread
    testl %eax, %eax
    jne failed
    call poll
    cmpl $0x102, %eax
    jne failed
    pushl $previous
    pushl thread
    call *resume
    testl %eax, %eax
    jne failed
    cmpl $1, previous
    jne failed
    pushl $timeout
    pushl $0
    pushl event
    call *wait
    testl %eax, %eax
    jne failed
    call poll
    cmpl $0x102, %eax
    jne failed
    pushl $timeout
    pushl $0
    pushl thread
    call *wait
    testl %eax, %eax
    jne failed
    cmpl $1, detached
    jne failed
    pushl thread
    call *close
    pushl event
    call *close
    cmpl %esp, %ebp
    jne failed
    movl %fs:4, %esi
    cmpl parent, %esi
    jne failed
    cmpl $9, 4(%esi)
    jne failed
    pushl $2
    call *exit
failed:
    ud2
poll:
    pushl $zero
    pushl $0
    pushl event
    call *wait
    ret
check_tls:
    movl %fs:4, %esi
    cmpl (%esi), %esi
    jne failed
    cmpl $42, 4(%esi)
    jne failed
    cmpl $0, 8(%esi)
    jne failed
    cmpl $0, tls_index
    jne failed
    call *current
    cmpl %fs:0x28, %eax
    jne failed
    cmpl 0x28(%eax), %esi
    jne failed
    ret
tls_callback:
    cmpl $0x10000, 4(%esp)
    jne failed
    cmpl $0, 12(%esp)
    jne failed
    movl 8(%esp), %eax
    testl %eax, %eax
    je shutdown
    cmpl $3, %eax
    je detach
    cmpl $2, %eax
    ja failed
    movl %fs:4, %ecx
    cmpl $42, 4(%ecx)
    jne failed
    incl attached
    ret $12
detach:
    incl detached
    ret $12
shutdown:
    cmpl $2, attached
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    ret $12
worker:
    cmpl $2, attached
    jne failed
    cmpl $0x1234, 4(%esp)
    jne failed
    call check_tls
    cmpl parent, %esi
    je failed
    pushl $0
    pushl event
    call *signal
    pushl $0
    call *terminate
.balign 4
parent: .long 0
device: .long 0
thread: .long 0
event: .long 0
previous: .long 0
timeout: .quad -10000000
zero: .quad 0
tls_directory: .long template, template+8, tls_index, callbacks, 8, 0
callbacks: .long tls_callback, 0
attached: .long 0
detached: .long 0
tls_index: .long 99
template: .long 0, 42
message: .asciz "PASS portable threads\n"
.org 0x1f00
debug: .long 0x80000008
pci: .long 0x8000002e
exit: .long 0x80000031
irql: .long 0x80000067
clear: .long 0x800000ba
current: .long 0x80000068
close: .long 0x800000bb
create_event: .long 0x800000bd
resume: .long 0x800000e0
signal: .long 0x800000e1
wait: .long 0x800000e9
create_thread: .long 0x800000fe
terminate: .long 0x80000102
.long 0
.org 0x2000
