/* SPDX-License-Identifier: BSD-2-Clause */
/* PID 1 in the QEMU fixture. The measuring init handles poweroff. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef MEASURE_EFI_RESERVATION
int read_linux_efi_kib(unsigned long long *low, unsigned long long *high,
                       unsigned long long *reserved_kib);
#endif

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
    int observer_only = 0, measure_map = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "observer-only"))
            observer_only = 1;
        if (!strcmp(argv[i], "measure-map"))
            measure_map = 1;
    }
    if (measure_map) {
#ifdef MEASURE_EFI_RESERVATION
        unsigned long long low, high, reserved;
        if (read_linux_efi_kib(&low, &high, &reserved))
            puts("FAIL reading EFI map");
        else
            printf("EFI MAP RESERVED KIB %llu\n", reserved);
#else
        puts("FAIL EFI reservation reader not built");
#endif
        fflush(stdout);
    }
    if (!observer_only)
        load_module("/lab_cma_consumer.ko");
    load_module("/ram_owner_observer.ko");
    execl("/memory-init", "/memory-init", (char *)NULL);
    perror("FAIL starting memory reporter");
    return 1;
}
