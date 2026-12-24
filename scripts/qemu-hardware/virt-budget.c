/* SPDX-License-Identifier: BSD-2-Clause */
/* Serial accounting for the direct Linux simulation on QEMU virt only. */
#include "virt-direct.h"
#include "virt-page-info.h"

int main(void)
{
    if (!direct_guest())
        return 1;
    if (klogctl(8, NULL, 1))
        finish_guest(1);
    puts("VIRT BUDGET");
    finish_guest(page_info(stdout));
}
