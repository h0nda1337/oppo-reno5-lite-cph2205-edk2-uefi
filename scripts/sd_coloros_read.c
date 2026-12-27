// SPDX-License-Identifier: BSD-2-Clause
// ColorOS file read reference. Only stdout receives the results.
// Build on Linux with aarch64-linux-gnu-gcc -static -O2 -o sd-read sd_coloros_read.c
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_REQUESTS 16384u
#define MAX_KIB 1048576u

static uint64_t elapsed[MAX_REQUESTS];
static uint32_t offsets[MAX_REQUESTS];

static uint64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts)) {
        perror("clock");
        exit(1);
    }
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static int64_t read_bytes(void)
{
    FILE *info = fopen("/proc/self/io", "r");
    int64_t n = -1;
    if (info) {
        char line[128];
        while (fgets(line, sizeof(line), info))
            if (sscanf(line, "read_bytes: %" SCNd64, &n) == 1)
                break;
        fclose(info);
    }
    return n;
}

// Only an observation of the mapping visible to the caller. There may be
// other caches below FUSE or restrictions on the reported residency.
static int resident_pages(int fd, off_t start, size_t length, long page)
{
    if (page <= 0 || start % page != 0)
        return -1;
    size_t n = (length + page - 1) / page;
    unsigned char *vec = calloc(n, 1);
    if (!vec)
        return -1;
    int count = -1;
    void *p = mmap(NULL, length, PROT_READ, MAP_PRIVATE, fd, start);
    if (p != MAP_FAILED) {
        if (!mincore(p, length, vec)) {
            count = 0;
            for (size_t i = 0; i < n; i++)
                count += vec[i] & 1;
        }
        munmap(p, length);
    }
    free(vec);
    return count;
}

static uint32_t next_value(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static void make_offsets(unsigned count, unsigned span, unsigned block, int random)
{
    uint32_t state = 0x22056779u;
    unsigned stride = span / count;
    for (unsigned i = 0; i < count; i++) {
        unsigned k = i * stride;
        if (random)
            k += (next_value(&state) % (stride / block)) * block;
        offsets[i] = k * 1024;
    }
    if (random)
        for (unsigned i = count - 1; i; i--) {
            unsigned j = next_value(&state) % (i + 1);
            uint32_t tmp = offsets[i];
            offsets[i] = offsets[j];
            offsets[j] = tmp;
        }
}

static unsigned number(const char *s)
{
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (!*s || *end || v > MAX_KIB || strspn(s, "0123456789") != strlen(s))
        exit(2);
    return (unsigned)v;
}

int main(int argc, char **argv)
{
    if (argc != 8) {
        fprintf(stderr, "Usage: sd-read file start_KiB span_KiB block_KiB count "
                "seq|rand buffered|direct|evict\n");
        return 2;
    }
    unsigned start = number(argv[2]), span = number(argv[3]);
    unsigned block = number(argv[4]), count = number(argv[5]);
    int random = !strcmp(argv[6], "rand"), direct = !strcmp(argv[7], "direct");
    int evict = !strcmp(argv[7], "evict");
    if (!count || count > MAX_REQUESTS || !block || block > 1024 ||
        start % 4 || block % 4 || span % count || (span / count) % block ||
        span / count < block || (!random && span / count != block) ||
        (!random && strcmp(argv[6], "seq")) ||
        (!direct && !evict && strcmp(argv[7], "buffered")))
        return 2;

    off_t base = (off_t)start * 1024;
    size_t length = (size_t)span * 1024, bytes = (size_t)block * 1024;
    struct stat st;
    if (lstat(argv[1], &st) || !S_ISREG(st.st_mode))
        return 2;
    int fd = open(argv[1], O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK |
                  (direct ? O_DIRECT : 0));
    if (fd < 0) {
        perror("open");
        return 1;
    }
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) ||
        st.st_size < base + (off_t)length)
        return 2;
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || (direct && !(flags & O_DIRECT)))
        return 1;
    long page = sysconf(_SC_PAGESIZE);
    void *mem;
    if (page <= 0 || posix_memalign(&mem, (size_t)page, bytes))
        return 1;
    unsigned char *buffer = mem;
    memset(buffer, 0, bytes);
    memset(elapsed, 0, sizeof(elapsed));
    make_offsets(count, span, block, random);
    int advice = random ? posix_fadvise(fd, base, length, POSIX_FADV_RANDOM) : 0;
    int dropped = evict ? posix_fadvise(fd, base, length, POSIX_FADV_DONTNEED) : 0;
    int before = resident_pages(fd, base, length, page);
    int64_t io0 = read_bytes();
    uint64_t hash = UINT64_C(14695981039346656037);
    uint64_t begin = now_ns();
    for (unsigned i = 0; i < count; i++) {
        uint64_t t0 = now_ns();
        ssize_t n = pread(fd, buffer, bytes, base + offsets[i]);
        uint64_t t1 = now_ns();
        if (n != (ssize_t)bytes) {
            if (n < 0)
                perror("pread");
            else
                fprintf(stderr, "short read: %zd\n", n);
            return 1;
        }
        elapsed[i] = t1 - t0;
        for (size_t j = 0; j < bytes; j++)
            hash = (hash ^ buffer[j]) * UINT64_C(1099511628211);
    }
    uint64_t wall = now_ns() - begin;
    int64_t io1 = read_bytes();
    int after = resident_pages(fd, base, length, page);
    free(mem);
    if (close(fd))
        return 1;
    printf("{\"size\":%" PRIdMAX ",\"start_kib\":%u,\"span_kib\":%u,"
           "\"block_kib\":%u,\"count\":%u,\"pattern\":\"%s\",\"mode\":\"%s\","
           "\"advice_errno\":%d,\"evict_errno\":%d,\"page\":%ld,"
           "\"resident_before\":%d,\"resident_after\":%d,\"read_bytes\":%" PRId64 ","
           "\"fnv64\":\"%016" PRIx64 "\",\"wall_ns\":%" PRIu64 ",\"request_ns\":[",
           (intmax_t)st.st_size, start, span, block, count, argv[6], argv[7],
           advice, dropped, page, before, after,
           io1 >= io0 && io0 >= 0 ? io1 - io0 : -1, hash, wall);
    for (unsigned i = 0; i < count; i++)
        printf("%s%" PRIu64, i ? "," : "", elapsed[i]);
    puts("]}");
    return 0;
}
