/* SPDX-License-Identifier: BSD-2-Clause */
/* Narrow Linux boot log filter shared by the diskless guest and readout. */
#define _GNU_SOURCE
#include "ram_trace.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

struct trace {
    uint64_t first, last;
    unsigned records, selected, bytes;
};

/* Only early kernel messages from the enumerated sources. Drop timestamps,
 * optional task prefixes and device dictionaries. Keep sequence numbers so
 * the host can require an immediately adjacent request and reservation. */
static const char *message_start(const char *p)
{
    static const char *const keys[] = {
        "memblock_virt_alloc_try_nid_raw:", "memblock_virt_alloc_try_nid_nopanic:",
        "memblock_virt_alloc_try_nid:", "memblock_add:", "memblock_reserve:", "memblock_free:",
        "memblock_free_early:", "memblock_free_late:", "memblock_remove:", "memblock_mark_nomap:",
        "memory-ssmr: resource base=", "trusted_mem ssmr: assigned reserved memory node ",
        "OF: reserved mem: allocated memory for '", "OF: reserved mem: failed to allocate memory for ",
        "OF: reserved mem: OVERLAP DETECTED!", "[SCP] scp_reserve_memory_ioremap is called, ",
        "cma: Reserved ", "Reserved memory: created CMA memory pool at ",
        "Memory: ", "Memory policy: ", "swiotlb: mapped ", "software IO TLB: mapped ",
        "memblock_alloc_try_nid:", "memblock_phys_alloc_range:", "memblock_phys_alloc_try_nid:",
    };
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '(') {
        p++;
        if (!isdigit((unsigned char)*p)) return NULL;
        while (isdigit((unsigned char)*p)) p++;
        if (*p != ')') return NULL;
        p++;
    }
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '[' && isdigit((unsigned char)p[1])) {
        const char *end = strchr(p, ']');
        if (!end || end - p > 64 || !memchr(p, ':', (size_t)(end - p))) return NULL;
        p = end + 1;
    }
    while (*p == ' ' || *p == '\t') p++;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (!strncmp(p, keys[i], strlen(keys[i]))) return p;
    return NULL;
}

static int number(const char **cursor, uint64_t *value)
{
    const char *p = *cursor;
    char *end;
    if (!isdigit((unsigned char)*p)) return -1;
    errno = 0;
    *value = strtoull(p, &end, 10);
    if (errno || *end != ',') return -1;
    *cursor = end + 1;
    return 0;
}

static int feed_record(struct trace *t, FILE *out, const char *line)
{
    uint64_t priority, sequence, usec;
    if (number(&line, &priority) || number(&line, &sequence) || number(&line, &usec) ||
        priority > 191 || sequence == UINT64_MAX || (t->records && sequence != t->last + 1))
        return -1;
    const char *end = strchr(line, ';');
    if (!end || end == line || end - line > 128 || (*line != '-' && *line != 'c')) return -1;
    if (!t->records) t->first = sequence;
    t->last = sequence;
    t->records++;
    if (priority > 7) return 0;
    if (!strchr(end, '\n')) return -1;
    const char *msg = message_start(end + 1);
    if (!msg) return 0;
    size_t length = strcspn(msg, "\r\n");
    if (length > 512) return -1;
    /* A symbol name is sufficient. Drop any instruction offset and extent. */
    const char *offset = strstr(msg, "+0x");
    if (offset && (size_t)(offset - msg) < length) length = (size_t)(offset - msg);
    if (t->bytes + length + 32 > RAM_TRACE_MAX - 128) return -1;
    int written = fprintf(out, "%" PRIu64 " %.*s\n", sequence, (int)length, msg);
    if (written < 0) return -1;
    t->bytes += (unsigned)written;
    t->selected++;
    return 0;
}

int collect_ram_trace(FILE *out)
{
    struct trace t = {0};
    struct stat st;
    char line[16384];
    int result = -1;
    const dev_t id = makedev(1, 11);
    if (getpid() != 1 || !out) return -1;
    if (mknod("/dev/kmsg", S_IFCHR | 0600, id) && errno != EEXIST) return -1;
    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !S_ISCHR(st.st_mode) || st.st_rdev != id) goto done;
    if (fputs("RAMTRACE 1\n", out) < 0) goto done;
    for (unsigned i = 0; i < 131072; ++i) {
        ssize_t size = read(fd, line, sizeof(line)-1);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && errno == EAGAIN) {
            if (t.selected && fprintf(out, "END %" PRIu64 " %" PRIu64 " %u\n",
                                      t.first, t.last, t.selected) > 0 && !fflush(out))
                result = 0;
            break;
        }
        if (size <= 0 || memchr(line, '\0', (size_t)size)) break;
        line[size] = 0;
        if (feed_record(&t, out, line)) break;
    }
done:
    close(fd);
    return result;
}
