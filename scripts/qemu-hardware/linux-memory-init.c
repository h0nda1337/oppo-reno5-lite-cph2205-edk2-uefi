/* SPDX-License-Identifier: BSD-2-Clause */
/* PID 1 for a diskless ARM64 test guest. */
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
            if (sysconf(_SC_PAGESIZE) != 4096 || sysconf(_SC_NPROCESSORS_ONLN) != 1)
                stop("FAIL LINUX RAM PROFILE");
            if (tails && (access("/sys/bus/platform/drivers", R_OK | X_OK) ||
                          !absent("/sys/bus/platform/drivers/trusted_mem") ||
                          !absent("/sys/firmware/devicetree/base/ssmr")))
                stop("FAIL SSMR PROFILE");
            if (read_linux_efi_kib(&map))
                stop("FAIL EFI MAP");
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
