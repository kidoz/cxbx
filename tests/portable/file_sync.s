# SPDX-License-Identifier: MIT
.include "xbe.inc"
    # Counted names end before the differing suffix, without a terminator.
    pushl $1
    pushl $1
    pushl $attrs
    pushl $event
    call *create_event
    testl %eax, %eax
    jne failed
    pushl $0
    pushl $0
    pushl $open_attrs
    pushl $alias
    call *create_event
    cmpl $0x40000000, %eax
    jne failed
    pushl $1
    pushl $0
    pushl $open_attrs
    pushl $sem
    call *create_sem
    cmpl $0xc0000024, %eax
    jne failed
    pushl $body
    pushl $0
    pushl event_type
    pushl $0x40
    pushl $lower_name
    call *reference_name
    testl %eax, %eax
    jne failed
    pushl $other
    pushl event_type
    pushl alias
    call *reference_handle
    testl %eax, %eax
    jne failed
    movl other, %ecx
    cmpl body, %ecx
    jne failed
    call *dereference
    pushl event
    call *close
    pushl alias
    call *close
    # The pointer keeps the original event alive across the last close.
    pushl $alias
    pushl event_type
    pushl body
    call *open_pointer
    testl %eax, %eax
    jne failed
    movl body, %ecx
    call *dereference
    # Open-if keeps the first event's initial state and automatic reset.
    call poll
    testl %eax, %eax
    jne failed
    call poll
    cmpl $0x102, %eax
    jne failed
    pushl alias
    call *close
    pushl $1
    pushl $1
    pushl $attrs
    pushl $sem
    call *create_sem
    testl %eax, %eax
    jne failed
    pushl $0
    pushl $1
    pushl sem
    call *release_sem
    cmpl $0xc0000047, %eax
    jne failed
    pushl $1
    pushl $1
    pushl $0
    pushl $alias
    call *create_event
    testl %eax, %eax
    jne failed
    pushl $zero
    pushl $0
    pushl $0
    pushl $0
    pushl $alias
    pushl $2
    call *wait_multiple
    testl %eax, %eax
    jne failed
    call poll
    cmpl $0x102, %eax
    jne failed
    pushl alias
    call *close
    pushl sem
    call *close
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
poll:
    pushl $zero
    pushl $0
    pushl alias
    call *wait
    ret
failed:
    pushl $error
    call *debug
    ud2
.balign 4
zero: .quad 0
body: .long 0
other: .long 0
event: .long 0
alias: .long 0
sem: .long 0
attrs: .long 0, name, 0x40
open_attrs: .long 0, lower_name, 0xc0
name: .short 5,6
.long text
lower_name: .short 5,6
.long lower
text: .ascii "ReadyX"
lower: .ascii "readyY"
message: .asciz "PASS portable file_sync\n"
error: .asciz "FAIL portable file_sync\n"
.org 0x1f00
event_type: .long 0x80000010
open_pointer: .long 0x800000f4
reference_handle: .long 0x800000f6
reference_name: .long 0x800000f7
dereference: .long 0x800000fa
debug: .long 0x80000008
exit: .long 0x80000031
close: .long 0x800000bb
create_event: .long 0x800000bd
create_sem: .long 0x800000c1
release_sem: .long 0x800000de
wait_multiple: .long 0x800000eb
wait: .long 0x800000e9
.long 0
.org 0x2000
