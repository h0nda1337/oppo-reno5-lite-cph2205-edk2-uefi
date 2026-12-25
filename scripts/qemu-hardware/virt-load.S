/* SPDX-License-Identifier: BSD-2-Clause
 * AArch64 PID 1 allocation test. All callers pass a nonempty multiple of eight.
 * x0 = start, x1 = exclusive end, x2 = mask.
 */
.text
.p2align 4
.global fill_words
.type fill_words, %function
fill_words:
1:
    eor x3, x0, x2
.global load_test_store
load_test_store:
    str x3, [x0], #8
    cmp x0, x1
    b.lo 1b
    ret
.size fill_words, . - fill_words

.p2align 4
.global check_words
.type check_words, %function
check_words:
1:
    eor x3, x0, x2
.global load_test_read
load_test_read:
    ldr x4, [x0], #8
    cmp x4, x3
    b.ne 2f
    cmp x0, x1
    b.lo 1b
    mov x0, #0
    ret
2:
    sub x0, x0, #8
    ret
.size check_words, . - check_words
.section .note.GNU-stack,"",%progbits
