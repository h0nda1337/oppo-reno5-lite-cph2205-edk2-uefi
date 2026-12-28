// SPDX-License-Identifier: BSD-2-Clause
// Host storage tests use only the generated, read-only synthetic card.
#include "test_support.h"
static int fd;
static long reads, failSector = -1;
#if defined(OPPO_TEST_READ_BUDGET) && defined(OPPO_WINDOWS_TOUCH_LAB)
static long corruptSector = -1;
#endif
static BOOLEAN readSector(CONTROLLER *c, ULONG lba, UCHAR *buf)
{
  assert(lba < MAXSD && c->Halt == 0);
  reads++;
  if (lba == (ULONG)failSector)
    return FALSE;
  if (pread(fd, buf, 512, (uint64_t)lba * 512) != 512)
    return FALSE;
#if defined(OPPO_TEST_READ_BUDGET) && defined(OPPO_WINDOWS_TOUCH_LAB)
  if (lba == (ULONG)corruptSector)
    buf[511] ^= 1U;
#endif
  return TRUE;
}
static BOOLEAN checkHandoff(CONTROLLER *c) { return c->Regs != NULL; }
#include "Volume.h"
#include "Scsi47.h"
#include "test_queue.h"
#ifdef OPPO_TEST_READ_BUDGET
#include "test_budget.h"
#endif
static void srbTest(CONTROLLER *c)
{
  UCHAR sense[18], buf[1024], ref[512];
  SCSI_REQUEST_BLOCK r = {0};
  r.SenseInfoBuffer = sense;
  r.SenseInfoBufferLength = sizeof sense;
  r.SrbFlags = SRB_FLAGS_DATA_IN;
  r.CdbLength = 6;
  r.Cdb[0] = 0x12;
  r.Cdb[4] = 36;
  r.DataTransferLength = 36;
  operate(c, &r, buf);
  assert(r.SrbStatus == 1 && r.DataTransferLength == 36 && !memcmp(buf + 8, "OELAB   ", 8));
  r.Cdb[1] = 1;
  for (int page = 0; page < 256; page++) {
    r.Cdb[2] = (UCHAR)page;
    r.Cdb[4] = 0xff;
    r.DataTransferLength = 255;
    operate(c, &r, buf);
    if (page == 0 || page == 128 || page == 131) {
      assert(r.SrbStatus == SRB_STATUS_DATA_OVERRUN && buf[1] == page &&
             r.DataTransferLength == (page == 0     ? 7
                                      : page == 128 ? 20
                                                    : 32));
    } else
      assert(r.SrbStatus == 0x84 && sense[2] == 5 && sense[12] == 0x24);
  }
  ZeroMem(r.Cdb, 16);
  r.Cdb[0] = 0x25;
  r.CdbLength = 10;
  r.DataTransferLength = 8;
  operate(c, &r, buf);
  assert(r.SrbStatus == 1 && getBig(buf, 4) == SECTORS_TOTAL - 1 && getBig(buf + 4, 4) == 512);
  r.Cdb[0] = 0x9e;
  r.Cdb[1] = 16;
  r.CdbLength = 16;
  r.DataTransferLength = 32;
  putBig(r.Cdb + 10, 4, 32);
  operate(c, &r, buf);
  assert(r.SrbStatus == 1 && getBig(buf, 8) == SECTORS_TOTAL - 1 && getBig(buf + 8, 4) == 512);
  ZeroMem(r.Cdb, 16);
  r.Cdb[0] = 0xa0;
  r.CdbLength = 12;
  r.DataTransferLength = 16;
  putBig(r.Cdb + 6, 4, 16);
  operate(c, &r, buf);
  assert(r.SrbStatus == 1 && getBig(buf, 4) == 8 && getBig(buf + 8, 8) == 0);
  for (ULONG w = 0; w <= 1; w++) {
    ZeroMem(r.Cdb, 16);
    r.Cdb[0] = w ? 0x88 : 0x28;
    r.CdbLength = w ? 16 : 10;
    putBig(r.Cdb + 2, w ? 8 : 4, SECTORS_TOTAL - 1);
    putBig(r.Cdb + (w ? 10 : 7), w ? 4 : 2, 2);
    r.DataTransferLength = 1024;
    r.SrbFlags = SRB_FLAGS_DATA_IN;
    operate(c, &r, buf);
    assert(r.SrbStatus == 0x84 && sense[12] == 0x21);
    ULONG sector = W11_FIRST_NTFS + 638000 + w;
    putBig(r.Cdb + 2, w ? 8 : 4, sector);
    putBig(r.Cdb + (w ? 10 : 7), w ? 4 : 2, 1);
    r.DataTransferLength = 512;
    assert(!accessVolume(c, sector, 1, ref, FALSE));
    operate(c, &r, buf);
    assert(r.SrbStatus == 1 && !memcmp(ref, buf, 512));
    r.Cdb[0] |= 2;
    operate(c, &r, buf);
    assert(r.SrbStatus == 0x84 && sense[12] == 0x24);
    r.SrbFlags = SRB_FLAGS_DATA_OUT;
    r.DataTransferLength = 512;
    memset(buf, 0x5d + w, 512);
    operate(c, &r, buf);
    assert(r.SrbStatus == 1 && DIAG.LastLba == sector);
    assert(!accessVolume(c, sector, 1, ref, FALSE) && !memcmp(ref, buf, 512));
  }
  puts("SCSI INQUIRY, VPD[256], LUN, READ CAPACITY 10/16, READ/WRITE 10/16, sense and bounds passed");
}
#ifdef OPPO_OFFLINE_PREP
static void verifyJournal(CONTROLLER *c)
{
  UINT32 pages = 0, changes = 0;
  for (ULONG i = 0; i < REGIONS; i++) {
    BUCKET *b = c->Overlay[i];
    if (!b)
      continue;
    for (ULONG j = 0; j < 256; j++) {
      if (!b->Pages[j])
        continue;
      RECORD *log = (RECORD *)(b->Pages[j] + 3584);
      assert(!memcmp(log->Signature, "OELB-47-PRIVATE-COW-DATA-01", 28));
      assert(log->Format == 47 && log->First == (i * 256 + j) * 7);
      assert(log->Present == b->Present[j] && log->Number <= c->Pages && log->Number > 0);
      for (ULONG k = 0; k < 7; k++) {
        if (log->Present & (1 << k)) {
          UINT32 sum;
          assert(crc(b->Pages[j] + 512 * k, 512, &sum) == EFI_SUCCESS);
          assert(sum == log->Hash[k]);
        } else
          assert(log->Hash[k] == 0);
      }
      pages++;
      changes += log->Writes;
    }
  }
  assert(pages == c->Pages && changes == DIAG.Written);
  printf("Verified %u page records and %u individual sector changes\n", pages, changes);
}
#endif
static unsigned rnd = 4727;
static uint32_t roll(void)
{
  rnd = rnd * 1664525U + 1013904223U;
  return rnd;
}
int main(int argc, char **argv)
{
  assert(argc == 3);
  fd = open(argv[1], O_RDONLY);
  int ref = open(argv[2], O_RDONLY);
  struct stat s;
  assert(fd >= 0 && ref >= 0);
  assert(!fstat(fd, &s) && (uint64_t)s.st_size == MAXSD * 512ULL);
  assert(!fstat(ref, &s) && (uint64_t)s.st_size == (66ULL << 30));
  CONTROLLER dev = {0}, *c = &dev;
  crcInit();
  assert(openVolume(c) == EFI_NOT_READY);
  c->Regs = &DIAG.Status;
  assert(openVolume(c) == EFI_SUCCESS && c->Ready);
  puts("Volume, MBR, FAT chains, index CRC, GPT header and NTFS signature passed");
#ifdef OPPO_TEST_READ_BUDGET
  testBudget(c, ref);
#endif
  static UCHAR buf[131072], wanted[131072];
  for (int i = 0; i < 340; i++) {
    ULONG lba = i == 0   ? 0
                : i == 1 ? W11_FIRST_NTFS
                : i == 2 ? SECTORS_TOTAL - 256
                         : roll() % (SECTORS_TOTAL - 256);
    if (i > 5 && i < 175)
      lba = (roll() % (c->Index->Stored - 3)) * 128 + (roll() & 127);
    ULONG count = i <= 2 ? 256 : 1 + (roll() % 256);
    assert(accessVolume(c, lba, count, buf, 0) == 0);
    assert(pread(ref, wanted, count * 512, (uint64_t)lba * 512) == (ssize_t)count * 512);
    assert(!memcmp(wanted, buf, count * 512));
  }
  srbTest(c);
  static UCHAR window[4000 * 512];
  ULONG first = W11_FIRST_NTFS + 2039;
  assert(pread(ref, window, sizeof window, (uint64_t)first * 512) == sizeof window);
  for (int i = 0; i < 2000; i++) {
    ULONG offset = roll() % (4000 - 256);
    ULONG n = 1 + roll() % 256;
    if (!(i % 4)) {
      for (ULONG j = 0; j < n * 512; j++)
        buf[j] = (UCHAR)(roll() >> 16);
      assert(!accessVolume(c, first + offset, n, buf, 1));
      memcpy(window + offset * 512, buf, n * 512);
    } else {
      assert(!accessVolume(c, first + offset, n, buf, 0));
      assert(!memcmp(window + offset * 512, buf, n * 512));
    }
  }
  assert(accessVolume(c, SECTORS_TOTAL, 1, buf, 1) != 0);
  assert(accessVolume(c, SECTORS_TOTAL - 1, 2, buf, 1) != 0);
  assert(accessVolume(c, 0, 257, buf, 1) != 0);
  assert(accessVolume(c, 0, 0, buf, 1) != 0);
  assert(accessVolume(c, 0, 1, NULL, 0) != 0);
  assert(accessVolume(c, ~0ULL, 3, buf, 1) != 0);
  assert(!accessVolume(c, 0, 1, wanted, 0));
  failat = 3;
  assert(accessVolume(c, 0, 24, buf, 1) == EFI_OUT_OF_RESOURCES);
  assert(!accessVolume(c, 0, 1, buf, 0) && !memcmp(wanted, buf, 512));
  failat = 0;
  assert(!accessVolume(c, SECTORS_TOTAL - 1, 1, buf, 1));
#ifdef OPPO_OFFLINE_PREP
  verifyJournal(c);
#endif
  closeVolume(c);
  assert(accessVolume(c, 0, 1, wanted, 0) != 0);
  assert(openVolume(c) == 0);
  assert(!accessVolume(c, first, 1, buf, 0));
  assert(pread(ref, wanted, 512, (uint64_t)first * 512) == 512 && !memcmp(buf, wanted, 512));
  // Page 0 was cached during the GPT probe. Fail the next page on a real read.
  failSector = c->Start + c->Disk.Lbas[(c->Index->Rows[1].Ordinal - 1) * (W11_SECTORS / c->Disk.Spc)];
  assert(accessVolume(c, W11_SECTORS, 1, buf, 0) != 0 && c->Disk.Fault);
  assert(accessVolume(c, first, 1, buf, 0) != 0);
  closeVolume(c);
  printf("340 direct comparisons, 2000 RAM overlap operations, out of bounds, allocation and media "
         "errors, volatile reset, %ld physical sector reads\n",
         reads);
  queueTest();
  close(fd);
  close(ref);
}
