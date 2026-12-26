# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $4
    pushl $0x3000
    pushl $size
    pushl $0
    pushl $base
    call *allocate
    testl %eax, %eax
    jne failed
    cmpl $8192, size
    jne failed
    movl base, %esi
    cmpl $0, 8188(%esi)
    jne failed
    movl $123, 8188(%esi)
    pushl $info
    pushl %esi
    call *query
    testl %eax, %eax
    jne failed
    cmpl $8192, info+12
    jne failed
    movl $0, size
    pushl $0x8000
    pushl $size
    pushl $base
    call *release
    testl %eax, %eax
    jne failed
    # A two-page block must satisfy both alignment and physical limits.
    pushl $4
    pushl $0x10000
    pushl $0x30ffff
    pushl $0x2fffff
    pushl $8192
    call *contiguous_ex
    testl %eax, %eax
    je failed
    movl %eax, %edi
    pushl %edi
    call *physical
    cmpl $0x300000, %eax
    jne failed
    pushl %edi
    call *allocation_size
    cmpl $8192, %eax
    jne failed
    pushl %edi
    call *protection
    cmpl $4, %eax
    jne failed
    pushl %edi
    call *valid
    testb %al, %al
    je failed
    pushl %edi
    call *free
    pushl %edi
    call *valid
    testb %al, %al
    jne failed
    # NV2A instance memory is private to one boot.
    cmpl $0, 0xfd700018
    jne failed
    movl $0x4321, 0xfd700018
    cmpl $0x4321, 0xfd700018
    jne failed
    pushl $4096
    call *contiguous
    testl %eax, %eax
    je failed
    movl %eax, %edi
    pushl %edi
    call *physical
    movl %eax, %esi
    orl $0xf0000000, %eax
    movl $0x7654, 0x200(%eax)
    cmpl $0x7654, 0x200(%edi)
    jne failed
    # ED and TD for a 20-byte XID interrupt IN, written through cached RAM.
    cmpl $0x10, 0xfed00000
    jne failed
    testl $1, 0xfed00054
    je failed
    movl $0x201080, (%edi)
    leal 0x20(%esi), %eax
    movl %eax, 4(%edi)
    movl %eax, 0x18(%edi)
    leal 0x10(%esi), %eax
    movl %eax, 8(%edi)
    movl $0xf0000000, 0x10(%edi)
    leal 0x40(%esi), %eax
    movl %eax, 0x14(%edi)
    addl $19, %eax
    movl %eax, 0x1c(%edi)
    movl %esi, 0xfed00020
    movl $0x90, 0xfed00004
    movl $2, 0xfed00008
    cmpl $0x00341400, 0x40(%edi)
    jne failed
    cmpb $42, 0x44(%edi)
    jne failed
    movl $0, 0xfed00004
    movl $4, 0xfef00144
    cmpl $8, 0xfef00144
    jne failed
    # AC97 PCM-out bus master reads four samples from the same DMA allocation.
    leal 0x300(%esi), %eax
    movl %eax, 0x100(%edi)
    movl $0x80000004, 0x104(%edi)
    movl $0xc0004000, 0x300(%edi)
    movl $0x2000e000, 0x304(%edi)
    leal 0x100(%esi), %eax
    movl %eax, 0xfec00110
    movb $0, 0xfec00115
    movb $0x11, 0xfec0011b
    pushl $delay
    pushl $0
    pushl $0
    call *sleep
    cmpw $15, 0xfec00116
    jne failed
    movw $8, 0xfec00116
    cmpw $7, 0xfec00116
    jne failed
    pushl %edi
    call *free
    cmpl %esp, %ebp
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    ud2
delay: .quad -200000
base: .long 0
size: .long 4097
info: .zero 28
message: .asciz "PASS portable devices\n"
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
sleep: .long 0x80000063
contiguous_ex: .long 0x800000a6
valid: .long 0x800000ae
protection: .long 0x800000b3
allocation_size: .long 0x800000b4
contiguous: .long 0x800000a5
free: .long 0x800000ab
physical: .long 0x800000ad
allocate: .long 0x800000b8
release: .long 0x800000c7
query: .long 0x800000d9
.long 0
.org 0x2000
