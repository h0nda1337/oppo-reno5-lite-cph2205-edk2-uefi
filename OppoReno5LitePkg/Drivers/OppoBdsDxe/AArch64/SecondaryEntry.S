/* SPDX-License-Identifier: BSD-2-Clause */
/* PSCI CPU_ON context is a physical, cache-line-aligned mailbox.
 * The secondary needs neither a stack nor firmware services. */
.text
.p2align 6
.global OppoSecondaryEntry
OppoSecondaryEntry:
    mrs x1, mpidr_el1
    str x1, [x0]
    mrs x1, midr_el1
    str x1, [x0, #8]
    mrs x1, cntfrq_el0
    str x1, [x0, #16]
    mrs x2, cntpct_el0
    mov x3, #4096
1:  isb
    mrs x1, cntpct_el0
    cmp x1, x2
    b.hi 3f
    subs x3, x3, #1
    b.ne 1b
3:
    sub x1, x1, x2
    str x1, [x0, #24]
    ldr x1, [x0, #32]
    mvn x1, x1
    add x2, x0, #40
    stlr x1, [x2]
    dc cvac, x0
    dsb sy
    mov x0, #0x0002
    movk x0, #0x8400, lsl #16
    smc #0
2:  wfe
    b 2b

.global OppoLabSmc
OppoLabSmc:
    smc #0
    ret
