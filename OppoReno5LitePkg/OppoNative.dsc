## @file
# Original experimental platform composition. Generic UEFI/ARM services are EDK2 core.
# SPDX-License-Identifier: BSD-2-Clause
##
[Defines]
  PLATFORM_NAME = OppoNative
  PLATFORM_GUID = 54154669-3897-4fc7-9918-df552715fd43
  PLATFORM_VERSION = 0.1
  DSC_SPECIFICATION = 0x0001001B
  OUTPUT_DIRECTORY = .build/OppoNative
  SUPPORTED_ARCHITECTURES = AARCH64
  BUILD_TARGETS = RELEASE
  SKUID_IDENTIFIER = DEFAULT
  FLASH_DEFINITION = OppoReno5LitePkg/OppoNative.fdf
  DEFINE OPPO_CPU_START_LAB = FALSE
  DEFINE OPPO_ENTRY_PROBE = FALSE
  DEFINE OPPO_MMU_PROBE = FALSE
  DEFINE OPPO_LK_MEMORY_PROBE = FALSE
  DEFINE OPPO_ISOLATION_PROBE = FALSE
  DEFINE OPPO_SPM_PROBE = FALSE
  DEFINE OPPO_RAM_PAGE_LAB = FALSE
  DEFINE OPPO_RAM_GAP_LAB = FALSE
  DEFINE OPPO_RAM_TAIL_LAB = FALSE
  DEFINE OPPO_RAM_SWEEP_LAB = FALSE
  DEFINE OPPO_DISPLAY_PROBE = FALSE
  DEFINE OPPO_SD_READ_LAB = FALSE
  DEFINE OPPO_SD_BOOT_LAB = FALSE
  DEFINE OPPO_SD_POWER_LAB = FALSE
  DEFINE OPPO_EXTRA_MEMORY_LAB = FALSE
  DEFINE OPPO_RAM_HANDOFF_LAB = FALSE
  DEFINE OPPO_LINUX_RAM_LAB = FALSE
  DEFINE OPPO_LINUX_TAIL_LAB = FALSE
  DEFINE OPPO_LINUX_HIGH_LAB = FALSE
  DEFINE OPPO_LINUX_RANK_LAB = FALSE
  DEFINE OPPO_LINUX_PREFIX_LAB = FALSE
  DEFINE OPPO_LINUX_EDGE_LAB = FALSE
  DEFINE OPPO_LINUX_SLOT_LAB = FALSE
  DEFINE OPPO_LINUX_GRAIN_LAB = FALSE
  DEFINE OPPO_LINUX_AUDIT_LAB = FALSE
  DEFINE OPPO_OS_RAM_LAB = FALSE
  DEFINE OPPO_SD_FAST_READ_LAB = FALSE
  DEFINE OPPO_SD_STREAM_LAB = FALSE
  DEFINE OPPO_SD_SMALL_FAT = FALSE
  DEFINE OPPO_SD_RATE_LAB = FALSE
  DEFINE OPPO_SD_PACE_LAB = FALSE
  DEFINE OPPO_SD_BURST_LAB = FALSE
  DEFINE OPPO_SD_DMA_LAB = FALSE
  DEFINE OPPO_WINPE_LAB = FALSE
  DEFINE OPPO_WINPE_OPAQUE = FALSE
  DEFINE OPPO_WINDOWS_LAB = FALSE
  DEFINE OPPO_WINDOWS_PORT_LAB = FALSE
  DEFINE OPPO_WINDOWS_TOUCH_LAB = FALSE
  DEFINE OPPO_ACPI_PROFILE_LAB = FALSE
  DEFINE OPPO_ACPI_INSTALL_LAB = FALSE
  DEFINE OPPO_CPU_PROFILE_LAB = FALSE
  DEFINE OPPO_SD_ACPI_BOOT_LAB = FALSE

!include MdePkg/MdeLibs.dsc.inc

[BuildOptions]
!if $(OPPO_SD_DMA_LAB) == TRUE && $(OPPO_SD_BURST_LAB) != TRUE
  !error The isolated receive lab requires the BURST controls
!endif
!if $(OPPO_SD_BURST_LAB) == TRUE && $(OPPO_SD_PACE_LAB) != TRUE
  !error Grouped FIFO reads require the indexed High Speed lab
