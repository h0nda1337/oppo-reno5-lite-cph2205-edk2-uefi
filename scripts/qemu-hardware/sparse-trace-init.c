/* SPDX-License-Identifier: BSD-2-Clause */
/* Diskless QEMU only. No recovery/USB code or disk access. */
#include "../ram_trace.h"
#include <stdio.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>

static int show(const char *path)
{
    FILE *in = fopen(path, "r");
    if (!in) return -1;
    char line[512];
    while (fgets(line, sizeof(line), in)) fputs(line, stdout);
    int fail = ferror(in);
    fclose(in);
    return fail ? -1 : 0;
}

int main(void)
{
    if (getpid() != 1) return 2;
    int bad = mount("proc", "/proc", "proc", MS_RDONLY | MS_NOSUID | MS_NODEV, NULL);
    bad |= mount("sysfs", "/sys", "sysfs", MS_RDONLY | MS_NOSUID | MS_NODEV, NULL);
    puts("SPARSE GUEST BEGIN");
    bad |= collect_ram_trace(stdout);
    puts("GUEST ONLINE");
    bad |= show("/sys/devices/system/cpu/online");
    puts("GUEST IOMEM");
    bad |= show("/proc/iomem");
    puts("GUEST MEMORY");
    bad |= show("/proc/meminfo");
    puts(bad ? "SPARSE GUEST FAIL" : "SPARSE GUEST PASS");
    fflush(stdout);
    reboot(RB_POWER_OFF);
    for (;;) pause();
}
