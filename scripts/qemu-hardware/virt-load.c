/* SPDX-License-Identifier: BSD-2-Clause */
/* Linux PID 1 for a private anonymous allocation on the synthetic QEMU board. */
#include "virt-report.h"

#ifndef __aarch64__
#error Only the AArch64 guest can run this experiment
#endif
#include "virt-load-state.h"
#ifdef OPPO_VIRT_PFNS
#include "virt-load-pfns.h"
#else
#define report_pfns(out, pass) 0
#endif

static int exercise(FILE *out)
{
    struct counters s;
    const size_t bytes = MAX_BYTES;
    memset(resident, 0xff, sizeof resident);
    if (usage(out, "BEFORE", &s) || s.total < 4000000 || s.total > 4050000 ||
        s.swap || s.cma != 65536 || s.free < (bytes + 256 * MIB) / KIB)
        return 1;
    unsigned char *base = mmap((void *)(uintptr_t)HINT, bytes, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base == MAP_FAILED)
        return 2;
    int error = 3;
    if ((uintptr_t)base != HINT || residency(out, base, bytes, 0) || report_pfns(out, 0))
        goto cleanup;
    /* No user pages are requested from a particular physical range. */
    if (madvise(base, bytes, MADV_NOHUGEPAGE) && errno != EINVAL)
        goto cleanup;
    for (unsigned pass = 1; pass <= 2; ++pass) {
        uint64_t mask = pass == 1 ? MASK : ~MASK;
        fill_words(base, base + bytes, mask);
        if (check_words(base, base + bytes, mask)) {
            error = 4;
            goto cleanup;
        }
        fprintf(out, "PASS %u %zu\n", pass, bytes / 8);
        if (residency(out, base, bytes, pass) || report_pfns(out, pass) ||
            usage(out, pass == 1 ? "FILLED" : "VERIFIED", &s)) {
            error = 5;
            goto cleanup;
        }
    }
    error = 0;
cleanup:
    if (munmap(base, bytes))
        return 6;
    if (error)
        return error;
    if (mincore(base, bytes, resident) != -1 || errno != ENOMEM)
        return 7;
    if (report_pfns(out, 3) || usage(out, "RELEASED", &s))
        return 8;
    for (unsigned i = 1; i <= 10; ++i) {
        char label[16];
        snprintf(label, sizeof label, "AFTER%u", i);
        if (sleep(1) || usage(out, label, &s))
            return 9;
    }
    return 0;
}

int main(void)
{
    if (getpid() != 1)
        return 1;
    if (mount("proc", "/proc", "proc", FLAGS, NULL) ||
        mount("sysfs", "/sys", "sysfs", FLAGS, NULL) ||
        mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID | MS_NOEXEC, NULL) ||
        !virtual_board())
        goto stop;
#ifdef OPPO_VIRT_PFNS
    if (mount("debugfs", "/sys/kernel/debug", "debugfs", FLAGS, NULL))
        goto stop;
    /* Account for the larger report buffer before the first free count. */
    memset(output, 1, sizeof output);
#endif
    FILE *out = fmemopen(output, sizeof output, "w");
    if (!out)
        goto stop;
#ifdef OPPO_VIRT_PFNS
    if (page_info(out)) {
        fclose(out);
        goto stop;
    }
    fputs("END 0\n", out);
#endif
    fprintf(out, "LOAD %"PRIu64"\n", MAX_BYTES / KIB);
    int error = exercise(out);
    fprintf(out, "END %d\n", error);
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
