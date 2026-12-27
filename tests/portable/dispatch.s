# SPDX-License-Identifier: MIT
# The common path runs on both runners. Assemble with --defsym native=1
# to include Windows-only capture, debugger and status checks.
.include "xbe.inc"
.ifdef native
    int3
    movl %esp, expected
    movl $0x76543210, %eax
    pushl $capture
    call *capture_context
captured:
    cmpl $0x10007, capture
    jne failed
    cmpl $0x76543210, capture+0x21c
    jne failed
    cmpl $captured, capture+0x224
    jne failed
    movl expected, %edx
    cmpl %edx, capture+0x230
    jne failed
.endif
    pushl $handle
    pushl %fs:0
    movl %esp, %fs:0
    pushl $search
    pushl %fs:0
    movl %esp, %fs:0
    movl %esp, expected
    movl %esp, %ebp
    pushl $record
    call *raise_exception
resumed:
    cmpl $2, visits
    jne failed
.ifdef native
    movl $0, visits
    movl $ex_resumed, continuation
    pushl $record
    call *ex_raise
ex_resumed:
    cmpl $2, visits
    jne failed
    movl $0, visits
    movl $status_resumed, continuation
    pushl $0xe0001235
    call *raise_status
status_resumed:
    cmpl $2, visits
    jne failed
    movl $0, visits
    movl $ex_status_resumed, continuation
    pushl $0xe0001235
    call *ex_status
ex_status_resumed:
    cmpl $2, visits
    jne failed
.endif
    cmpl %esp, expected
    jne failed
    cmpl %esp, %fs:0
    jne failed
    movl 8(%esp), %eax
    movl %eax, %fs:0
    addl $16, %esp
    pushl $message
    jmp finish
failed:
    pushl $error
finish:
    call *debug
    addl $4, %esp
    pushl $2
    call *exit
search:
    incl visits
    movl $1, %eax
    ret
handle:
    cmpl $1, visits
    jne failed
    movl 4(%esp), %eax
    movl continuation, %edx
    cmpl %edx, 12(%eax)
    jne failed
.ifdef native
    cmpl $status_resumed, %edx
    jb explicit_record
    cmpl $0xe0001235, (%eax)
    jne failed
    cmpl $0, 16(%eax)
    jne failed
    jmp context
.endif
explicit_record:
    cmpl $0xe0001234, (%eax)
    jne failed
    cmpl $2, 16(%eax)
    jne failed
    cmpl $777, 20(%eax)
    jne failed
    cmpl $888, 24(%eax)
    jne failed
context:
    movl 12(%esp), %eax
    cmpl %edx, 0xb8(%eax)
    jne failed
    movl expected, %edx
    cmpl %edx, 0xb4(%eax)
    jne failed
    cmpl %edx, 0xc4(%eax)
    jne failed
    incl visits
    xorl %eax, %eax
    ret
.balign 4
continuation: .long resumed
expected: .long 0
visits: .long 0
record: .long 0xe0001234, 0, 0, 0, 2, 777, 888
.zero 52
capture: .zero 0x300
message: .asciz "PASS portable dispatch\n"
error: .asciz "FAIL portable dispatch\n"
.org 0x1f00
raise_exception: .long 0x8000012e
.ifdef native
capture_context: .long 0x80000109
raise_status: .long 0x8000012f
ex_raise: .long 0x8000001a
ex_status: .long 0x8000001b
.endif
debug: .long 0x80000008
exit: .long 0x80000031
.long 0
.org 0x2000
