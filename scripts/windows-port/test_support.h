// SPDX-License-Identifier: BSD-2-Clause
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
typedef uint8_t UINT8, UCHAR, BOOLEAN;
typedef uint32_t UINT32, ULONG;
typedef int32_t LONG;
typedef uint64_t UINT64;
typedef size_t SIZE_T;
typedef void VOID, *PVOID;
#define CONST const
#define TRUE 1
#define FALSE 0
#define RtlCompareMemory(a, b, n) ((size_t)(memcmp((a), (b), (n)) ? 0 : (n)))
#define RtlCopyMemory memcpy
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define STOR_STATUS_SUCCESS 0
static int allocs, failat;
static int StorPortAllocatePool(void *c, ULONG n, ULONG tag, PVOID *p)
{
  assert(c && n > 0 && tag);
  if (failat && ++allocs == failat)
    return 1;
  *p = malloc(n);
  return *p ? 0 : 1;
}
#define StorPortFreePool(c, p) ((void)(c), free(p))
#define SRB_STATUS_SUCCESS 1
#define SRB_STATUS_ERROR 4
#define SRB_STATUS_DATA_OVERRUN 0x12
#define SRB_STATUS_AUTOSENSE_VALID 0x80
#define SRB_FLAGS_DISABLE_AUTOSENSE 0x20
#define SRB_FLAGS_DATA_IN 0x40
#define SRB_FLAGS_DATA_OUT 0x80
typedef uint16_t USHORT;
typedef struct {
  USHORT Length;
  UCHAR Function, PathId, TargetId, Lun, PnPAction;
  PVOID Buffer;
  unsigned Completed;
  UCHAR ScsiStatus, SrbStatus, CdbLength, SenseInfoBufferLength;
  ULONG SrbFlags, DataTransferLength;
  PVOID SenseInfoBuffer;
  UCHAR Cdb[16];
} SCSI_REQUEST_BLOCK, *PSCSI_REQUEST_BLOCK;
typedef ULONG *PULONG;
#define UNREFERENCED_PARAMETER(x) (void)(x)
static LONG InterlockedExchange(volatile LONG *p, LONG v)
{
  LONG old = *p;
  *p = v;
  return old;
}
#include "Trace.h"
#include "Port.h"
