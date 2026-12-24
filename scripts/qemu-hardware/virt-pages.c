/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * PID 1 for the synthetic QEMU boot. No Android packaging, raw disks or
 * physical memory interface. Read bookkeeping via procfs and debugfs.
 */
#include "virt-report.h"
#include <linux/kernel-page-flags.h>

#define BASE 0x40000000ull
#define END  0x1c0000000ull
#define BLOCK 2048u
/* Internal flag in linux-headers-6.12.117+deb13-common/include/linux/kernel-page-flags.h. */
#define RESERVED_BIT 32

static int copy_file(FILE *out, const char *name)
{
    FILE *in = fopen(name, "r");
    if (!in)
        return -1;
    fprintf(out, "FILE %s\n", name);
    char line[1024];
    while (fgets(line, sizeof line, in)) {
        if (!strcmp(name, "/proc/meminfo") && strncmp(line, "MemTotal:", 9) &&
            strncmp(line, "CmaTotal:", 9))
            continue;
        if (!strcmp(name, "/proc/iomem") && !strstr(line, " : Kernel "))
            continue;
        fputs(line, out);
    }
    int failed = ferror(in);
    fclose(in);
    return failed ? -1 : 0;
}

static int log_lines(FILE *out)
{
    int cap = klogctl(10, NULL, 0);
    if (cap < 1 || cap > 16 * 1024 * 1024)
        return -1;
    char *text = malloc(cap + 1);
    if (!text)
        return -1;
    int len = klogctl(3, text, cap);
    if (len < 1 || len > cap) {
        free(text);
        return -1;
    }
    text[len] = 0;
    fputs("LOG\n", out);
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        if (strstr(line, "efi: ") || strstr(line, "Memory: ") ||
            strstr(line, "software IO TLB: mapped") || strstr(line, "Freeing ") ||
            strstr(line, "cma: Reserved") || strstr(line, "memblock_"))
            fprintf(out, "%s\n", line);
    }
    free(text);
    return 0;
}

/* Report contiguous runs of metadata. Never read the backing page. */
static int summarize_pages(FILE *out)
{
    int fd = open("/proc/kpageflags", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    const uint64_t mask = (1ull << RESERVED_BIT) | (1ull << KPF_NOPAGE) | (1ull << KPF_OFFLINE);
    uint64_t buffer[BLOCK], last = UINT64_MAX;
    unsigned long long start = BASE;
    fputs("PFN\n", out);
    for (unsigned long long addr = BASE; addr < END; addr += STEP * BLOCK) {
        if (pread(fd, buffer, sizeof buffer, (off_t)(addr / STEP * 8)) != (ssize_t)sizeof buffer) {
            close(fd);
            return -1;
        }
        for (unsigned i = 0; i < BLOCK; ++i) {
            uint64_t flags = buffer[i] & mask;
            unsigned long long at = addr + i * STEP;
            if (flags != last) {
                if (at != BASE)
                    fprintf(out, "%llx %llx %llx\n", start, at, (unsigned long long)last);
                start = at;
                last = flags;
            }
        }
    }
    fprintf(out, "%llx %llx %llx\n", start, END, (unsigned long long)last);
    close(fd);
    return 0;
}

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
    int failed = log_lines(out) || copy_file(out, "/proc/meminfo") ||
        copy_file(out, "/proc/iomem") ||
        copy_file(out, "/sys/kernel/debug/memblock/memory") ||
        copy_file(out, "/sys/kernel/debug/memblock/reserved") || summarize_pages(out);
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
