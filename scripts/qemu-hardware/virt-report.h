/* SPDX-License-Identifier: BSD-2-Clause
 * PID 1 helpers for synthetic QEMU boots only.
 */
#ifndef OPPO_VIRT_REPORT_H
#define OPPO_VIRT_REPORT_H
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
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

#define STEP 4096ull
#define FB_AT (4352 * 1200)
#define MAX_LEN (2U << 20)
#define FLAGS (MS_NOSUID | MS_NOEXEC | MS_RDONLY | MS_NODEV)
#ifndef OPPO_VIRT_SERIAL_ONLY
static char output[MAX_LEN];

/* Fail closed before memory checks or framebuffer access on a different platform. */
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
#endif

#endif
