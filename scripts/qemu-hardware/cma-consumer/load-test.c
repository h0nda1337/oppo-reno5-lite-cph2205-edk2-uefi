/* SPDX-License-Identifier: BSD-2-Clause */
/* PID 1 in the QEMU fixture. The measuring init handles poweroff. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

static void load_module(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) {
        fputs("FAIL loading ", stderr);
        perror(path);
    }
    if (fd >= 0)
        close(fd);
}

int main(int argc, char **argv)
{
    /* AAVMF may append initrd=... after the explicit init arguments. */
    int observer_only = 0;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "observer-only"))
            observer_only = 1;
    if (!observer_only)
        load_module("/lab_cma_consumer.ko");
    load_module("/ram_owner_observer.ko");
    execl("/memory-init", "/memory-init", (char *)NULL);
    perror("FAIL starting memory reporter");
    return 1;
}
