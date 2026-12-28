// SPDX-License-Identifier: BSD-2-Clause
// Compare cold reads from the same synthetic content under both cache layouts.
// Metadata traffic for mounting the card is accounted separately.
static void testBudget(CONTROLLER *c, int ref)
{
  enum { count = 255 };
  ULONG pages[count], used = 0;
  static UCHAR buf[W11_PAGE], wanted[W11_PAGE];
  for (ULONG page = 1; page < W11_PAGES && used < count; page++)
    if (c->Index->Rows[page].Ordinal)
      pages[used++] = page;
  assert(used == count && W11_UNIT * W11_SLOTS == (8U << 20));
  long metadata = reads;
  for (ULONG sectors = 8; sectors <= W11_SECTORS; sectors *= 16) {
    ZeroMem(c->Disk.Tags, sizeof c->Disk.Tags);
    long start = reads;
    for (ULONG i = 0; i < count; i++) {
      ULONG at = pages[i] * W11_SECTORS + (sectors == 8 ? ((i * 7U) & 15U) * 8U : 0);
      ULONG size = sectors * 512;
      assert(!accessVolume(c, at, sectors, buf, FALSE));
      assert(pread(ref, wanted, size, (uint64_t)at * 512) == size && !memcmp(buf, wanted, size));
      long after = reads;
      ZeroMem(buf, size);
      assert(!accessVolume(c, at, sectors, buf, FALSE));
      assert(after == reads && !memcmp(buf, wanted, size));
    }
    long actual = reads - start;
    assert(actual == (long)count * (sectors == 8 ? W11_UNIT / 512 : W11_SECTORS));
    printf("%u cold and warm reads of %u bytes, %ld media sectors, %ld startup sectors\n",
           count, sectors * 512, actual, metadata);
  }
#ifdef W11_SLICED_READS
  // A bad check anywhere in the set invalidates a slice, even if the
  // requested slice's own check is intact. No transfer may start.
  for (ULONG i = 0; i < 16; i++) {
    ULONG page = pages[2 * i];
    ULONG at = page * W11_SECTORS + ((i + 1) % 16) * 8;
    ULONG idx = (c->Index->Rows[page].Ordinal - 1U) * 16 + i;
    c->Disk.Checks[idx] ^= 1U << (2 * i);
    ZeroMem(c->Disk.Tags, sizeof c->Disk.Tags);
    long start = reads;
    assert(accessVolume(c, at, 8, buf, FALSE) == EFI_CRC_ERROR && c->Disk.Fault);
    assert(start == reads && accessVolume(c, 0, 1, buf, FALSE) != 0);
    closeVolume(c);
    assert(openVolume(c) == EFI_SUCCESS);
  }
  // Simulate a damaged sector in each position of the requested 4 KiB.
  // No cached tag must survive this miss.
  W11_ROW row = c->Index->Rows[pages[0]];
  ULONG tag = (row.Ordinal - 1U) * W11_UNITS + 1;
  for (ULONG i = 0; i < 8; i++) {
    ZeroMem(c->Disk.Tags, sizeof c->Disk.Tags);
    c->Disk.Tags[tag % W11_SLOTS] = tag + W11_SLOTS;
    corruptSector = c->Start + c->Disk.Lbas[(row.Ordinal - 1) * (W11_SECTORS / c->Disk.Spc)] + i;
    long start = reads;
    assert(accessVolume(c, pages[0] * W11_SECTORS, 8, buf, FALSE) == EFI_CRC_ERROR);
    assert(c->Disk.Fault && !c->Disk.Tags[tag % W11_SLOTS] && reads - start == 8);
    corruptSector = -1;
    closeVolume(c);
    assert(openVolume(c) == EFI_SUCCESS);
  }
  puts("Rejected all 16 damaged checks and 8 damaged sectors without serving cached data");
#endif
}
