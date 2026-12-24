/* SPDX-License-Identifier: BSD-2-Clause */
/* Diskless QEMU virt only. PID 1 keeps one private mapping alive across
 * two independent module loads, including unwind and missing-pool cases.
 */
#include "virt-direct.h"
#include "virt-load-state.h"
#include "virt-load-pfns.h"
#include <sys/syscall.h>

static void load(const char *file, const char *args)
{
    int fd = open(file, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || syscall(SYS_finit_module, fd, args, 0) || close(fd))
        finish_guest(1);
}

static void unload(const char *name)
{
    if (syscall(SYS_delete_module, name, O_NONBLOCK))
        finish_guest(1);
}

static void borrow(unsigned round)
{
    printf("BORROW %u\n", round);
    fflush(stdout);
    load("/lab_cma_cycle.ko", round == 2 ||
         !access("/sys/firmware/devicetree/base/cma-binding-probe/oppo-lab,whole", F_OK)
         ? "whole=1" : "");
    load("/ram_owner_observer.ko", "");
    unload("ram_owner_observer");
}

static void release(unsigned round)
{
    printf("RETURN %u\n", round);
    fflush(stdout);
    unload("lab_cma_cycle");
}

static int vmstat(void)
{
    const char *names[] = {"pgmigrate_success", "pgmigrate_fail", "cma_alloc_success", "cma_alloc_fail"};
    uint64_t counters[4] = {0};
    unsigned seen = 0;
    FILE *f = fopen("/proc/vmstat", "r");
    if (!f)
        return -1;
    char line[160], key[64];
    uint64_t value;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%63s %"SCNu64, key, &value) != 2)
            continue;
        for (unsigned i = 0; i < 4; ++i) {
            if (!strcmp(key, names[i])) {
                if (seen & (1u << i)) {
                    fclose(f);
                    return -1;
                }
                seen |= 1u << i;
                counters[i] = value;
            }
        }
    }
    int bad = seen != 15 || ferror(f);
    if (fclose(f) || bad)
        return -1;
    printf("VMSTAT %"PRIu64" %"PRIu64" %"PRIu64" %"PRIu64"\n",
           counters[0], counters[1], counters[2], counters[3]);
    return 0;
}

static void snapshot(unsigned char *base, unsigned stage)
{
    struct counters s;
    unsigned phase = !stage ? 0 : stage == 6 ? 3 : 1;
    if (!stage)
        memset(resident, 0xff, sizeof resident);
    printf("SNAP %u\n", stage);
    if (phase == 3) {
        if (mincore(base, MAX_BYTES, resident) != -1 || errno != ENOMEM)
            finish_guest(1);
        puts("UNMAPPED");
    } else if (residency(stdout, base, MAX_BYTES, phase)) {
        finish_guest(1);
    }
    if (report_pfns(stdout, phase) || copy_file(stdout, "/proc/virt_cma_pages") ||
        usage(stdout, "COUNTS", &s) || vmstat() ||
        s.swap || s.cma != 475136 || s.total < 4400000 || s.total > 4450000 ||
        (!stage && s.free < MAX_BYTES / KIB + 512 * 1024))
        finish_guest(1);
    printf("DONE %u\n", stage);
    if (fflush(stdout) || ferror(stdout))
        finish_guest(1);
}

static void run_words(unsigned char *p, unsigned pass)
{
    const uint64_t mask = pass < 3 ? MASK : ~MASK;
    if (pass == 0 || pass == 3)
        fill_words(p, p + MAX_BYTES, mask);
    else if (check_words(p, p + MAX_BYTES, mask))
        finish_guest(1);
    printf("WORDS %u %"PRIu64"\n", pass, MAX_BYTES / 8);
    fflush(stdout);
}

int main(void)
{
    if (!direct_guest())
        return 1;
    puts("VIRT BUDGET");
    if (page_info(stdout))
        finish_guest(1);
    puts("MIGRATION");
    load("/lab_pool_pages.ko", "");
    unsigned char *p = mmap((void *)(uintptr_t)HINT, MAX_BYTES, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if ((uintptr_t)p != HINT || (madvise(p, MAX_BYTES, MADV_NOHUGEPAGE) && errno != EINVAL))
        finish_guest(1);
    snapshot(p, 0);
    run_words(p, 0);
    run_words(p, 1);
    snapshot(p, 1);
    borrow(1);
    run_words(p, 2);
    run_words(p, 3);
    run_words(p, 4);
    snapshot(p, 2);
    release(1);
    run_words(p, 5);
    snapshot(p, 3);
    borrow(2);
    run_words(p, 6);
    snapshot(p, 4);
    release(2);
    run_words(p, 7);
    snapshot(p, 5);
    if (munmap(p, MAX_BYTES) || sleep(2))
        finish_guest(1);
    snapshot(p, 6);
    unload("lab_pool_pages");
    finish_guest(0);
}
