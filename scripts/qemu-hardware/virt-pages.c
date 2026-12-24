/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * PID 1 for the synthetic QEMU boot. No Android packaging, raw disks or
 * physical memory interface. Read bookkeeping via procfs and debugfs.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <linux/kernel-page-flags.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/utsname.h>
#include <unistd.h>

#define BASE 0x40000000ull
#define END  0x1c0000000ull
#define STEP 4096ull
#define BLOCK 2048u
/* Internal flag in linux-headers-6.12.117+deb13-common/include/linux/kernel-page-flags.h. */
#define RESERVED_BIT 32
#define FB_AT (4352 * 1200)
#define MAX_LEN (2U << 20)
#define FLAGS (MS_NOSUID | MS_NOEXEC | MS_RDONLY | MS_NODEV)
static char output[MAX_LEN];

/* Fail closed before kpageflags or framebuffer access on a different platform. */
static int virtual_board(void)
{
    struct utsname u;
    unsigned char table[4096];
    if (uname(&u) || strcmp(u.machine, "aarch64") || strcmp(u.release, "6.12.117+deb13-arm64") ||
        sysconf(_SC_PAGESIZE) != STEP)
        return 0;
    FILE *in = fopen("/sys/firmware/acpi/tables/APIC", "rb");
    if (!in)
        return 0;
    size_t bytes = fread(table, 1, sizeof table, in);
    int ok = feof(in) && !ferror(in);
    fclose(in);
    if (!ok || bytes < 44 || memcmp(table, "APIC", 4))
        return 0;
    uint32_t length;
    memcpy(&length, table + 4, sizeof length);
    unsigned sum = 0, dist = 0, cpu = 0;
    for (size_t i = 0; i < bytes; ++i)
        sum += table[i];
    if ((sum & 255) || length != bytes)
        return 0;
    for (size_t i = 44; i < bytes; i += table[i + 1]) {
        if (bytes - i < 2 || table[i + 1] < 2 || bytes - i < table[i + 1])
            return 0;
        if (table[i] == 12) {
            uint64_t base;
            if (table[i + 1] < 16)
                return 0;
            memcpy(&base, table + i + 8, sizeof base);
            if (base != 0x08000000)
                return 0;
            ++dist;
        }
        if (table[i] == 11)
            ++cpu;
    }
    return dist == 1 && cpu == 8;
}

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

/* Host reads the synthetic framebuffer via QMP. Publish the marker last. */
static int send_report(uint32_t length)
{
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo v;
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    int result = -1;
    const size_t total = FB_AT + MAX_LEN + 32;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &f) || ioctl(fd, FBIOGET_VSCREENINFO, &v) ||
        v.xres != 1080 || v.yres != 2400 || v.bits_per_pixel != 32 || v.xoffset || v.yoffset ||
        f.line_length != 4352 || f.smem_len < total || f.smem_start != 0x76520000)
        goto done;
    int tty = open("/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (tty >= 0) {
        ioctl(tty, KDSETMODE, KD_GRAPHICS);
        close(tty);
    }
    void *p = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p != MAP_FAILED) {
        char *s = (char *)p + FB_AT;
        memcpy(s + 32, output, length);
        memcpy(s + 16, &length, sizeof length);
        __sync_synchronize();
        memcpy(s, "VIRT RAM REPORT!", 16);
        __sync_synchronize();
        result = munmap(p, total);
    }
done:
    close(fd);
    return result;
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
