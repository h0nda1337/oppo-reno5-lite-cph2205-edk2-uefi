/* SPDX-License-Identifier: BSD-2-Clause */
/* PID 1 for a diskless ARM64 test guest. */
#ifdef HAVE_BANK_REPORT
#include "linux-bank.h"
#elif defined(HAVE_PLACE_REPORT)
#include "linux-place.h"
#endif
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/utsname.h>
#include <unistd.h>

#define TEST_POOL "/sys/firmware/devicetree/base/reserved-memory/test-pool@140000000"
#define MOUNT_FLAGS (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)

#ifdef HAVE_FRAMEBUFFER_REPORT
#include <errno.h>
#include <sys/stat.h>
#include "linux-efi-map.h"
#ifdef HAVE_RAM_ACCOUNTING
#include "linux-zones.h"
#endif
int show_linux_ram(const char *report);

// The dedicated ACPI measurement is for an initramfs without the Android
// SSMR consumer. An inaccessible sysfs path is not evidence of absence.
static int absent(const char *path)
{
    struct stat st;
    return lstat(path, &st) == -1 && errno == ENOENT;
}
#endif
static int on_screen;

static void stop(const char *message)
{
    puts(message);
    fflush(stdout);
    if (on_screen) {
        if (strncmp(message, "PASS ", 5)) {
#ifdef HAVE_FRAMEBUFFER_REPORT
            show_linux_ram(message);
#endif
        }
        sleep(60);
    }
    reboot(on_screen ? RB_AUTOBOOT : RB_POWER_OFF);
    for (;;) {
        pause();
    }
}

