# SPDX-License-Identifier: MIT
# Self-checking i386 XBE. Link with the text section at guest address 0x10000.
.code32
.section .text
.globl _start
.ascii "XBEH"
.org 0x104
.long 0x10000, 4096, 0x130000, 0x178
.org 0x118
.long certificate, 1, sections
.org 0x128
.long 0x11000 ^ 0xa8fc57ab
.org 0x130
.long 0x10000, 0x100000, 0x10000
.org 0x158
.long 0x11f00 ^ 0x5b6d40b6
.org 0x200
certificate:
.long 0x1d0, 0, 0x12345678
.short 'P', 'o', 'r', 't', 'a', 'b', 'l', 'e', 0
.org 0x400
sections:
.long 7, 0x11000, 0x12f000, 0x1000, 0x1000, section_name, 0, head_refs, tail_refs
.org 0x500
section_name: .asciz ".text"
.balign 4
head_refs: .long 0
tail_refs: .long 0
.org 0x1000
_start:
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
    # Reopen the file using a fresh synchronous handle.
    pushl $0x60
    pushl $0
    pushl $status
    pushl $attributes
    pushl $0x80100000
    pushl $handle
    call *open
    testl %eax, %eax
    jne failed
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
failed:
    ud2
.balign 4
handle: .long 0
alias: .long 0
status: .quad 0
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
.long 0
.org 0x2000
