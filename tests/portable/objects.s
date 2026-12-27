# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $1
    pushl $0
    pushl $mutant
    call *create
    testl %eax, %eax
    jne failed
    pushl $zero
    pushl $0
    pushl mutant
    call *wait
    testl %eax, %eax
    jne failed
    pushl $previous
    pushl mutant
    call *release
    cmpl $-1, previous
    jne failed
    pushl $0
    pushl mutant
    call *release
    pushl $0
    pushl mutant
    call *release
    cmpl $0xc0000046, %eax
    jne failed
    pushl $attributes
    pushl $directory
    call *open_directory
    testl %eax, %eax
    jne failed
    pushl $length
    pushl $index
    pushl $1
    pushl $32
    pushl $entry
    pushl directory
    call *query
    testl %eax, %eax
    jne failed
    cmpl $1, index
    jne failed
    movl entry+4, %eax
    cmpw $0x3a44, (%eax)
    jne failed
    pushl $state
    call *init
    pushl $3
    pushl $abc
    pushl $state
    call *update
    pushl $digest
    pushl $state
    call *final
    movl $digest, %esi
    movl $expected, %edi
    movl $20, %ecx
    repe cmpsb
    jne failed
    # An object reference keeps the named event alive across last close.
    pushl $1
    pushl $1
    pushl $event_attributes
    pushl $event
    call *create_event
    testl %eax, %eax
    jne failed
    pushl $pointer
    pushl $0
    pushl event_type
    pushl $0x40
    pushl $event_name
    call *reference_name
    testl %eax, %eax
    jne failed
    pushl event
    call *close
    pushl $event
    pushl event_type
    pushl pointer
    call *open_pointer
    testl %eax, %eax
    jne failed
    movl pointer, %ecx
    call *dereference
    pushl $zero
    pushl $0
    pushl event
    call *wait
    testl %eax, %eax
    jne failed
    pushl event
    call *close
    pushl $pointer
    pushl $0
    pushl event_type
    pushl $0x40
    pushl $event_name
    call *reference_name
    cmpl $0xc0000034, %eax
    jne failed

    pushl $0
    pushl $0
    pushl $port
    call *create_port
    testl %eax, %eax
    jne failed
    pushl $123
    pushl $0x102
    pushl $42
    pushl $32
    pushl port
    call *post
    testl %eax, %eax
    jne failed
    call take_packet
    testl %eax, %eax
    jne failed
    cmpl $32, key
    jne failed
    cmpl $42, context
    jne failed
    cmpl $0x102, status
    jne failed
    cmpl $123, status+4
    jne failed
    call take_packet
    cmpl $0x102, %eax
    jne failed
    pushl port
    call *close

    pushl $1
    pushl $0
    pushl $timer
    call *create_timer
    testl %eax, %eax
    jne failed
    movl %esp, %esi
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $delay
    pushl timer
    call *set_timer
    cmpl %esp, %esi
    jne failed
    testl %eax, %eax
    jne failed
    pushl $deadline
    pushl $0
    pushl timer
    call *wait
    testl %eax, %eax
    jne failed
    pushl $previous
    pushl timer
    call *cancel_timer
    testl %eax, %eax
    jne failed
    cmpb $0, previous
    jne failed
    pushl timer
    call *close
    cmpl %esp, %ebp
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
take_packet:
    pushl $zero
    pushl $status
    pushl $context
    pushl $key
    pushl port
    call *take
    ret
failed:
    ud2
.balign 4
zero: .quad 0
event: .long 0
pointer: .long 0
event_attributes: .long 0, event_name, 0x40
event_name: .short 5,6
.long event_path
event_path: .asciz "Ready"
.balign 4
timer: .long 0
delay: .quad -10000
deadline: .quad -10000000
port: .long 0
key: .long 0
context: .long 0
status: .quad 0
directory: .long 0
mutant: .long 0
previous: .long 0
index: .long 0
length: .long 0
attributes: .long 0, name, 0x40
name: .short 3, 4
.long path
path: .asciz "\\??"
entry: .zero 32
state: .zero 116
digest: .zero 20
abc: .ascii "abc"
expected: .byte 0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e
.byte 0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d
message: .asciz "PASS portable objects\n"
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
create: .long 0x800000c0
open_directory: .long 0x800000c9
query: .long 0x800000d0
release: .long 0x800000dd
wait: .long 0x800000e9
init: .long 0x8000014f
update: .long 0x80000150
final: .long 0x80000151
event_type: .long 0x80000010
cancel_timer: .long 0x800000b9
close: .long 0x800000bb
create_event: .long 0x800000bd
create_port: .long 0x800000bf
create_timer: .long 0x800000c2
take: .long 0x800000df
post: .long 0x800000e3
set_timer: .long 0x800000e5
open_pointer: .long 0x800000f4
reference_name: .long 0x800000f7
dereference: .long 0x800000fa
.long 0
.org 0x2000
