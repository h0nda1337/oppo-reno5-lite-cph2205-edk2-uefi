// SPDX-License-Identifier: BSD-2-Clause
// Fixed disk requests on the lab's 66 GiB image. No firmware or card writes.
static UINT64 getBig(const UCHAR *b, ULONG n)
{
  UINT64 result = 0;
  while (n--)
    result = (result << 8) | (*b++);
  return result;
}
static void putBig(UCHAR *b, ULONG n, UINT64 value)
{
  while (n) {
    b[--n] = (UCHAR)value;
    value >>= 8;
  }
}
static void failScsi(PSCSI_REQUEST_BLOCK s, UCHAR key, UCHAR code)
{
  ++DIAG.Unhandled;
  DIAG.LastError = (s->Cdb[0] << 16) | ((ULONG)key << 8) | code;
  s->ScsiStatus = 2;
  s->SrbStatus = SRB_STATUS_ERROR;
  s->DataTransferLength = 0;
  if (s->SenseInfoBuffer && s->SenseInfoBufferLength >= 14 &&
      !(s->SrbFlags & SRB_FLAGS_DISABLE_AUTOSENSE)) {
    UCHAR *sense = s->SenseInfoBuffer;
    ULONG len = min(18U, (ULONG)s->SenseInfoBufferLength);
    ZeroMem(sense, len);
    sense[0] = 0x70;
    sense[2] = key;
    sense[7] = (UCHAR)(len - 8);
    sense[12] = code;
    s->SenseInfoBufferLength = (UCHAR)len;
    s->SrbStatus |= SRB_STATUS_AUTOSENSE_VALID;
  }
}
static void success(PSCSI_REQUEST_BLOCK s, ULONG actual)
{
  s->DataTransferLength = actual;
  s->ScsiStatus = 0;
  s->SrbStatus = SRB_STATUS_SUCCESS;
}
static void reply(PSCSI_REQUEST_BLOCK s, UCHAR *buf, const UCHAR *src, ULONG size, ULONG wanted)
{
  ULONG n = min(s->DataTransferLength, min(size, wanted));
  if (n) {
    if (!buf || !(s->SrbFlags & SRB_FLAGS_DATA_IN)) {
      failScsi(s, 5, 0x24);
      return;
    }
    CopyMem(buf, src, n);
  }
  if (n < s->DataTransferLength) {
    s->DataTransferLength = n;
    s->ScsiStatus = 0;
    s->SrbStatus = SRB_STATUS_DATA_OVERRUN;
  } else
    success(s, n);
}
#define LAB_SERIAL "OELB0047CARD0001"
static void inquiry(PSCSI_REQUEST_BLOCK s, UCHAR *buf)
{
  UCHAR *q = s->Cdb, b[64] = {0};
  ULONG n = 0;
  if (q[1] & ~1U) {
    failScsi(s, 5, 0x24);
    return;
  }
  if (!(q[1] & 1)) {
    if (q[2]) {
      failScsi(s, 5, 0x24);
      return;
    }
    b[2] = 5;
    b[3] = 2;
    b[4] = 31;
    b[7] = 2;
    CopyMem(b + 8, "OELAB   ", 8);
    CopyMem(b + 16, "CPH2205 SD COW  ", 16);
    CopyMem(b + 32, "0047", 4);
    n = 36;
  } else {
    b[1] = q[2];
    switch (q[2]) {
    case 0:
      b[4] = 0;
      b[5] = 0x80;
      b[6] = 0x83;
      n = 7;
      break;
    case 0x80:
      CopyMem(b + 4, LAB_SERIAL, 16);
      n = 20;
      break;
    case 0x83:
      b[4] = 2;
      b[5] = 1;
      b[7] = 24;
      CopyMem(b + 8, "OELAB   " LAB_SERIAL, 24);
      n = 32;
      break;
    default:
      failScsi(s, 5, 0x24);
      return;
    }
    b[3] = (UCHAR)(n - 4);
  }
  reply(s, buf, b, n, (ULONG)getBig(q + 3, 2));
}
static void modeInfo(PSCSI_REQUEST_BLOCK s, UCHAR *buf)
{
  UCHAR *q = s->Cdb, b[48] = {0};
  BOOLEAN ten = q[0] == 0x5a;
  ULONG page = q[2] & 0x3f;
  ULONG n = ten ? 8 : 4;
  DIAG.Extras[31] = q[2];
  if (page != 8 && page != 0x3f && page != 0 && page != 0x1c && page != 0x0a) {
    failScsi(s, 5, 0x24);
    return;
  }
  if (!(q[1] & 8)) {
    b[n - 1] = 8;
    putBig(b + n + 1, 3, 0xffffff);
    putBig(b + n + 5, 3, 512);
    n += 8;
  }
  if (page == 0x1c || page == 0x0a) {
    b[n] = (UCHAR)page;
    b[n + 1] = 10;
    if (page == 0x1c && (q[2] >> 6) != 1)
      b[n + 2] = 8;
    n += 12;
  } else if (page != 0) {
    b[n] = 8;
    b[n + 1] = 18;
    n += 20;
  }
  if (ten)
    putBig(b, 2, n - 2);
  else
    b[0] = (UCHAR)(n - 1);
  reply(s, buf, b, n, ten ? (ULONG)getBig(q + 7, 2) : q[4]);
}
static void operate(CONTROLLER *c, PSCSI_REQUEST_BLOCK s, UCHAR *buf)
{
  UCHAR b[40] = {0};
  UCHAR *q = s->Cdb;
  BOOLEAN big, write;
  UINT64 lba;
  ULONG count;
  EFI_STATUS rc;
  if (!s->CdbLength || s->CdbLength > 16 || s->CdbLength < 6) {
    failScsi(s, 5, 0x24);
    return;
  }
  if (q[0] == 0x28 || q[0] == 0x88)
    ++DIAG.Extras[10];
  if (q[0] == 0x2a || q[0] == 0x8a)
    ++DIAG.Extras[11];
  switch (q[0]) {
  case 0x00:
  case 0x1b:
  case 0x1e:
  case 0x35:
  case 0x91:
    success(s, 0);
    return;
  case 0x03:
    b[0] = 0x70;
    b[7] = 10;
    reply(s, buf, b, 18, q[4]);
    return;
  case 0x12:
    inquiry(s, buf);
    return;
  case 0x1a:
  case 0x5a:
    modeInfo(s, buf);
    return;
  case 0xa0:
    if (s->CdbLength < 12)
      break;
    putBig(b, 4, 8);
    reply(s, buf, b, 16, (ULONG)getBig(q + 6, 4));
    return;
  case 0x25:
    if (s->CdbLength < 10)
      break;
    putBig(b, 4, SECTORS_TOTAL - 1);
    putBig(b + 4, 4, 512);
    reply(s, buf, b, 8, 8);
    return;
  case 0x9e:
    if (s->CdbLength != 16 || (q[1] & 0x1f) != 0x10)
      break;
    putBig(b, 8, SECTORS_TOTAL - 1);
    putBig(b + 8, 4, 512);
    reply(s, buf, b, 32, (ULONG)getBig(q + 10, 4));
    return;
  case 0x28:
  case 0x2a:
  case 0x88:
  case 0x8a:
    big = q[0] >= 0x80;
    write = q[0] & 2 ? TRUE : FALSE;
    if (s->CdbLength < (big ? 16 : 10))
      break;
    lba = getBig(q + 2, big ? 8 : 4);
    count = (ULONG)getBig(q + (big ? 10 : 7), big ? 4 : 2);
    if (!count && !s->DataTransferLength) {
      success(s, 0);
      return;
    }
    if (lba >= SECTORS_TOTAL || count > SECTORS_TOTAL - lba) {
      failScsi(s, 5, 0x21);
      return;
    }
    if (count > DIAG.Extras[12])
      DIAG.Extras[12] = count;
    if (!buf || !count || count > 32768 || s->DataTransferLength != count * 512 ||
        (s->SrbFlags & (SRB_FLAGS_DATA_IN | SRB_FLAGS_DATA_OUT)) !=
            (write ? SRB_FLAGS_DATA_OUT : SRB_FLAGS_DATA_IN)) {
      DIAG.Extras[13] = s->SrbFlags;
      DIAG.Extras[14] = s->DataTransferLength;
      DIAG.Extras[15] = count;
      DIAG.Extras[16] = (ULONG)lba;
      DIAG.Extras[17] = s->CdbLength;
      DIAG.Extras[22] = buf != NULL;
      DIAG.Extras[23]++;
      break;
    }
    DIAG.LastLba = (ULONG)lba;
    DIAG.LastSize = count;
    rc = EFI_SUCCESS;
    for (ULONG offset = 0; offset < count; offset += 256) {
      rc = accessVolume(c, lba + offset, min(256U, count - offset), buf + offset * 512, write);
      if (rc != EFI_SUCCESS)
        break;
    }
    if (rc) {
      DIAG.Status = rc;
      failScsi(s, 3, write ? 0x0c : 0x11);
    } else
      success(s, count * 512);
    return;
  default:
    failScsi(s, 5, 0x20);
    return;
  }
  failScsi(s, 5, 0x24);
}