int main(int argc, char **argv)
{
    struct utsname kernel;
    unsigned long long total = 0, cma = 0;
    int have_cma = 0;
    char line[256];

    if (getpid() != 1) {
        return 1;
    }
    int tails = argc == 2 && !strcmp(argv[1], "ram-tails");
#ifdef HAVE_RAM_ACCOUNTING
    tails |= argc == 2 && !strcmp(argv[1], "ram-high");
#ifdef HAVE_RANK_REPORT
#if defined(HAVE_AUDIT_REPORT)
    int rank_report = 1;
#elif defined(HAVE_SLOT_REPORT)
    int rank_report = argc == 2 && !strcmp(argv[1], "ram-slot");
#elif defined(HAVE_EDGE_REPORT)
    int rank_report = argc == 2 && !strcmp(argv[1], "ram-edge");
#elif defined(HAVE_PREFIX_REPORT)
    int rank_report = argc == 2 && !strcmp(argv[1], "ram-prefix");
#else
    int rank_report = argc == 2 && !strcmp(argv[1], "ram-rank");
#endif
    tails |= rank_report;
#endif
#endif
    int map_report = tails || (argc == 2 && !strcmp(argv[1], "ram-map"));
    on_screen = map_report || (argc == 2 && !strcmp(argv[1], "ram-screen"));
    if (on_screen && mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID | MS_NOEXEC, NULL) &&
        access("/dev/console", F_OK)) {
        stop("FAIL DEVICES");
    }
    if (mount("proc", "/proc", "proc", MOUNT_FLAGS, NULL) ||
        mount("sysfs", "/sys", "sysfs", MOUNT_FLAGS, NULL)) {
        stop("FAIL OS memory filesystems");
    }
    if (uname(&kernel) || strcmp(kernel.machine, "aarch64") ||
        access("/sys/firmware/efi", F_OK) ||
        (!on_screen && access("/sys/firmware/devicetree/base", F_OK))) {
        stop("FAIL ARM64 EFI device tree boot");
    }

    FILE *info = fopen("/proc/meminfo", "r");
    if (!info) {
        stop("FAIL meminfo");
    }
    while (fgets(line, sizeof line, info)) {
        unsigned long long value;
        if (sscanf(line, "MemTotal: %llu kB", &value) == 1) {
            total = value;
        }
        if (sscanf(line, "CmaTotal: %llu kB", &value) == 1) {
            cma = value;
            have_cma = 1;
        }
    }
    if (ferror(info) || !total || !have_cma || cma > total) {
        stop("FAIL memory counters");
    }
    fclose(info);

    if (on_screen) {
#ifdef HAVE_FRAMEBUFFER_REPORT
        if (access("/sys/firmware/acpi/tables/FACP", R_OK) ||
            access("/sys/firmware/acpi/tables/APIC", R_OK) ||
            access("/sys/firmware/acpi/tables/GTDT", R_OK))
            stop("FAIL ACPI TABLES");
        char report[448];
        if (map_report) {
            struct linux_efi_kib map;
#ifdef HAVE_AUDIT_REPORT
            if (parse_linux_audit(argc, argv, &map.audit))
                stop("FAIL AUDIT RECEIPT");
#endif
            if (sysconf(_SC_PAGESIZE) != 4096 || sysconf(_SC_NPROCESSORS_ONLN) != 1)
                stop("FAIL LINUX RAM PROFILE");
            if (tails && (access("/sys/bus/platform/drivers", R_OK | X_OK) ||
                          !absent("/sys/bus/platform/drivers/trusted_mem") ||
                          !absent("/sys/firmware/devicetree/base/ssmr")))
                stop("FAIL SSMR PROFILE");
            int map_status = read_linux_efi_kib(&map);
#ifdef HAVE_RAM_ACCOUNTING
            if (map_status == LINUX_BOOT_LOG_ERROR)
                stop("FAIL BOOT LOG");
#endif
            if (map_status)
                stop("FAIL EFI MAP");
#ifdef HAVE_RAM_ACCOUNTING
            struct linux_zone_kib zones;
            FILE *zone_file = fopen("/proc/zoneinfo", "r");
            if (!tails || !zone_file || read_linux_zones(zone_file, &zones))
                stop("FAIL ZONEINFO");
            fclose(zone_file);
            if (zones.managed != total || zones.present != map.boot.present || map.boot.cma != cma)
                stop("FAIL RAM COUNTERS");
            // Keep the old 12-row display size. Present and managed are
            // independently checked against the boot log and /proc/meminfo.
            int written;
#ifdef HAVE_RANK_REPORT
            if (rank_report) {
#ifdef HAVE_TYPES_REPORT
                const struct linux_map_types *t = &map.types;
#ifdef HAVE_AUDIT_REPORT
                const struct linux_audit *a = &map.audit;
                if (t->wb != zones.present || !a->map_kib) stop("FAIL AUDIT PAGES");
#ifdef HAVE_PLACE_REPORT
                if (strcmp(kernel.release, "6.12.117+deb13-arm64"))
                    stop("FAIL PLACE KERNEL");
                written = report_linux_place(report, sizeof report, &map, total);
                if (written < 0)
                    stop("FAIL PLACE PROFILE");
                if ((size_t)written < sizeof report && !strncmp(report, "FAIL ", 5))
                    stop(report);
#elif defined(HAVE_BANK_REPORT)
                written = report_linux_banks(report, sizeof report, &map, total);
                if (written < 0)
                    stop("FAIL BANK PROFILE");
                if ((size_t)written < sizeof report && !strncmp(report, "FAIL ", 5))
                    stop(report);
#else
                written = snprintf(report, sizeof(report),
                         "LINUX AUDIT KIB N %llu X %02X\n"
                         "EFI L %llu H %llu\nMEM %llu PRESENT %llu\n"
                         "FIX %llu S %llu D %u\nF %llu R %llu K %llu M %llu\n"
                         "RTC %llu RTD %llu A %llu T %u\nWB %llu C %llu Z %llu\n"
                         "PRE %u END %u\nRES %u ALLOC %u GCD %u\nAT %u GAP %llu E %llu\n"
                         "BOOT %llu R %llu I %llu\nRESET IN 60 SECONDS",
                         t->descriptors, t->flags, map.low, map.high, total, zones.present,
                         t->fixed, map.ssmr_reserved, map.dramc_type, t->dtb, t->ramdisk,
                         map.slot, a->map_kib, t->rt_code, t->rt_data, t->acpi, a->count,
                         t->wb, cma, map.boot.swiotlb, a->before, a->final, a->resources,
                         a->allocations, a->gcd, a->probes, map.high_gap, map.edge_acpi,
                         map.boot.reserved, map.boot.initrd_freed, map.boot.init_freed);
#endif
#else
                written = snprintf(report, sizeof(report),
                         "LINUX TYPES KIB N %llu X %02X\n"
                         "EFI L %llu H %llu\nMEM %llu PRESENT %llu\n"
                         "C %llu B %llu L %llu\nFIX %llu S %llu D %u\n"
                         "F %llu R %llu U %llu V %llu\nLOSS L %llu H %llu GAP %llu\n"
                         "RTC %llu RTD %llu A %llu N %llu\nRES %llu O %llu WB %llu\n"
                         "K %llu E %llu T %llu Z %llu\nBOOT %llu R %llu I %llu\nRESET IN 60 SECONDS",
                         t->descriptors, t->flags, map.low, map.high, total, zones.present,
                         t->conventional, t->boot, t->loader, t->fixed, map.ssmr_reserved, map.dramc_type,
                         t->dtb, t->ramdisk, t->extra_low, t->extra_high, t->loss_low, t->loss_high, t->missing,
                         t->rt_code, t->rt_data, t->acpi, t->nvs, t->reserved, t->other, t->wb,
                         map.slot, map.edge_acpi, map.boot.swiotlb, cma,
                         map.boot.reserved, map.boot.initrd_freed, map.boot.init_freed);
#endif
#else
                written = snprintf(report, sizeof(report),
#if defined(HAVE_SLOT_REPORT)
                         "LINUX SLOT KIB X %llu N %u K %llu\n"
#elif defined(HAVE_EDGE_REPORT)
                         "LINUX EDGE KIB X %llu N %u\n"
#elif defined(HAVE_PREFIX_REPORT)
                         "LINUX PREFIX KIB X %llu N %u\n"
#else
                         "LINUX RANK KIB X %llu N %u\n"
#endif
                         "EFI LOW %llu HIGH %llu\nEFI TOTAL %llu GAP %llu\n"
                         "MEMTOTAL %llu CMA %llu\nTAIL %llu REACH %llu"
#ifdef HAVE_EDGE_REPORT
                         " D %u"
#endif
                         "\nSSMR %llu SWIOTLB %llu\nF %llu B %llu P %llu S %llu"
#ifdef HAVE_EDGE_REPORT
                         " A %llu"
#endif
                         "\nRANK %llu HOLD %llu"
#if defined(HAVE_PREFIX_REPORT)
                         " G %llu"
#elif defined(HAVE_EDGE_REPORT)
                         " L %llu"
#endif
                         "\nPRESENT %llu HELD %llu"
#ifdef HAVE_EDGE_REPORT
                         " H %llu"
#endif
                         "\n"
                         "BOOT %llu RD %llu INIT %llu\nTYPE %u ATTR %016llX\nRESET IN 60 SECONDS",
                         map.high_other, map.high_count,
#ifdef HAVE_SLOT_REPORT
                         map.slot,
#endif
                         map.low, map.high, map.low + map.high, map.high_gap,
                         total, cma, map.tail_efi, map.candidate_reachable,
#ifdef HAVE_EDGE_REPORT
                         map.dramc_type,
#endif
                         map.ssmr_reserved, map.boot.swiotlb,
                         map.sspm_fixed, map.sspm_band, map.prefix_efi, map.split_efi,
#ifdef HAVE_EDGE_REPORT
                         map.edge_acpi,
#endif
                         map.rank_efi, map.rank_held,
#if defined(HAVE_PREFIX_REPORT)
                         map.fence_coverage,
#elif defined(HAVE_EDGE_REPORT)
                         map.edge_low,
#endif
                         zones.present, map.high_held,
#ifdef HAVE_EDGE_REPORT
                         map.edge_high,
#endif
                         map.boot.reserved,
                         map.boot.initrd_freed, map.boot.init_freed, map.high_type, map.high_flags);
#endif
            } else
#endif
            written = snprintf(report, sizeof(report),
                     "LINUX RAM ACCOUNTING KIB\nEFI LOW %llu HIGH %llu\nEFI TOTAL %llu GAP %llu\n"
                     "MEMTOTAL %llu CMA %llu\nTAIL %llu REACH %llu\n"
                     "SSMR %llu SWIOTLB %llu\nSSPM FIXED %llu BAND %llu\n"
                     "PREFIX %llu SPLIT %llu\nPRESENT %llu HELD %llu\nBOOT RESERVED %llu\n"
                     "FREED INITRD %llu INIT %llu\nRESET IN 60 SECONDS",
                     map.low, map.high, map.low + map.high, map.high_gap, total, cma,
                     map.tail_efi, map.candidate_reachable, map.ssmr_reserved, map.boot.swiotlb,
                     map.sspm_fixed, map.sspm_band, map.prefix_efi, map.split_efi, zones.present,
                     map.high_held, map.boot.reserved, map.boot.initrd_freed, map.boot.init_freed);
            if (written < 0 || (size_t)written >= sizeof(report))
                stop("FAIL RAM OUTPUT");
#ifdef HAVE_RANK_REPORT
            // Avoid wrapping the short 30-column framebuffer report.
            for (const char *p = report; *p;) {
                size_t span = strcspn(p, "\n");
                if (span > 30)
                    stop("FAIL RAM WIDTH");
                p += span;
                if (*p) ++p;
            }
#endif
#else
            char sspm[96] = "";
            if (tails)
                snprintf(sspm, sizeof(sspm), "SSPM FIXED KIB %llu\nSSPM BAND KIB %llu\n",
                         map.sspm_fixed, map.sspm_band);
            snprintf(report, sizeof(report),
                     "%s\nEFI LOW KIB %llu\nEFI HIGH KIB %llu\n"
                     "EFI TOTAL KIB %llu\nMEMTOTAL KIB %llu\nCMA KIB %llu\n"
                     "SSMR RESERVED KIB %llu\n%s KIB %llu\nCMA REACH UNION KIB %llu\n"
                     "%sRESET IN 60 SECONDS",
                     tails ? "LINUX TAILS MEASURED" : "LINUX EFI RAM MEASURED",
                     map.low, map.high, map.low + map.high, total, cma, map.ssmr_reserved,
                     tails ? "TAIL EFI" : "GAPS ABSENT", tails ? map.tail_efi : map.candidate_absent,
                     map.candidate_reachable, sspm);
#endif
        } else {
            snprintf(report, sizeof(report),
                     "LINUX RAM MEASURED\nMEMTOTAL KIB %llu\nCMA KIB %llu\nPAGE BYTES %ld\n"
                     "ONLINE CPUS %ld\nBOOT EFI ACPI\nRESET IN 60 SECONDS",
                     total, cma, sysconf(_SC_PAGESIZE), sysconf(_SC_NPROCESSORS_ONLN));
        }
        puts(report);
        fflush(stdout);
        if (show_linux_ram(report))
            stop("FAIL LINUX FRAMEBUFFER");
        stop("PASS Linux ARM64 EFI framebuffer");
#else
        stop("FAIL screen diagnostic not included");
#endif
    }
    const char *policy = "baseline";
    if (access(TEST_POOL, F_OK) == 0) {
        int reusable = access(TEST_POOL "/reusable", F_OK) == 0;
        int no_map = access(TEST_POOL "/no-map", F_OK) == 0;
        if (reusable == no_map) {
            stop("FAIL invalid test pool properties");
        }
        policy = reusable ? "reusable" : "reserved";
    }
    printf("OS MEMORY kernel=%s arch=%s page=%ld policy=%s total_kib=%llu cma_kib=%llu\n",
           kernel.release, kernel.machine, sysconf(_SC_PAGESIZE), policy, total, cma);
    stop("PASS Linux ARM64 EFI memory");
}
