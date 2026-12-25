// Fixed ARM entry points the generated trampolines call into. The per-site
// and per-number stubs themselves are emitted by loader.cpp.
.syntax unified
.arch armv6k
.arm
.text

// uint32_t ctr_call_on_stack(uint32_t fn, uint32_t stack_top, uint32_t arg)
.global ctr_call_on_stack
.type ctr_call_on_stack, %function
ctr_call_on_stack:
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
.global ctr_svc_common
.type ctr_svc_common, %function
ctr_svc_common:
    mrs     r4, cpsr
    mov     r1, sp              // SvcFrame*
    mov     r5, sp
    bic     sp, sp, #7
    bl      ctr_svc_dispatch
    mov     sp, r5
    msr     cpsr_f, r4
    pop     {r0-r12, lr}
    bx      lr

// void ctr_set_runfast(): sets FPSCR FZ and DN, VFP11 RunFast as the
// guest's own threads run. Exception enables are already clear.
.fpu vfpv2
.global ctr_set_runfast
.type ctr_set_runfast, %function
ctr_set_runfast:
    vmrs    r0, fpscr
    orr     r0, r0, #0x03000000
    vmsr    fpscr, r0
    bx      lr
