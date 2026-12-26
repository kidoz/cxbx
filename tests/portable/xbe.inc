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
.ifdef with_tls
.long tls_directory
.endif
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
