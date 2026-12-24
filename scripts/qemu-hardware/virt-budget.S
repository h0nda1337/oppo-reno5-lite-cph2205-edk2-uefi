/* SPDX-License-Identifier: BSD-2-Clause */
/* QEMU virt only. x0 and Image are addresses in the guest simulation. */
    .text
    .balign 8
    .globl _start
_start:
    msr daifset,#15
    ldr x0, tree
    mov x1, xzr
    mov x2, xzr
    mov x3, xzr
    ldr x4, kernel
    br x4
    .balign 8
tree: .quad 0x140000000
kernel: .quad 0x160000000
