/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise only the byte-stream writer from capture_init.c. Replace open()
 * with an in-memory fixture. Never run PID 1, access /tmp or configure USB. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <assert.h>
static int fixture_open(const char *name, int flags, ...);
#define open fixture_open
#define main unused_pid1
#include "capture_init.c"
#undef main
#undef open

static int fixture_open(const char *name, int flags, ...)
{
    assert(flags == (O_RDONLY | O_CLOEXEC));
    int fd = memfd_create("fixture", MFD_CLOEXEC);
    assert(fd >= 0);
    if (!strcmp(name, "/tmp/battery.txt")) {
        assert(write(fd, "82\n", 3) == 3);
    } else if (!strcmp(name, "/tmp/framebuffer.json")) {
        close(fd);
        return -1;
    } else {
        unsigned char buf[4096];
        for (size_t i = 0; i < sizeof(buf); ++i) buf[i] = (unsigned char)i;
        size_t count = !strcmp(name, "/tmp/ram-trace.txt") ? 256 : 3;
        while (count--) assert(write(fd, buf, sizeof(buf)) == sizeof(buf));
    }
    assert(lseek(fd, 0, SEEK_SET) == 0);
    return fd;
}

int main(void)
{
    if (getpid() == 1) return 2;
    deadline = seconds_now();
    if (send_snapshot(STDOUT_FILENO) != -1) return 3;
    deadline += 30;
    return send_snapshot(STDOUT_FILENO) ? 1 : 0;
}
