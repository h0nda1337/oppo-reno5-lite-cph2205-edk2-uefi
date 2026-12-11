/* SPDX-License-Identifier: BSD-2-Clause */
/* PID 1 for a diskless ARM64 test guest. */
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/utsname.h>
#include <unistd.h>

#define TEST_POOL "/sys/firmware/devicetree/base/reserved-memory/test-pool@140000000"
#define MOUNT_FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)

static void stop(const char *message)
{
    puts(message);
    fflush(stdout);
    reboot(RB_POWER_OFF);
    for (;;) {
        pause();
    }
}

int main(void)
{
    struct utsname kernel;
    unsigned long long total = 0, cma = 0;
    int have_cma = 0;
    char line[256];

    if (getpid() != 1) {
        return 1;
    }
    if (mount("proc", "/proc", "proc", MOUNT_FLAGS, NULL) ||
        mount("sysfs", "/sys", "sysfs", MOUNT_FLAGS, NULL)) {
        stop("FAIL OS memory filesystems");
    }
    if (uname(&kernel) || strcmp(kernel.machine, "aarch64") ||
        access("/sys/firmware/efi", F_OK) || access("/sys/firmware/devicetree/base", F_OK)) {
        stop("FAIL ARM64 EFI device tree boot");
    }

    FILE *info = fopen("/proc/meminfo", "r");
    if (!info) {
        stop("FAIL meminfo");
    }
    while (fgets(line, sizeof line, info)) {
        unsigned long long value;
        if (sscanf(line, "MemTotal: %llu kB", &value) == 1) {
            total = value;
        }
        if (sscanf(line, "CmaTotal: %llu kB", &value) == 1) {
            cma = value;
            have_cma = 1;
        }
    }
    if (ferror(info) || !total || !have_cma || cma > total) {
        stop("FAIL memory counters");
    }
    fclose(info);

    const char *policy = "baseline";
    if (access(TEST_POOL, F_OK) == 0) {
        int reusable = access(TEST_POOL "/reusable", F_OK) == 0;
        int no_map = access(TEST_POOL "/no-map", F_OK) == 0;
        if (reusable == no_map) {
            stop("FAIL invalid test pool properties");
        }
        policy = reusable ? "reusable" : "reserved";
    }
    printf("OS MEMORY kernel=%s arch=%s page=%ld policy=%s total_kib=%llu cma_kib=%llu\n",
           kernel.release, kernel.machine, sysconf(_SC_PAGESIZE), policy, total, cma);
    stop("PASS Linux ARM64 EFI memory");
}
