// Inside SetRotation, ESI is the view, EBP is zero, and ZF means reset.
.intel_syntax noprefix
.text
.global entry
entry:
    lea ecx, [esi + 0x2d0]      // angle, horizontal flip, vertical flip
    jne select_component
    mov eax, [ecx]
    or eax, [ecx + 4]
    or eax, [ecx + 8]
    jz finish
    mov [ecx], ebp
    mov [ecx + 4], ebp
    mov [ecx + 8], ebp
    jmp rebuild

select_component:
    test al, 1
    jz select_flip
    mov eax, [esp + 0x10]
    mov [ecx], eax
    jmp rebuild

select_flip:
    test al, 2
    jz vertical
    mov edx, [esp + 0x14]
    lea eax, [ecx + 4]
    jmp set_flip
vertical:
    test al, 4
    jz finish
    mov edx, [esp + 0x18]
    lea eax, [ecx + 8]
set_flip:
    cmp [eax], edx
    je rebuild
    mov [eax], edx
    // A screen reflection takes R(angle) to R(-angle) on either axis.
    neg dword ptr [ecx]
    push dword ptr [ecx]
    lea ecx, [esi + 0x1e8]      // native angle control
    call display_angle
    jmp rebuild
