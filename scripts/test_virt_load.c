/* SPDX-License-Identifier: BSD-2-Clause */
/* Small AArch64 test on ordinary local arrays, with end sentinels. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

extern void fill_words(void *, void *, uint64_t);
extern uintptr_t check_words(void *, void *, uint64_t);

int main(void)
{
    static uint64_t buffer[1538];
    uint64_t *start = buffer + 1;
    for (unsigned pass = 0; pass < 2; ++pass) {
        uint64_t mask = UINT64_C(0xa55af00f3cc3c33c);
        if (pass) mask = ~mask;
        for (unsigned n = 1; n <= 1536; n = n == 1 ? 512 : n + 512) {
            start[n] = UINT64_MAX;
            fill_words(start, start + n, mask);
            assert(!buffer[0] && start[n] == UINT64_MAX);
            assert(!check_words(start, start + n, mask));
            for (unsigned i = 0; i < n; ++i) {
                assert(start[i] == ((uintptr_t)&start[i] ^ mask));
                start[i] ^= (uint64_t)1 << (i & 63);
                assert(check_words(start, start + n, mask) == (uintptr_t)&start[i]);
                start[i] ^= (uint64_t)1 << (i & 63);
            }
            assert(!check_words(start, start + n, mask));
        }
    }
    puts("AArch64 load loops passed 6146 single-bit changes and boundary checks.");
    return 0;
}
