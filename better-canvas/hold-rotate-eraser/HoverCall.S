    .text
    .globl _hover_call
_hover_call:
    # The original site selected the hover receiver from ESI.
    movl %esi, %ecx
    jmp "@handle_canvas_hover@16"
