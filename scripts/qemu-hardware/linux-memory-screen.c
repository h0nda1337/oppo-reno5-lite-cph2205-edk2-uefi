/* SPDX-License-Identifier: BSD-2-Clause */
/* Render via the framebuffer device provided by the running Linux kernel. */
#include <Library/OppoRamReport.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

int show_linux_ram(const char *report)
{
    struct fb_fix_screeninfo fix;
    struct fb_var_screeninfo var;
    OPPO_FB_CONTEXT screen;
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    int result = -1;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fix) || ioctl(fd, FBIOGET_VSCREENINFO, &var) ||
        fix.type != FB_TYPE_PACKED_PIXELS || fix.visual != FB_VISUAL_TRUECOLOR ||
        var.bits_per_pixel != 32 || var.xres < 192 || var.yres < 128 ||
        var.xoffset || var.yoffset || var.nonstd || var.grayscale ||
        var.green.offset != 8 || var.green.length != 8 || var.green.msb_right ||
        var.red.length != 8 || var.blue.length != 8 || var.red.msb_right || var.blue.msb_right ||
        !((var.red.offset == 16 && var.blue.offset == 0) ||
          (var.red.offset == 0 && var.blue.offset == 16)))
        goto out;
#ifdef OPPO_LINUX_GRAIN_LAB
    if (var.xres != 1080 || var.yres != 2400 || fix.line_length != 4352 ||
        fix.smem_start != 0x76520000 || fix.smem_len < 10 * 1024 * 1024)
        goto out;
#endif
    size_t bytes = (uint64_t)fix.line_length * var.yres;
    if (!bytes || bytes > fix.smem_len || bytes > 256U * 1024 * 1024)
        goto out;
    void *pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED)
        goto out;
    OPPO_FB_LAYOUT layout = {var.xres, var.yres, fix.line_length,
                             var.red.offset, var.blue.offset, TRUE};
    if (OppoFbInitialize(&screen, pixels, bytes, &layout)) {
        int tty = open("/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (tty >= 0) {
            ioctl(tty, KDSETMODE, KD_GRAPHICS);
            close(tty);
        }
        OppoDrawRamReport(&screen, report);
        __sync_synchronize();
        result = 0;
    }
    munmap(pixels, bytes);
out:
    close(fd);
    return result;
}
