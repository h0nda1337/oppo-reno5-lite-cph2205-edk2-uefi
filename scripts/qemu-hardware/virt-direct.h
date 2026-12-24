/* SPDX-License-Identifier: BSD-2-Clause
 * Synthetic virt guests booted without firmware. Never part of the board media.
 */
#ifndef OPPO_VIRT_DIRECT_H
#define OPPO_VIRT_DIRECT_H

#define OPPO_VIRT_SERIAL_ONLY
#include "virt-report.h"

static int exact_string(const char *path, const char *wanted)
{
    char data[128];
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(data, 1, sizeof data, f);
    int ok = feof(f) && !ferror(f) && n == strlen(wanted) + 1 && !memcmp(data, wanted, n);
    fclose(f);
    return ok;
}

static int direct_guest(void)
{
    struct utsname u;
    return getpid() == 1 && !uname(&u) &&
        !strcmp(u.machine, "aarch64") && !strcmp(u.release, "6.12.117+deb13-arm64") &&
        sysconf(_SC_PAGESIZE) == STEP &&
        !mount("sysfs", "/sys", "sysfs", FLAGS, NULL) &&
        exact_string("/sys/firmware/devicetree/base/compatible", "linux,dummy-virt") &&
        exact_string("/sys/firmware/devicetree/base/chosen/oppo-lab,model", "VIRT ONLY 6144") &&
        !mount("proc", "/proc", "proc", FLAGS, NULL) &&
        !mount("debugfs", "/sys/kernel/debug", "debugfs", FLAGS, NULL);
}

static void finish_guest(int failed)
{
    printf("END %d\n", !!failed);
    fflush(stdout);
    reboot(RB_AUTOBOOT);
    for (;;)
        pause();
}
#endif
