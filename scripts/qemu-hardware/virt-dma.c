/* SPDX-License-Identifier: BSD-2-Clause */
#include "virt-direct.h"
#include "virt-page-info.h"
#include <errno.h>
#include <sys/syscall.h>

static unsigned long nslabs(const char *key)
{
    char path[120];
    unsigned long value;
    snprintf(path, sizeof(path), "/sys/kernel/debug/swiotlb/io_tlb_%s", key);
    FILE *f = fopen(path, "r");
    if (!f || fscanf(f, "%lu", &value) != 1 || fclose(f))
        finish_guest(1);
    return value;
}

static void status(void)
{
    printf("POOL %lu %lu %lu\n", nslabs("nslabs"), nslabs("used"), nslabs("used_hiwater"));
}

int main(void)
{
    if (!direct_guest())
        return 1;
    puts("VIRT BUDGET");
    if (page_info(stdout))
        finish_guest(1);
    puts("PRESSURE");
    status();
    int fd = open("/lab_dma.ko", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        finish_guest(1);
    int ret = syscall(SYS_finit_module, fd, "", 0);
    int error = ret ? errno : 0;
    close(fd);
    printf("INIT %d\n", error);
    if (!ret && syscall(SYS_delete_module, "lab_dma", O_NONBLOCK))
        finish_guest(1);
    status();
    finish_guest(0);
}
