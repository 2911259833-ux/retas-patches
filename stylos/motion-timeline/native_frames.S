.text
.globl _timeline_frame_dispatch
_timeline_frame_dispatch:
    pushal
    pushl %ebp
    call _timeline_native_frame
    addl $4, %esp
    testl %eax, %eax
    popal
    jnz 1f
    movl -0x24(%ebp), %edx
    movl -0x18(%ebp), %eax
    jmp *_timeline_resolve_slot
1:  jmp *_timeline_presented
