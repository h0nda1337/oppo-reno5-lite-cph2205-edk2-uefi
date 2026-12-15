/* SPDX-License-Identifier: BSD-2-Clause */
/* Diskless QEMU PID 1. Observe allocation and automatic probe/remove cleanup. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#include <unistd.h>

static void fail(const char *what)
{
    perror(what);
    exit(1);
}

static void insert(const char *path, const char *parameters)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0 || syscall(SYS_finit_module, fd, parameters, 0) || close(fd))
        fail("FAIL inserting test module");
}

static void unload(const char *module)
{
    if (syscall(SYS_delete_module, module, O_NONBLOCK))
        fail("FAIL unloading test module");
}

static void snapshot(unsigned round, const char *step)
{
    FILE *info = fopen("/proc/meminfo", "r");
    char line[160];
    unsigned long total = 0, cma = 0, available = 0;
    int fields = 0;
    if (!info)
        fail("FAIL opening counters");
    while (fgets(line, sizeof(line), info)) {
        fields += sscanf(line, "MemTotal: %lu kB", &total) == 1;
        fields += sscanf(line, "CmaTotal: %lu kB", &cma) == 1;
        fields += sscanf(line, "CmaFree: %lu kB", &available) == 1;
    }
    if (ferror(info) || fclose(info) || fields != 3 || total < cma || cma < available || !cma) {
        errno = EINVAL;
        fail("FAIL reading counters");
    }
    printf("CYCLE STEP %u %s total=%lu cma=%lu free=%lu\n", round, step, total, cma, available);
    fflush(stdout);
}

int main(void)
{
    if (getpid() != 1 || mount("proc", "/proc", "proc", 0, NULL))
        fail("FAIL starting virtual cycle");
    for (unsigned i = 1; i <= 3; ++i) {
        snapshot(i, "before");
        insert("/lab_cma_cycle.ko", i == 3 ? "whole=1" : "");
        insert("/ram_owner_observer.ko", "");
        snapshot(i, "loaded");
        unload("ram_owner_observer");
        unload("lab_cma_cycle");
        snapshot(i, "after");
    }
    if (umount("/proc"))
        fail("FAIL unmounting counters");
    execl("/memory-init", "/memory-init", (char *)NULL);
    fail("FAIL starting memory reporter");
    return 1;
}