!endif
!if $(OPPO_SD_PACE_LAB) == TRUE && $(OPPO_SD_RATE_LAB) != TRUE
  !error MSDC1 High Speed comparison requires the reversible clock lab
!endif
!if $(OPPO_SD_RATE_LAB) == TRUE && $(OPPO_SD_SMALL_FAT) != TRUE
  !error MSDC1 rate comparison requires the isolated read-only FAT profile
!endif
!if $(OPPO_SD_SMALL_FAT) == TRUE && $(OPPO_SD_STREAM_LAB) != TRUE
  !error Read-only FAT cache policy requires the isolated SD stream lab
!endif
!if $(OPPO_LINUX_GRAIN_LAB) == TRUE
  !if $(OPPO_LINUX_SLOT_LAB) != TRUE || $(OPPO_LINUX_AUDIT_LAB) == TRUE
    !error GRAIN requires SLOT without AUDIT
  !endif
!endif
!if $(OPPO_LINUX_AUDIT_LAB) == TRUE && $(OPPO_LINUX_SLOT_LAB) != TRUE
  !error The full RAM audit requires the reviewed SLOT layout
!endif
!if $(OPPO_LINUX_SLOT_LAB) == TRUE
  !if $(OPPO_LINUX_EDGE_LAB) != TRUE || $(OPPO_ISOLATION_PROBE) == TRUE || $(OPPO_LINUX_TAIL_LAB) != TRUE
    !error The kernel workspace requires the full Linux edge profile
  !endif
!endif
!if $(OPPO_SPM_PROBE) == TRUE && $(OPPO_ISOLATION_PROBE) != TRUE
  !error SPM sampling requires the isolated LK observation path
!endif
!if $(OPPO_WINDOWS_TOUCH_LAB) == TRUE && $(OPPO_WINDOWS_PORT_LAB) != TRUE
  !error FT3518 requires the opt-in desktop disk miniport lab
!endif
!if $(OPPO_WINDOWS_PORT_LAB) == TRUE
  !if $(OPPO_WINDOWS_LAB) != TRUE || $(OPPO_WINPE_LAB) != TRUE
    !error The SD47 port requires the Windows desktop disk
  !endif
  !if $(OPPO_WINDOWS_TOUCH_LAB) == TRUE
    DEFINE OPPO_PORT_OPTIONS = -DOPPO_WINPE_LAB -DOPPO_WINDOWS_PORT_LAB -DOPPO_WINDOWS_TOUCH_LAB
  !else
    DEFINE OPPO_PORT_OPTIONS = -DOPPO_WINPE_LAB -DOPPO_WINDOWS_PORT_LAB
  !endif
!else
  DEFINE OPPO_PORT_OPTIONS = -DOPPO_WINPE_LAB
!endif
!if $(OPPO_WINDOWS_LAB) == TRUE && $(OPPO_WINPE_OPAQUE) != TRUE
  !error The desktop disk requires the complete opaque Windows profile
