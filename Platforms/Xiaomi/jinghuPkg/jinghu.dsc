## @file
#  Xiaomi Pad 7 Ultra (jinghu / XRING O1) Platform DSC — v74 (10-Core SMP + 12 GiB RAM).
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  PLATFORM_NAME                  = jinghu
  PLATFORM_GUID                  = B2C3D4E5-F607-4890-9123-456789ABCD02
  PLATFORM_VERSION               = 0.2
  DSC_SPECIFICATION              = 0x0001001C
  OUTPUT_DIRECTORY               = Build/jinghuPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = jinghuPkg/jinghu.fdf

!include O1Pkg/O1Pkg.dsc.inc

[PcdsFixedAtBuild]
  # Bank 1 System Memory Base (Full 8 GiB Bank 1 on 12 GiB LPDDR5X)
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x100000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x200000000

  # UEFI Stack (Bank 1)
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0x100400000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  # SMBIOS
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Xiaomi"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Pad 7 Ultra"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"jinghu"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"25032RP42C"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"O1"

  # Framebuffer (jinghu: 3200x2136 landscape or 2136x3200 portrait; O1GopDxe auto-detects from Mixer0)
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|3200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2136
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  # O1 Hardware Bases
  gO1PkgTokenSpaceGuid.PcdO1DpuBase|0xE7000000
  gO1PkgTokenSpaceGuid.PcdO1DefaultFbBase|0x29BFF000
  gO1PkgTokenSpaceGuid.PcdO1SpmiBase|0xE0001000
  gO1PkgTokenSpaceGuid.PcdO1SpmiChannel|1
  gO1PkgTokenSpaceGuid.PcdO1RamoopsConsoleBase|0xA00C0000
  gO1PkgTokenSpaceGuid.PcdO1RamoopsConsoleSize|0x00040000
  gO1PkgTokenSpaceGuid.PcdO1UsbOtgEnGpio7Bit|14

  # Multi-boot menu handles its own 5s countdown
  gO1PkgTokenSpaceGuid.PcdO1MenuTitle|"XIAOMI PAD 7 ULTRA - MULTI BOOT (BY AYYY)"
  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0

[LibraryClasses]
  MemoryMapLib|jinghuPkg/Library/MemoryMapLib/MemoryMapLib.inf
  SmBiosTableLib|jinghuPkg/Library/SmBiosTableLib/SmBiosTableLib.inf
  RngLib|MdeModulePkg/Library/BaseRngLibTimerLib/BaseRngLibTimerLib.inf
  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf
  DeviceBootManagerLib|O1Pkg/Library/O1MultiBootMenuLib/O1MultiBootMenuLib.inf
  PlatformBootOptionsLib|O1Pkg/Library/O1BootOptionsLib/O1BootOptionsLib.inf

[Components]
  O1Pkg/Drivers/O1GopDxe/O1GopDxe.inf
  O1Pkg/Drivers/O1PmicKeyDxe/O1PmicKeyDxe.inf
  O1Pkg/Drivers/O1FdtDxe/O1FdtDxe.inf
  O1Pkg/Drivers/O1AcpiDxe/O1AcpiDxe.inf
  O1Pkg/Drivers/O1UfsDxe/O1UfsDxe.inf
  O1Pkg/Applications/O1AndroidBoot/O1AndroidBoot.inf
  O1Pkg/Applications/O1LinuxBoot/O1LinuxBoot.inf
