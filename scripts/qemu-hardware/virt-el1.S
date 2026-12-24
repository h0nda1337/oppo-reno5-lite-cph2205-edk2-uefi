/* SPDX-License-Identifier: BSD-2-Clause */
// QEMU virt, CPU0 at EL2. Hand control to the unchanged virtual LK marker at EL1h.
.text
.global _start
_start:
    mrs x9, CurrentEL
    cmp x9, #8
    b.ne 1f
    msr daifset, #15
    mov x9, #(1<<31)
    msr hcr_el2,x9
    mov x9, #3
    msr cnthctl_el2,x9
    msr cntvoff_el2,xzr
    msr cptr_el2,xzr
    mov x9, #9
    msr icc_sre_el2,x9
    isb
    mov x9,#1
    msr icc_sre_el1,x9
    mov x9,#0x3c5
    msr spsr_el2,x9
    mov x9,#0xfffc
    movk x9,#0x4006,lsl #16
    msr elr_el2,x9
    mov x9,xzr
    isb
    eret
1:  wfe
    b 1b
