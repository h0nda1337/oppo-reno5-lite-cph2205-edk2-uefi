// SPDX-License-Identifier: BSD-2-Clause
// Experimental boot storage for a single, nonpersistent CPH2205 lab disk.
#include <ntifs.h>
#include <storport.h>

#include "Trace.h"
#include "Port.h"
#include "Pio.h"
#include "Volume.h"
#include "Scsi47.h"

#include "Queue.h"

static ULONG Find(PVOID extension, PVOID context, PVOID bus, PVOID lower, PCHAR args,
                  PPORT_CONFIGURATION_INFORMATION p, PBOOLEAN again)
{
  CONTROLLER *c = extension;
  UNREFERENCED_PARAMETER(context);
  UNREFERENCED_PARAMETER(bus);
  UNREFERENCED_PARAMETER(lower);
  UNREFERENCED_PARAMETER(args);
  DIAG.Stage = 3;
  if (again)
    *again = FALSE;
  p->VirtualDevice = TRUE;
  DIAG.AccessCount = p->NumberOfAccessRanges;
  DIAG.InternalBus = p->AdapterInterfaceType;
  ULONG status, len = 0;
  PVOID adapter = NULL, pdo = NULL, bottom = NULL;
  CM_RESOURCE_LIST list;
  status = StorPortGetDeviceObjects(c, &adapter, &pdo, &bottom);
  if (status != STOR_STATUS_SUCCESS)
    DIAG.Status = status;
  if (status != STOR_STATUS_SUCCESS || !pdo)
    return SP_RETURN_NOT_FOUND;
  NTSTATUS r = IoGetDeviceProperty((PDEVICE_OBJECT)pdo, DevicePropertyBootConfigurationTranslated,
                                   sizeof list, &list, &len);
  DIAG.Extras[6] = (ULONG)r;
  DIAG.Extras[7] = len;
  if (!NT_SUCCESS(r) || len != sizeof list || list.Count != 1 ||
      list.List[0].PartialResourceList.Count != 1)
    return SP_RETURN_NOT_FOUND;
  PCM_PARTIAL_RESOURCE_DESCRIPTOR reg = &list.List[0].PartialResourceList.PartialDescriptors[0];
  DIAG.Extras[8] = reg->Type;
  DIAG.Extras[9] = list.List[0].InterfaceType;
  DIAG.Low = reg->u.Memory.Start.LowPart;
  DIAG.High = reg->u.Memory.Start.HighPart;
  DIAG.Size = reg->u.Memory.Length;
  if (reg->Type != CmResourceTypeMemory || reg->u.Memory.Start.QuadPart != 0x11240000 ||
      reg->u.Memory.Length != 0x10000)
    return SP_RETURN_NOT_FOUND;
  DIAG.Stage = 4;
  c->Regs = StorPortGetDeviceBase(c, p->AdapterInterfaceType, p->SystemIoBusNumber, reg->u.Memory.Start,
                                  reg->u.Memory.Length, FALSE);
  if (!c->Regs)
    return SP_RETURN_NOT_FOUND;
  DIAG.Stage = 5;
  DIAG.Mapped = 1;
  DIAG.Cfg = StorPortReadRegisterUlong(c, (PULONG)&c->Regs[0]);
  DIAG.Sdc = StorPortReadRegisterUlong(c, (PULONG)&c->Regs[0x30 / 4]);
  p->NumberOfBuses = 1;
  p->InitiatorBusId[0] = 7;
  p->MaximumNumberOfTargets = 1;
  p->MaximumNumberOfLogicalUnits = 1;
  p->MaximumTransferLength = MAX_TRANSFER;
  p->NumberOfPhysicalBreaks = 33;
  p->ScatterGather = TRUE;
  p->CachesData = FALSE;
  p->AlignmentMask = 3;
  p->SynchronizationModel = StorSynchronizeFullDuplex;
  p->MaxNumberOfIO = 16;
  p->MaxIOsPerLun = 8;
  return SP_RETURN_FOUND;
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
  HW_INITIALIZATION_DATA h;
  RtlZeroMemory(&h, sizeof h);
  DIAG.Stage = 1;
  h.HwInitializationDataSize = sizeof h;
  h.AdapterInterfaceType = Internal;
  h.SrbTypeFlags = SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK;
  h.AddressTypeFlags = ADDRESS_TYPE_FLAG_BTL8;
  h.HwInitialize = HwInit;
  h.HwFindAdapter = (PVOID)Find;
  h.HwStartIo = Submit;
  h.HwResetBus = BusReset;
  h.HwAdapterControl = Control;
  h.HwFreeAdapterResources = Cleanup;
  h.FeatureSupport = STOR_FEATURE_VIRTUAL_MINIPORT | STOR_FEATURE_ADAPTER_NOT_REQUIRE_IO_PORT |
                     STOR_FEATURE_ADAPTER_CONTROL_PRE_FINDADAPTER |
                     STOR_FEATURE_SET_ADAPTER_INTERFACE_TYPE;
  h.AutoRequestSense = TRUE;
  h.TaggedQueuing = FALSE;
  h.MultipleRequestPerLu = FALSE;
  h.DeviceExtensionSize = sizeof(CONTROLLER);
  h.SrbExtensionSize = 64;
  h.NumberOfAccessRanges = 1;
  h.MapBuffers = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;
  NTSTATUS status = (NTSTATUS)StorPortInitialize(driver, path, &h, NULL);
  DIAG.EntryStatus = (ULONG)status;
  if (DIAG.Stage == 1)
    DIAG.Stage = 2;
  return status;
}
