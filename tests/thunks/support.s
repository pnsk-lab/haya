# Test implementations of the x86-64 external thunk ABI. The test checks
# register and stack behavior, not hardware mitigation effectiveness.
.text
.macro transfer reg
.globl __x86_indirect_thunk_\reg
.type __x86_indirect_thunk_\reg, @function
__x86_indirect_thunk_\reg:
    call 1f
    int3
1:  movq %\reg, (%rsp)
    ret
.endm
transfer rax
transfer r11

.globl __x86_return_thunk
.type __x86_return_thunk, @function
__x86_return_thunk:
    ret
.section .note.GNU-stack,"",@progbits
