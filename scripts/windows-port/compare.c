// SPDX-License-Identifier: BSD-2-Clause
// Host-only, offline comparison of two regular files. All reads go through
// the same disk map as the miniport. Buffer the host file, not the guest map.
#include "test_support.h"
#include <sys/stat.h>

static int fd;
static BOOLEAN checkHandoff(CONTROLLER *c) { return c->Regs != NULL; }
static BOOLEAN readSector(CONTROLLER *c, ULONG lba, UCHAR *buf)
{
  static UCHAR data[65536];
  static ULONG last = MAXSD;
  ULONG page = lba / 128;
  if (lba >= MAXSD || c->Halt)
    return FALSE;
  if (page != last) {
    if (pread(fd, data, sizeof data, (uint64_t)page * sizeof data) != sizeof data)
      return FALSE;
    last = page;
  }
  memcpy(buf, data + (lba % 128) * 512, 512);
  return TRUE;
}

#include "Volume.h"

static int checked(const char *path, uint64_t size)
{
  struct stat before, after;
  if (lstat(path, &before) || !S_ISREG(before.st_mode) || (uint64_t)before.st_size != size)
    return -1;
  int input = open(path, O_RDONLY | O_NOFOLLOW);
  if (input >= 0 && !fstat(input, &after) && S_ISREG(after.st_mode) && (uint64_t)after.st_size == size &&
      before.st_ino == after.st_ino && before.st_dev == after.st_dev)
    return input;
  if (input >= 0)
    close(input);
  return -1;
}

int main(int argc, char **argv)
{
  if (argc != 3) {
    fputs("Expected a private FAT image and a 66 GiB reference disk\n", stderr);
    return 2;
  }
  fd = checked(argv[1], MAXSD * 512ULL);
  int reference = checked(argv[2], SECTORS_TOTAL * 512ULL);
  if (fd < 0 || reference < 0) {
    fputs("Check file types and lengths\n", stderr);
    return 2;
  }
  CONTROLLER ctrl = {.Regs = &DIAG.Status};
  crcInit();
  EFI_STATUS status = openVolume(&ctrl);
  static UCHAR expected[1U << 20], received[MAX_TRANSFER];
  UINT64 end = (UINT64)SECTORS_TOTAL * 512;
  UINT64 offset = 0;
  while (status == EFI_SUCCESS && offset < end) {
    if (!(offset % sizeof expected) &&
        pread(reference, expected, sizeof expected, offset) != sizeof expected) {
      status = EFI_DEVICE_ERROR;
      break;
    }
    status = accessVolume(&ctrl, offset / 512, sizeof received / 512, received, FALSE);
    if (status != EFI_SUCCESS)
      break;
    if (memcmp(expected + (offset % sizeof expected), received, sizeof received)) {
      status = EFI_COMPROMISED_DATA;
      break;
    }
    offset += sizeof received;
    if (!(offset % (1ULL << 30))) {
      printf("Checked %llu GiB, %llu page loads\n", (unsigned long long)(offset >> 30),
             (unsigned long long)ctrl.Disk.Misses);
      fflush(stdout);
    }
  }
  InterlockedExchange(&ctrl.Halt, 1);
  closeVolume(&ctrl);
  close(reference);
  close(fd);
  if (status || offset != end) {
    fprintf(stderr, "Read or comparison failed at byte %llu, status %u\n", (unsigned long long)offset,
            status);
    return 1;
  }
  puts("All 66 GiB matched the reference disk");
  return 0;
}