!endif
!if $(OPPO_WINPE_LAB) == TRUE
  !if $(OPPO_SD_BOOT_LAB) != TRUE || $(OPPO_SD_ACPI_BOOT_LAB) != TRUE || $(OPPO_SD_READ_LAB) != TRUE || $(OPPO_SD_POWER_LAB) != TRUE || $(OPPO_SD_FAST_READ_LAB) != TRUE || $(OPPO_SD_DMA_LAB) != TRUE
    !error WinPE requires ACPI and the complete read-only DMA path
  !endif
  !if $(OPPO_EXTRA_MEMORY_LAB) != TRUE || $(OPPO_OS_RAM_LAB) != TRUE || $(OPPO_LINUX_GRAIN_LAB) != TRUE || $(OPPO_LINUX_RANK_LAB) != TRUE || $(OPPO_LINUX_HIGH_LAB) != TRUE || $(OPPO_LINUX_PREFIX_LAB) == TRUE || $(OPPO_LINUX_RAM_LAB) == TRUE
    !error WinPE requires the conservative GRAIN memory profile without a Linux payload
  !endif
  !if $(OPPO_ENTRY_PROBE) == TRUE || $(OPPO_MMU_PROBE) == TRUE || $(OPPO_DISPLAY_PROBE) == TRUE || $(OPPO_LK_MEMORY_PROBE) == TRUE || $(OPPO_RAM_PAGE_LAB) == TRUE || $(OPPO_RAM_HANDOFF_LAB) == TRUE || $(OPPO_ACPI_PROFILE_LAB) == TRUE
    !error WinPE cannot run with an isolated probe
  !endif
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables $(OPPO_PORT_OPTIONS) -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_EDGE_LAB -DOPPO_LINUX_SLOT_LAB -DOPPO_LINUX_GRAIN_LAB -DOPPO_SD_STREAM_LAB -DOPPO_SD_RATE_LAB -DOPPO_SD_PACE_LAB -DOPPO_SD_BURST_LAB -DOPPO_SD_DMA_LAB
!elseif $(OPPO_SD_STREAM_LAB) == TRUE
  !if $(OPPO_SD_READ_LAB) != TRUE || $(OPPO_SD_POWER_LAB) != TRUE || $(OPPO_SD_FAST_READ_LAB) != TRUE
    !error SD stream requires the read, power and fast-read profiles
  !endif
  !if $(OPPO_SD_BOOT_LAB) == TRUE || $(OPPO_EXTRA_MEMORY_LAB) == TRUE || $(OPPO_OS_RAM_LAB) == TRUE || $(OPPO_ACPI_PROFILE_LAB) == TRUE || $(OPPO_SD_ACPI_BOOT_LAB) == TRUE || $(OPPO_RAM_PAGE_LAB) == TRUE || $(OPPO_LINUX_RAM_LAB) == TRUE
    !error SD stream cannot boot an OS or change the RAM profile
  !endif
  !if $(OPPO_ENTRY_PROBE) == TRUE || $(OPPO_MMU_PROBE) == TRUE || $(OPPO_DISPLAY_PROBE) == TRUE || $(OPPO_LK_MEMORY_PROBE) == TRUE || $(OPPO_ISOLATION_PROBE) == TRUE
    !error SD stream cannot run with a SEC probe
  !endif
  !if $(OPPO_SD_DMA_LAB) == TRUE
    GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_SD_STREAM_LAB -DOPPO_SD_RATE_LAB -DOPPO_SD_PACE_LAB -DOPPO_SD_BURST_LAB -DOPPO_SD_DMA_LAB
  !elseif $(OPPO_SD_BURST_LAB) == TRUE
    GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_SD_STREAM_LAB -DOPPO_SD_RATE_LAB -DOPPO_SD_PACE_LAB -DOPPO_SD_BURST_LAB
  !elseif $(OPPO_SD_PACE_LAB) == TRUE
    GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_SD_STREAM_LAB -DOPPO_SD_RATE_LAB -DOPPO_SD_PACE_LAB
  !elseif $(OPPO_SD_RATE_LAB) == TRUE
    GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_SD_STREAM_LAB -DOPPO_SD_RATE_LAB
  !else
    GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_SD_STREAM_LAB
  !endif
!elseif $(OPPO_ISOLATION_PROBE) == TRUE
  !if $(OPPO_LK_MEMORY_PROBE) != TRUE || $(OPPO_SD_READ_LAB) == TRUE || $(OPPO_RAM_PAGE_LAB) == TRUE
    !error Read-only isolation observation requires only the LK inventory
  !endif
  !if $(OPPO_SPM_PROBE) == TRUE
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_ISOLATION_PROBE -DOPPO_SPM_PROBE
  !else
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_ISOLATION_PROBE
  !endif
!elseif $(OPPO_LINUX_EDGE_LAB) == TRUE
  !if $(OPPO_LINUX_PREFIX_LAB) == TRUE || $(OPPO_LINUX_RANK_LAB) != TRUE || $(OPPO_LINUX_HIGH_LAB) != TRUE
    !error The edge profile requires the high and rank labs without the prefix lab
  !endif
  !if $(OPPO_LINUX_AUDIT_LAB) == TRUE
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_EDGE_LAB -DOPPO_LINUX_SLOT_LAB -DOPPO_LINUX_AUDIT_LAB
  !elseif $(OPPO_LINUX_GRAIN_LAB) == TRUE
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_EDGE_LAB -DOPPO_LINUX_SLOT_LAB -DOPPO_LINUX_GRAIN_LAB
  !elseif $(OPPO_LINUX_SLOT_LAB) == TRUE
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_EDGE_LAB -DOPPO_LINUX_SLOT_LAB
  !else
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_EDGE_LAB
  !endif
