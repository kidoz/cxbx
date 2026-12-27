# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    # NtCreateFile, FILE_OVERWRITE_IF, synchronous non-directory file
    pushl $0x60
    pushl $5
    pushl $0
    pushl $0
    pushl $0
    pushl $status
    pushl $attributes
    pushl $0xc0100000
    pushl $handle
    call *create
    testl %eax, %eax
    jne failed
    pushl $0
    pushl $length
    pushl $message
    pushl $status
    pushl $0
    pushl $0
    pushl $0
    pushl handle
    call *write
    testl %eax, %eax
    jne failed
    cmpl $length, status+4
    jne failed
    pushl $status
    pushl handle
    call *flush
    testl %eax, %eax
    jne failed
    cmpl $0, status
    jne failed
    cmpl $0, status+4
    jne failed
    pushl $0
    pushl $alias
    pushl handle
    call *duplicate
    testl %eax, %eax
    jne failed
    pushl handle
    call *close
    testl %eax, %eax
    jne failed
    pushl $offset
    pushl $length
    pushl $buffer
    pushl $status
    pushl $0
    pushl $0
    pushl $0
    pushl alias
    call *read
    testl %eax, %eax
    jne failed
    cmpl $length, status+4
    jne failed
    movl $message, %esi
    movl $buffer, %edi
    movl $length, %ecx
    cld
    repe cmpsb
    jne failed
    pushl alias
    call *close
    testl %eax, %eax
    jne failed
    # A handle opened without either synchronous option completes via the
    # guest event and queues an APC for the issuing thread.
    pushl $0x40
    pushl $0
    pushl $status
    pushl $attributes
    pushl $0x80100000
    pushl $handle
    call *open
    testl %eax, %eax
    jne failed
    pushl $1
    pushl $1
    pushl $0
    pushl $event
    call *create_event
    testl %eax, %eax
    jne failed
    movb $0, buffer
    pushl $offset
    pushl $length
    pushl $buffer
    pushl $status
    pushl $42
    pushl $completed
    # The low completion-port flag must not change which event gets reset and signaled.
    movl event, %eax
    orl $1, %eax
    pushl %eax
    pushl handle
    call *read
    cmpl $0x103, %eax
    jne failed
    pushl $timeout
    pushl $0
    pushl event
    call *wait
    testl %eax, %eax
    jne failed
    cmpl $0, status
    jne failed
    cmpl $length, status+4
    jne failed
    cmpl $0, callbacks
    jne failed
    pushl $timeout
    pushl $1
    pushl event
    call *wait
    cmpl $0xc0, %eax
    jne failed
    cmpl $1, callbacks
    jne failed
    pushl event
    call *close
    pushl handle
    call *close
    testl %eax, %eax
    jne failed
    # Frame lives in the zero-filled tail of the XBE section.
    movl $0x12000, %edi
    cmpl $0, (%edi)
    jne failed
    movl $0xff174283, %eax
    movl $307200, %ecx
    rep stosl
    pushl $0x12000
    pushl $2560
    pushl $0x12
    pushl $0
    pushl $0
    pushl $0
    call *display
    testl %eax, %eax
    jne failed
    cmpl %esp, %ebp
    jne failed
    pushl $buffer
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
completed:
    cmpl $42, 4(%esp)
    jne failed
    cmpl $status, 8(%esp)
    jne failed
    incl callbacks
    ret $12
failed:
    ud2
.balign 4
handle: .long 0
alias: .long 0
status: .quad 0
event: .long 0
timeout: .quad -10000000
callbacks: .long 0
offset: .quad 0
attributes: .long 0, name, 64
name: .short name_end-path, name_end-path+1
.long path
path: .ascii "T:\\storage.trace"
name_end: .byte 0
message: .ascii "PASS portable storage and scanout\n"
.set length, .-message
buffer: .zero 64
.org 0x1f00
display: .long 0x80000003
debug: .long 0x80000008
exit: .long 0x80000031
close: .long 0x800000bb
create: .long 0x800000be
duplicate: .long 0x800000c5
read: .long 0x800000db
write: .long 0x800000ec
open: .long 0x800000ca
flush: .long 0x800000c6
create_event: .long 0x800000bd
wait: .long 0x800000e9
.long 0
.org 0x2000
