// SPDX-License-Identifier: BSD-2-Clause
static EFI_STATUS readPart(EFI_BLOCK_IO_PROTOCOL *dev, UINT32 id, EFI_LBA lba, UINTN bytes, VOID *dest)
{
  CONTROLLER *c = dev->Context;
  if (id != c->Media.MediaId || !dest || !bytes || (bytes & 511) || lba > c->Media.LastBlock ||
      bytes / 512 - 1 > c->Media.LastBlock - lba)
    return EFI_INVALID_PARAMETER;
  for (UINTN i = 0; i < bytes / 512; i++) {
    if (!readSector(c, c->Start + (ULONG)(lba + i), (UCHAR *)dest + i * 512))
      return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}
static EFI_STATUS readIndex(CONTROLLER *c, CONST char *folder, W11_INDEX *buffer)
{
  W11_DISK *D = &c->Disk;
  UINT32 first;
  CONST char *names[] = {"EFI        ", "OPPO       ", folder, "INDEX   BIN"};
  ZeroMem(D, sizeof *D);
  D->Card = &c->Card;
  D->MediaId = c->Media.MediaId;
  D->Source = &c->Media;
  EFI_STATUS status = ReadFat(D, &first);
  if (status != EFI_SUCCESS)
    return status;
  DIAG.Stage = 11;
  for (UINT32 i = 0; i < 4; i++) {
    status = FindEntry(D, first, names[i], i == 3 ? W11_INDEX_BYTES : 0, &first);
    if (status != EFI_SUCCESS)
      return status;
    DIAG.Stage = 12 + i;
  }
  UINTN size = W11_INDEX_BYTES;
  UCHAR *dest = (UCHAR *)buffer;
  while (size) {
    if (!ValidCluster(D, first))
      return EFI_COMPROMISED_DATA;
    UINT32 next = D->Fat[first];
    if (next & 0x80000000U)
      return EFI_COMPROMISED_DATA;
    D->Fat[first] |= 0x80000000U;
    UINT32 take = (UINT32)min(size, (UINTN)D->Spc * 512);
    status = CardRead(D, StartLba(D, first), (take + 511) / 512, D->Directory);
    if (status != EFI_SUCCESS)
      return status;
    CopyMem(dest, D->Directory, take);
    dest += take;
    size -= take;
    first = next;
  }
  if (first < 0x0ffffff8U || first > 0x0fffffffU)
    return EFI_COMPROMISED_DATA;
  DIAG.Stage = 16;
  return EFI_SUCCESS;
}
static EFI_STATUS openVolume(CONTROLLER *c)
{
  UCHAR b[512];
  UINT32 parts = 0, start = 0, count = 0;
  DIAG.Stage = 8;
  if (!checkHandoff(c))
    return EFI_NOT_READY;
  if (!readSector(c, 0, b) || Word(b + 510) != 0xaa55)
    return EFI_DEVICE_ERROR;
  DIAG.Stage = 9;
  for (ULONG i = 0; i < 4; i++) {
    UCHAR *part = b + 446 + i * 16;
    if ((part[4] != 0x0b && part[4] != 0x0c) || (part[0] & 0x7f))
      continue;
    start = Dword(part + 8);
    count = Dword(part + 12);
    ++parts;
  }
  if (parts != 1 || !count || !start || start >= MAXSD || count > MAXSD - start)
    return EFI_UNSUPPORTED;
  c->Start = start;
  c->Card.Media = &c->Media;
  c->Card.Context = c;
  c->Card.ReadBlocks = readPart;
  c->Media.MediaId = 47;
  c->Media.MediaPresent = TRUE;
  c->Media.ReadOnly = TRUE;
  c->Media.BlockSize = 512;
  c->Media.IoAlign = 1;
  c->Media.LastBlock = count - 1;
  c->Index = allocMem(c, sizeof *c->Index);
  if (!c->Index)
    return EFI_OUT_OF_RESOURCES;
  DIAG.Stage = 10;
  W11_INDEX *base = allocMem(c, sizeof *base);
  if (!base)
    return EFI_OUT_OF_RESOURCES;
  EFI_STATUS status = readIndex(c, "W11LAB46   ", base);
  W11Free(&c->Disk);
  if (status == EFI_SUCCESS) {
    status = readIndex(c, W11_UPDATE_FAT, c->Index);
    W11Free(&c->Disk);
  }
  if (status == EFI_SUCCESS) {
    DIAG.Stage = 17;
    status = W11PreparePair(&c->Disk, &c->Card, base, c->Index, crc);
  }
  release(c, base);
  if (status != EFI_SUCCESS)
    return status;
  DIAG.Stage = 18;
  status = W11Read(&c->Disk, 1, 512, b);
  if (status != EFI_SUCCESS || CompareMem(b, "EFI PART", 8))
    return EFI_COMPROMISED_DATA;
  status = W11Read(&c->Disk, W11_FIRST_NTFS, 512, b);
  if (status != EFI_SUCCESS || CompareMem(b + 3, "NTFS    ", 8) || Word(b + 11) != 512 ||
      Word(b + 510) != 0xaa55)
    return EFI_COMPROMISED_DATA;
  DIAG.Stage = 19;
  c->Overlay = allocMem(c, REGIONS * sizeof(BUCKET *));
  if (!c->Overlay)
    return EFI_OUT_OF_RESOURCES;
  ZeroMem(c->Overlay, REGIONS * sizeof(BUCKET *));
  c->Ready = TRUE;
  DIAG.Stage = 20;
  return EFI_SUCCESS;
}
static void closeVolume(CONTROLLER *c)
{
  c->Ready = FALSE;
  if (c->Overlay) {
    for (ULONG i = 0; i < REGIONS; i++) {
      BUCKET *b = c->Overlay[i];
      if (!b)
        continue;
      for (ULONG j = 0; j < 256; j++)
        release(c, b->Pages[j]);
      release(c, b);
    }
    release(c, c->Overlay);
    c->Overlay = NULL;
  }
  c->Pages = 0;
  W11Free(&c->Disk);
  release(c, c->Index);
  c->Index = NULL;
}
// All requests are serialized. Each write reserves space before changing data.
static BOOLEAN reserve(CONTROLLER *c, ULONG start, ULONG count)
{
  ULONG first = start / SECTORS_PER_FRAME, last = (start + count - 1) / SECTORS_PER_FRAME;
  for (ULONG k = first; k <= last; k++) {
    ULONG index = k >> 8, slot = k & 255;
    BUCKET *b = c->Overlay[index];
    if (!b) {
      b = allocMem(c, sizeof *b);
      if (!b)
        return FALSE;
      ZeroMem(b, sizeof *b);
      c->Overlay[index] = b;
    }
    if (!b->Pages[slot]) {
      if (c->Pages >= RAM_LIMIT_MIB * 256U)
        return FALSE;
      b->Pages[slot] = allocMem(c, FRAME_BYTES);
      if (!b->Pages[slot])
        return FALSE;
      ZeroMem(b->Pages[slot], FRAME_BYTES);
#ifdef OPPO_OFFLINE_PREP
      RECORD *log = (RECORD *)(b->Pages[slot] + 7 * 512U);
      CopyMem(log->Signature, "OELB-47-PRIVATE-COW-DATA-01", 27);
      log->First = k * SECTORS_PER_FRAME;
      log->Number = c->Pages + 1;
      log->Format = 47;
#endif
      DIAG.CowUsed = ++c->Pages;
    }
  }
  return TRUE;
}
static EFI_STATUS accessVolume(CONTROLLER *c, UINT64 start, ULONG sectors, UCHAR *data, BOOLEAN write)
{
  if (!c->Ready || !c->Overlay || c->Halt || c->Disk.Fault)
    return EFI_NOT_READY;
  if (start >= SECTORS_TOTAL || sectors > SECTORS_TOTAL - start || !data || !sectors || sectors > 256)
    return EFI_INVALID_PARAMETER;
  ULONG at = (ULONG)start, end = at + sectors;
  if (write && !reserve(c, at, sectors))
    return EFI_OUT_OF_RESOURCES;
  while (at < end) {
    BUCKET *b = c->Overlay[at / SECTORS_PER_BUCKET];
    ULONG slot = (at / SECTORS_PER_FRAME) & 255, off = at % SECTORS_PER_FRAME, mask = 1U << off;
    if (write) {
      CopyMem(b->Pages[slot] + off * 512, data, 512);
      b->Present[slot] |= (UCHAR)mask;
#ifdef OPPO_OFFLINE_PREP
      RECORD *log = (RECORD *)(b->Pages[slot] + 7 * 512U);
      crc(data, 512, &log->Hash[off]);
      log->Present = b->Present[slot];
      log->Writes++;
#endif
      ++DIAG.Written;
    } else if (b && (b->Present[slot] & mask)) {
      CopyMem(data, b->Pages[slot] + off * 512, 512);
    } else {
      ULONG run = 1;
      while (at + run < end) {
        ULONG next = at + run;
        BUCKET *nextBucket = c->Overlay[next / SECTORS_PER_BUCKET];
        if (nextBucket &&
            (nextBucket->Present[(next / SECTORS_PER_FRAME) & 255] & (1U << (next % SECTORS_PER_FRAME))))
          break;
        ++run;
      }
      EFI_STATUS s = W11Read(&c->Disk, at, run * 512, data);
      DIAG.ReadPages = (ULONG)c->Disk.Misses;
      if (s != EFI_SUCCESS)
        return s;
      at += run;
      data += 512 * run;
      continue;
    }
    at++;
    data += 512;
  }
  return EFI_SUCCESS;
}
