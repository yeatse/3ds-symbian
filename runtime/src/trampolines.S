// Fixed ARM entry points the generated trampolines call into. The per-site
// and per-number stubs themselves are emitted by loader.cpp.
.syntax unified
.arch armv6k
.arm
.text

// uint32_t oot3d_call_on_stack(uint32_t fn, uint32_t stack_top, uint32_t arg)
.global oot3d_call_on_stack
.type oot3d_call_on_stack, %function
oot3d_call_on_stack:
    push    {r4, lr}
    mov     r4, sp
    mov     sp, r1
    mov     r12, r0
    mov     r0, r2
    blx     r12
    mov     sp, r4
    pop     {r4, pc}

// Entered from a per-number stub with the guest's r0-r12 and LR pushed and
// r0 = SVC number. Flags survive: the guest sees an SVC, not a call.
.global oot3d_svc_common
.type oot3d_svc_common, %function
oot3d_svc_common:
    mrs     r4, cpsr
    mov     r1, sp              // SvcFrame*
    mov     r5, sp
    bic     sp, sp, #7
    bl      oot3d_svc_dispatch
    mov     sp, r5
    msr     cpsr_f, r4
    pop     {r0-r12, lr}
    bx      lr

// Entered from a per-hook stub with the guest's r0-r12 and LR pushed and
// r0 = hook id. oot3d_hook_dispatch returns 0 when it handled the call
// (results in the frame), else the resume stub, parked below the frame.
// Flags are not preserved: hooks sit at function entries.
.global oot3d_hook_common
.type oot3d_hook_common, %function
oot3d_hook_common:
    mov     r1, sp              // HookFrame*
    mov     r5, sp
    bic     sp, sp, #7
    bl      oot3d_hook_dispatch
    mov     sp, r5
    cmp     r0, #0
    strne   r0, [sp, #-4]
    pop     {r0-r12, lr}
    bxeq    lr
    ldr     pc, [sp, #-60]
