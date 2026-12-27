# SPDX-License-Identifier: MIT
.include "xbe.inc"
    # 2^31 minutes after the Windows epoch. Converting via signed
    # 32-bit minutes used to turn this valid timestamp negative.
    pushl $ticks
    pushl $fields
    call *to_time
    testb %al, %al
    je failed
    cmpl $0, ticks
    jne failed
    cmpl $0x11e1a300, ticks+4
    jne failed
    pushl $decoded
    pushl $ticks
    call *from_time
    movl $fields, %esi
    movl $decoded, %edi
    movl $7, %ecx
    repe cmpsw
    jne failed
    movw $13, fields+2
    pushl $ticks
    pushl $fields
    call *to_time
    testb %al, %al
    jne failed
    cmpl $0x11e1a300, ticks+4
    jne failed

    # Raw buffers have no terminator. Leave odd trailing bytes untouched.
    pushl $3
    pushl $text
    pushl $converted
    call *wide_size
    testl %eax, %eax
    jne failed
    cmpl $6, converted
    jne failed
    pushl $3
    pushl $text
    pushl $converted
    pushl $5
    pushl $raw
    call *wide_n
    testl %eax, %eax
    jne failed
    cmpl $4, converted
    jne failed
    cmpl $65, raw
    jne failed
    cmpl $0x55555555, raw+4
    jne failed
    pushl $7
    pushl $non_ascii
    pushl $converted
    call *byte_size
    testl %eax, %eax
    jne failed
    cmpl $3, converted
    jne failed
    pushl $7
    pushl $non_ascii
    pushl $0
    pushl $4
    pushl $raw+4
    call *byte_n
    testl %eax, %eax
    jne failed
    cmpl $0x553f00ff, raw+4
    jne failed
    pushl $0
    pushl $0
    pushl $0
    call *byte_size
    cmpl $0xc000000d, %eax
    jne failed

    # Reject an oversized ANSI source before reading its data or changing
    # the output descriptor. The source is parameter two.
    pushl $0
    pushl $oversized
    pushl $wide
    call *to_wide
    cmpl $0xc00000f0, %eax
    jne failed
    cmpl $0, wide
    jne failed
    cmpl $0, wide+4
    jne failed

    # Counted input contains both a NUL and a byte above ASCII.
    pushl $1
    pushl $source
    pushl $wide
    call *to_wide
    testl %eax, %eax
    jne failed
    cmpl $0x00080006, wide
    jne failed
    movl wide+4, %esi
    cmpl $65, (%esi)
    jne failed
    cmpl $255, 4(%esi)
    jne failed
    pushl $0
    pushl $wide
    pushl $short_string
    call *to_bytes
    cmpl $0x80000005, %eax
    jne failed
    cmpl $0x00020001, short_string
    jne failed
    cmpl $0x55550041, small_buffer
    jne failed
    pushl $1
    pushl $wide
    pushl $narrow
    call *to_bytes
    testl %eax, %eax
    jne failed
    cmpl $0x00040003, narrow
    jne failed
    movl narrow+4, %esi
    cmpl $0x00ff0041, (%esi)
    jne failed
    pushl $narrow
    call *free_ansi
    pushl $wide
    call *free_unicode
    movl narrow, %eax
    orl narrow+4, %eax
    orl wide, %eax
    orl wide+4, %eax
    jne failed
    pushl $units
    pushl $wide
    call *init_unicode
    cmpl $0x00060004, wide
    jne failed
    pushl $0x8000001a
    call *dos_error
    cmpl $259, %eax
    jne failed

    pushl $lock
    call *init_lock
    pushl $lock
    call *enter
    pushl $lock
    call *try_enter
    testb %al, %al
    je failed
    cmpl $2, lock+20
    jne failed
    cmpl $1, lock+16
    jne failed
    pushl $lock
    call *leave
    cmpl $1, lock+20
    jne failed
    pushl $lock
    call *leave
    cmpl $-1, lock+16
    jne failed
    cmpl $0, lock+24
    jne failed

    # A two-byte commit crossing a page boundary must return both pages.
    pushl $4
    pushl $0x2000
    pushl $size
    pushl $0
    pushl $base
    call *allocate
    testl %eax, %eax
    jne failed
    movl base, %edi
    addl $4095, base
    movl $2, size
    pushl $4
    pushl $0x1000
    pushl $size
    pushl $0
    pushl $base
    call *allocate
    testl %eax, %eax
    jne failed
    cmpl %edi, base
    jne failed
    cmpl $8192, size
    jne failed
    addl $4095, base
    movl $2, size
    pushl $previous
    pushl $2
    pushl $size
    pushl $base
    call *protect
    testl %eax, %eax
    jne failed
    cmpl %edi, base
    jne failed
    cmpl $8192, size
    jne failed
    cmpl $4, previous
    jne failed
    movl $0, size
    pushl $0x8000
    pushl $size
    pushl $base
    call *release
    testl %eax, %eax
    jne failed
    pushl $message
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
failed:
    pushl $error
    call *debug
    ud2
.balign 4
fields: .short 5684, 1, 24, 2, 8, 0, 0, 0
ticks: .quad 0
decoded: .zero 16
oversized: .short 65534, 65535
.long text
source: .short 3, 3
.long text
text: .byte 65, 0, 255, 17
units: .short 65, 66, 0
.balign 4
short_string: .short 0, 2
.long small_buffer
converted: .long 0
raw: .long 0x55555555, 0x55555555
non_ascii: .short 255, 0, 256, 65
small_buffer: .long 0x55555555
wide: .quad 0
narrow: .quad 0
lock: .zero 28
base: .long 0
size: .long 8192
previous: .long 0
message: .asciz "PASS portable rtl\n"
error: .asciz "FAIL portable rtl\n"
.org 0x1f00
debug: .long 0x80000008
exit: .long 0x80000031
allocate: .long 0x800000b8
release: .long 0x800000c7
protect: .long 0x800000cc
to_time: .long 0x80000130
from_time: .long 0x80000131
to_wide: .long 0x80000104
enter: .long 0x80000115
free_ansi: .long 0x8000011e
free_unicode: .long 0x8000011f
init_unicode: .long 0x80000122
init_lock: .long 0x80000123
leave: .long 0x80000126
dos_error: .long 0x8000012d
try_enter: .long 0x80000132
to_bytes: .long 0x80000134
wide_n: .long 0x8000012b
wide_size: .long 0x8000012c
byte_n: .long 0x80000136
byte_size: .long 0x80000137
.long 0
.org 0x2000
