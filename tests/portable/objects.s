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
    cmpl %esp, %ebp
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    ud2
.balign 4
zero: .quad 0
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
.long 0
.org 0x2000
