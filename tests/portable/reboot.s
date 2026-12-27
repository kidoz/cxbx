# SPDX-License-Identifier: MIT
.include "xbe.inc"
    movl launch_data, %esi
    movl (%esi), %edi
    testl %edi, %edi
    jne restored
    pushl $8192
    call *allocate
    testl %eax, %eax
    je failed
    movl %eax, %edi
    movl %edi, (%esi)
    movl $0x1234, (%edi)
    pushl $1
    pushl $4096
    pushl %edi
    call *persist
    pushl $first
    jmp done
restored:
    cmpl $0x1234, (%edi)
    jne failed
    leal 4096(%edi), %eax
    pushl %eax
    call *valid
    testb %al, %al
    jne failed
    pushl $second
done:
    pushl $message
    call *debug
    addl $8, %esp
    pushl $2
    call *exit
failed:
    ud2
first: .asciz "cold"
second: .asciz "warm"
message: .asciz "PASS portable reboot %s\n"
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
launch_data: .long 0x800000a4
allocate: .long 0x800000a5
valid: .long 0x800000ae
persist: .long 0x800000b2
.long 0
.org 0x2000
