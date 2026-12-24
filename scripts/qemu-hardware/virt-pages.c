/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * PID 1 for the synthetic QEMU boot. No Android packaging, raw disks or
 * physical memory interface. Read bookkeeping via procfs and debugfs.
 */
#include "virt-page-info.h"

int main(void)
{
    if (getpid() != 1)
        return 1;
    if (mount("proc", "/proc", "proc", FLAGS, NULL) ||
        mount("sysfs", "/sys", "sysfs", FLAGS, NULL) ||
        mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID | MS_NOEXEC, NULL) ||
        !virtual_board() || mount("debugfs", "/sys/kernel/debug", "debugfs", FLAGS, NULL))
        goto stop;
    FILE *out = fmemopen(output, sizeof output, "w");
    if (!out)
        goto stop;
    int failed = page_info(out);
    fprintf(out, "END %d\n", failed);
    long len = ftell(out);
    int bad = ferror(out);
    if (!fclose(out) && !bad && len > 0 && (unsigned long)len < sizeof output &&
        !send_report((uint32_t)len))
        sleep(10);
stop:
    reboot(RB_AUTOBOOT);
    for (;;)
        pause();
}
