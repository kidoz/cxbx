# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl %esp, %ebp
    pushl $0x74736554
    pushl $1025
    call *pool
    testl %eax, %eax
    je failed
    movl %eax, %edi
    pushl %edi
    call *pool_size
    cmpl $1025, %eax
    jne failed
    pushl %edi
    call *free_pool
    pushl $0
    pushl $8192
    call *stack
    testl %eax, %eax
    je failed
    movl %eax, %edi
    subl $12288, %eax
    pushl %eax
    call *valid
    testb %al, %al
    jne failed
    leal -8192(%edi), %esi
    pushl %esi
    call *valid
    testb %al, %al
    je failed
    pushl %esi
    pushl %edi
    call *free_stack

    # Reserve two pages. Only the second may be accessed after commit.
    pushl $4
    pushl $0x2000
    pushl $length
    pushl $0
    pushl $base
    call *allocate
    testl %eax, %eax
    jne failed
    movl base, %edi
    addl $4096, %edi
    movl %edi, page
    call commit_page
    movl $123, (%edi)
    pushl $info
    pushl base
    call *query
    testl %eax, %eax
    jne failed
    cmpl $4096, info+12
    jne failed
    cmpl $0x2000, info+16
    jne failed
    pushl $old
    pushl $2
    pushl $size
    pushl $base
    call *protect
    cmpl $0xc000002d, %eax
    jne failed
    pushl $old
    pushl $2
    pushl $size
    pushl $page
    call *protect
    testl %eax, %eax
    jne failed
    cmpl $4, old
    jne failed
    pushl $0
    pushl size
    pushl page
    call *pin
    call decommit_page
    testl %eax, %eax
    je failed
    pushl $1
    pushl size
    pushl page
    call *pin
    call decommit_page
    testl %eax, %eax
    jne failed
    call commit_page
    cmpl $0, (%edi)
    jne failed
    movl $0, length
    pushl $0x8000
    pushl $length
    pushl $base
    call *free
    testl %eax, %eax
    jne failed
    cmpl $8192, length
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
commit_page:
    pushl $4
    pushl $0x1000
    pushl $size
    pushl $0
    pushl $page
    call *allocate
    testl %eax, %eax
    jne failed
    ret
decommit_page:
    pushl $0x4000
    pushl $size
    pushl $page
    call *free
    ret
.balign 4
length: .long 8192
size: .long 4096
base: .long 0
page: .long 0
old: .long 0
info: .zero 28
message: .asciz "PASS portable virtual\n"
.org 0x1f00
debug: .long 0x80000008
pool: .long 0x8000000f
free_pool: .long 0x80000011
pool_size: .long 0x80000017
exit: .long 0x80000031
stack: .long 0x800000a9
free_stack: .long 0x800000aa
valid: .long 0x800000ae
pin: .long 0x800000af
allocate: .long 0x800000b8
free: .long 0x800000c7
protect: .long 0x800000cc
query: .long 0x800000d9
.long 0
.org 0x2000