!elseif $(OPPO_LINUX_PREFIX_LAB) == TRUE
  !if $(OPPO_LINUX_RANK_LAB) != TRUE || $(OPPO_LINUX_HIGH_LAB) != TRUE
    !error The prefix profile requires the high and rank labs
  !endif
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB -DOPPO_LINUX_PREFIX_LAB
!elseif $(OPPO_LINUX_RANK_LAB) == TRUE
  !if $(OPPO_LINUX_HIGH_LAB) != TRUE
    !error The rank profile requires the high lab
  !endif
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB -DOPPO_LINUX_RANK_LAB
!elseif $(OPPO_LINUX_HIGH_LAB) == TRUE
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY -DOPPO_LINUX_HIGH_LAB
!elseif $(OPPO_LK_MEMORY_PROBE) == TRUE
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DOPPO_LK_CONSUMER_INVENTORY
!else
  GCC:*_*_*_CC_FLAGS = -fno-jump-tables
!endif
  GCC:*_*_*_DLINK_FLAGS = -z common-page-size=0x1000

[BuildOptions.common.EDKII.DXE_RUNTIME_DRIVER]
  GCC:*_*_*_DLINK_FLAGS = -z common-page-size=0x10000

[LibraryClasses]
  BaseLib|MdePkg/Library/BaseLib/BaseLib.inf
  BaseMemoryLib|MdePkg/Library/BaseMemoryLib/BaseMemoryLib.inf
  ArmLib|MdePkg/Library/ArmLib/ArmBaseLib.inf
  ArmMmuLib|UefiCpuPkg/Library/ArmMmuLib/ArmMmuBaseLib.inf
  ArmSmcLib|MdePkg/Library/ArmSmcLib/ArmSmcLib.inf
  ArmGenericTimerCounterLib|ArmPkg/Library/ArmGenericTimerVirtCounterLib/ArmGenericTimerVirtCounterLib.inf
  CacheMaintenanceLib|ArmPkg/Library/ArmCacheMaintenanceLib/ArmCacheMaintenanceLib.inf
  CpuExceptionHandlerLib|ArmPkg/Library/ArmExceptionLib/ArmExceptionLib.inf
  DefaultExceptionHandlerLib|ArmPkg/Library/DefaultExceptionHandlerLib/DefaultExceptionHandlerLib.inf
  IoLib|MdePkg/Library/BaseIoLibIntrinsic/BaseIoLibIntrinsic.inf
  TimerLib|ArmPkg/Library/ArmArchTimerLib/ArmArchTimerLib.inf
  SerialPortLib|MdePkg/Library/BaseSerialPortLibNull/BaseSerialPortLibNull.inf
  DebugLib|MdePkg/Library/BaseDebugLibNull/BaseDebugLibNull.inf
  DebugPrintErrorLevelLib|MdePkg/Library/BaseDebugPrintErrorLevelLib/BaseDebugPrintErrorLevelLib.inf
  DebugAgentLib|MdeModulePkg/Library/DebugAgentLibNull/DebugAgentLibNull.inf
  PerformanceLib|MdePkg/Library/BasePerformanceLibNull/BasePerformanceLibNull.inf
  PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
  PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  PeCoffLib|MdePkg/Library/BasePeCoffLib/BasePeCoffLib.inf
  PeCoffGetEntryPointLib|MdePkg/Library/BasePeCoffGetEntryPointLib/BasePeCoffGetEntryPointLib.inf
  PeCoffExtraActionLib|MdePkg/Library/BasePeCoffExtraActionLibNull/BasePeCoffExtraActionLibNull.inf
  UefiDecompressLib|MdePkg/Library/BaseUefiDecompressLib/BaseUefiDecompressLib.inf
  ExtractGuidedSectionLib|MdePkg/Library/DxeExtractGuidedSectionLib/DxeExtractGuidedSectionLib.inf
  HobLib|MdePkg/Library/DxeHobLib/DxeHobLib.inf
  MemoryAllocationLib|MdePkg/Library/UefiMemoryAllocationLib/UefiMemoryAllocationLib.inf
  UefiDriverEntryPoint|MdePkg/Library/UefiDriverEntryPoint/UefiDriverEntryPoint.inf
  UefiApplicationEntryPoint|MdePkg/Library/UefiApplicationEntryPoint/UefiApplicationEntryPoint.inf
  DxeCoreEntryPoint|MdePkg/Library/DxeCoreEntryPoint/DxeCoreEntryPoint.inf
  UefiLib|MdePkg/Library/UefiLib/UefiLib.inf
  UefiBootServicesTableLib|MdePkg/Library/UefiBootServicesTableLib/UefiBootServicesTableLib.inf
  UefiRuntimeServicesTableLib|MdePkg/Library/UefiRuntimeServicesTableLib/UefiRuntimeServicesTableLib.inf
  UefiRuntimeLib|MdePkg/Library/UefiRuntimeLib/UefiRuntimeLib.inf
  DxeServicesTableLib|MdePkg/Library/DxeServicesTableLib/DxeServicesTableLib.inf
  DxeServicesLib|MdePkg/Library/DxeServicesLib/DxeServicesLib.inf
  DevicePathLib|MdePkg/Library/UefiDevicePathLib/UefiDevicePathLib.inf
  ReportStatusCodeLib|MdePkg/Library/BaseReportStatusCodeLibNull/BaseReportStatusCodeLibNull.inf
  SecurityManagementLib|MdeModulePkg/Library/DxeSecurityManagementLib/DxeSecurityManagementLib.inf
  ImagePropertiesRecordLib|MdeModulePkg/Library/ImagePropertiesRecordLib/ImagePropertiesRecordLib.inf
  UefiHiiServicesLib|MdeModulePkg/Library/UefiHiiServicesLib/UefiHiiServicesLib.inf
  HiiLib|MdeModulePkg/Library/UefiHiiLib/UefiHiiLib.inf
  SortLib|MdeModulePkg/Library/UefiSortLib/UefiSortLib.inf
  BmpSupportLib|MdeModulePkg/Library/BaseBmpSupportLib/BaseBmpSupportLib.inf
  FrameBufferBltLib|MdeModulePkg/Library/FrameBufferBltLib/FrameBufferBltLib.inf
  FileHandleLib|MdePkg/Library/UefiFileHandleLib/UefiFileHandleLib.inf
  ShellLib|ShellPkg/Library/UefiShellLib/UefiShellLib.inf
  ShellCommandLib|ShellPkg/Library/UefiShellCommandLib/UefiShellCommandLib.inf
  HandleParsingLib|ShellPkg/Library/UefiHandleParsingLib/UefiHandleParsingLib.inf
  PciLib|MdePkg/Library/BasePciLibPciExpress/BasePciLibPciExpress.inf
  PciExpressLib|MdePkg/Library/BasePciExpressLib/BasePciExpressLib.inf
  AuthVariableLib|MdeModulePkg/Library/AuthVariableLibNull/AuthVariableLibNull.inf
  VarCheckLib|MdeModulePkg/Library/VarCheckLib/VarCheckLib.inf
  VariableFlashInfoLib|MdeModulePkg/Library/BaseVariableFlashInfoLib/BaseVariableFlashInfoLib.inf
  VariablePolicyLib|MdeModulePkg/Library/VariablePolicyLib/VariablePolicyLibRuntimeDxe.inf
  VariablePolicyHelperLib|MdeModulePkg/Library/VariablePolicyHelperLib/VariablePolicyHelperLib.inf
  TpmMeasurementLib|MdeModulePkg/Library/TpmMeasurementLibNull/TpmMeasurementLibNull.inf
  OppoFdtLib|OppoReno5LitePkg/Library/OppoFdtLib/OppoFdtLib.inf
  OppoAcpiProbeLib|OppoReno5LitePkg/Library/OppoAcpiProbeLib/OppoAcpiProbeLib.inf
  OppoAcpiLib|OppoReno5LitePkg/Library/OppoAcpiLib/OppoAcpiLib.inf
  OppoAcpiInstallLib|OppoReno5LitePkg/Library/OppoAcpiInstallLib/OppoAcpiInstallLib.inf
  OppoCpuProbeLib|OppoReno5LitePkg/Library/OppoCpuProbeLib/OppoCpuProbeLib.inf
  OppoPlatformLib|OppoReno5LitePkg/Library/OppoPlatformLib/OppoPlatformLib.inf
  OppoHandoffLib|OppoReno5LitePkg/Library/OppoHandoffLib/OppoHandoffLib.inf
  OppoFrameBufferLib|OppoReno5LitePkg/Library/OppoFrameBufferLib/OppoFrameBufferLib.inf
  OppoMemoryPlanLib|OppoReno5LitePkg/Library/OppoMemoryPlanLib/OppoMemoryPlanLib.inf
  OppoMsdcLib|OppoReno5LitePkg/Library/OppoMsdcLib/OppoMsdcLib.inf
  OppoSdPowerLib|OppoReno5LitePkg/Library/OppoSdPowerLib/OppoSdPowerLib.inf
  OppoBootLogLib|OppoReno5LitePkg/Library/OppoDebugLib/OppoBootLogLib.inf

[LibraryClasses.common.SEC]
  DebugLib|OppoReno5LitePkg/Library/OppoDebugLib/OppoDebugLib.inf
  PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
  HobLib|EmbeddedPkg/Library/PrePiHobLib/PrePiHobLib.inf
  MemoryAllocationLib|EmbeddedPkg/Library/PrePiMemoryAllocationLib/PrePiMemoryAllocationLib.inf
  PrePiLib|EmbeddedPkg/Library/PrePiLib/PrePiLib.inf
  PrePiHobListPointerLib|ArmPlatformPkg/Library/PrePiHobListPointerLib/PrePiHobListPointerLib.inf
  ExtractGuidedSectionLib|EmbeddedPkg/Library/PrePiExtractGuidedSectionLib/PrePiExtractGuidedSectionLib.inf

[LibraryClasses.common.DXE_CORE]
  DebugLib|OppoReno5LitePkg/Library/OppoDebugLib/OppoDebugCoreLib.inf
  HobLib|MdePkg/Library/DxeCoreHobLib/DxeCoreHobLib.inf
  MemoryAllocationLib|MdeModulePkg/Library/DxeCoreMemoryAllocationLib/DxeCoreMemoryAllocationLib.inf

[PcdsFeatureFlag]
  gOppoNativeTokenSpaceGuid.PcdNativeCpuStartLab|$(OPPO_CPU_START_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeLkMemoryProbe|$(OPPO_LK_MEMORY_PROBE)
  gOppoNativeTokenSpaceGuid.PcdNativeRamPageLab|$(OPPO_RAM_PAGE_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeRamGapLab|$(OPPO_RAM_GAP_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeRamTailLab|$(OPPO_RAM_TAIL_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeRamSweepLab|$(OPPO_RAM_SWEEP_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeDisplayProbe|$(OPPO_DISPLAY_PROBE)
  gOppoNativeTokenSpaceGuid.PcdNativeEntryProbe|$(OPPO_ENTRY_PROBE)
  gOppoNativeTokenSpaceGuid.PcdNativeMmuProbe|$(OPPO_MMU_PROBE)
  gOppoNativeTokenSpaceGuid.PcdNativeSdReadLab|$(OPPO_SD_READ_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeSdBootLab|$(OPPO_SD_BOOT_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeSdPowerLab|$(OPPO_SD_POWER_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeRamHandoffLab|$(OPPO_RAM_HANDOFF_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeLinuxRamLab|$(OPPO_LINUX_RAM_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeLinuxTailLab|$(OPPO_LINUX_TAIL_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeOsRamLab|$(OPPO_OS_RAM_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeExtraMemoryLab|$(OPPO_EXTRA_MEMORY_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeSdFastReadLab|$(OPPO_SD_FAST_READ_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeAcpiProfileLab|$(OPPO_ACPI_PROFILE_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeAcpiInstallLab|$(OPPO_ACPI_INSTALL_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeCpuProfileLab|$(OPPO_CPU_PROFILE_LAB)
  gOppoNativeTokenSpaceGuid.PcdNativeSdAcpiBootLab|$(OPPO_SD_ACPI_BOOT_LAB)
  gEmbeddedTokenSpaceGuid.PcdPrePiProduceMemoryTypeInformationHob|FALSE
  gArmTokenSpaceGuid.PcdRemapUnusedMemoryNx|FALSE
  gEfiMdeModulePkgTokenSpaceGuid.PcdHiiOsRuntimeSupport|FALSE
  gEfiShellPkgTokenSpaceGuid.PcdShellRequireHiiPlatform|TRUE

[PcdsFixedAtBuild]
  gArmTokenSpaceGuid.PcdFdBaseAddress|0x40080000
  gArmTokenSpaceGuid.PcdFdSize|0x800000
  gArmTokenSpaceGuid.PcdFvBaseAddress|0x40081000
  gArmTokenSpaceGuid.PcdFvSize|0x7ff000
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x43000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x4000000
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x0c000000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0x0c040000
  gArmTokenSpaceGuid.PcdGicInterruptInterfaceBase|0
  gArmTokenSpaceGuid.PcdMonitorConduitHvc|FALSE
  gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvModeEnable|TRUE
  gEfiMdeModulePkgTokenSpaceGuid.PcdVariableStoreSize|0x10000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageVariableSize|0x10000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"CPH2205 EDK2 Project"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareRevision|0x00000001
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVersionString|L"OPPO native experimental 0.1"
  gEfiShellPkgTokenSpaceGuid.PcdShellSupportLevel|3
  gEfiShellPkgTokenSpaceGuid.PcdShellPageBreakDefault|FALSE

[PcdsPatchableInModule]
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|0

[Components]
!if $(OPPO_WINPE_OPAQUE) == TRUE
  !if $(OPPO_WINPE_LAB) != TRUE
    !error Constant blending requires the complete WinPE lab
  !endif
  OppoReno5LitePkg/Sec/OppoSec.inf {
    <BuildOptions>
      GCC:*_*_*_CC_FLAGS = -DOPPO_WINPE_OPAQUE
  }
!else
  OppoReno5LitePkg/Sec/OppoSec.inf
!endif
  MdeModulePkg/Core/Dxe/DxeMain.inf
  MdeModulePkg/Universal/PCD/Dxe/Pcd.inf {
    <LibraryClasses>
      # The protocol producer must not depend on its own PCD protocol.
      PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
  }
  ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf
  ArmPkg/Drivers/TimerDxe/TimerDxe.inf
  MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf
  MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf
  EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf
  MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
  MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf
  MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf
  MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf
  MdeModulePkg/Universal/FvSimpleFileSystemDxe/FvSimpleFileSystemDxe.inf
  OppoReno5LitePkg/Drivers/OppoRuntimeDxe/OppoRuntimeDxe.inf
  OppoReno5LitePkg/Drivers/OppoGopDxe/OppoGopDxe.inf
!if $(OPPO_SD_READ_LAB) == TRUE
  OppoReno5LitePkg/Drivers/OppoSdDxe/OppoSdDxe.inf {
    <LibraryClasses>
      DebugLib|OppoReno5LitePkg/Library/OppoDebugLib/OppoDebugLib.inf
  }
  MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
!if $(OPPO_SD_SMALL_FAT) == TRUE
  OppoStreamFat/Fat.inf
!else
  FatPkg/EnhancedFatDxe/Fat.inf
!endif
!endif
  OppoReno5LitePkg/Drivers/OppoBdsDxe/OppoBdsDxe.inf {
!if $(OPPO_WINDOWS_LAB) == TRUE
    <BuildOptions>
      GCC:*_*_*_CC_FLAGS = -DOPPO_WINDOWS_LAB
!endif
    <LibraryClasses>
      DebugLib|OppoReno5LitePkg/Library/OppoDebugLib/OppoDebugLib.inf
  }
!if $(OPPO_RAM_HANDOFF_LAB) == TRUE
  OppoReno5LitePkg/Applications/RamHandoff/RamHandoff.inf
!endif
  ShellPkg/Application/Shell/Shell.inf {
    <LibraryClasses>
      DebugLib|OppoReno5LitePkg/Library/OppoDebugLib/OppoDebugLib.inf
      NULL|ShellPkg/Library/UefiShellLevel1CommandsLib/UefiShellLevel1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel2CommandsLib/UefiShellLevel2CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel3CommandsLib/UefiShellLevel3CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDriver1CommandsLib/UefiShellDriver1CommandsLib.inf
    <PcdsFixedAtBuild>
      # Shell installs its protocols in UefiMain, after library constructors.
      # Its explicit ShellInitialize must bind them after installation.
      gEfiShellPkgTokenSpaceGuid.PcdShellLibAutoInitialize|FALSE
  }
