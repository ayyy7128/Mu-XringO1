## @file
#  Xiaomi 15S Pro (dijun / XRING O1) Platform DSC — v5 (10-Core SMP + 16 GiB RAM).
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  PLATFORM_NAME                  = dijun
  PLATFORM_GUID                  = C3D4E5F6-0718-4901-A234-56789ABCDE02
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x0001001C
  OUTPUT_DIRECTORY               = Build/dijunPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = dijunPkg/dijun.fdf
  DEFINE ENABLE_MACOS            = 0

!include O1Pkg/O1Pkg.dsc.inc

[PcdsFixedAtBuild]
  # Bank 1 System Memory Base (Full 12 GiB Bank 1 on 16 GiB LPDDR5T)
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x100000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x300000000

  # UEFI Stack (Bank 1)
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0x100400000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  # SMBIOS
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Xiaomi"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Xiaomi 15S Pro"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"dijun"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"25042PN24C"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"O1"

  # Framebuffer (dijun: 1440x3200 portrait Cmd Mode; O1GopDxe expands RCH9 5600->5760)
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1440
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|3200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  # O1 Hardware Bases
  gO1PkgTokenSpaceGuid.PcdO1DpuBase|0xE7000000
  gO1PkgTokenSpaceGuid.PcdO1DefaultFbBase|0x2B819000
  gO1PkgTokenSpaceGuid.PcdO1SpmiBase|0xE0001000
  gO1PkgTokenSpaceGuid.PcdO1SpmiChannel|1
  gO1PkgTokenSpaceGuid.PcdO1RamoopsConsoleBase|0xA00C0000
  gO1PkgTokenSpaceGuid.PcdO1RamoopsConsoleSize|0x00040000
  gO1PkgTokenSpaceGuid.PcdO1UsbOtgEnGpio7Bit|15

  # Multi-boot menu handles its own 5s countdown
  gO1PkgTokenSpaceGuid.PcdO1MenuTitle|"XIAOMI 15S PRO - MULTI BOOT (BY AYYY)"
  gO1PkgTokenSpaceGuid.PcdO1MenuDeviceName|"Xiaomi 15S Pro"
  gO1PkgTokenSpaceGuid.PcdO1MenuShowLinux|FALSE
!if $(ENABLE_MACOS) == 1
  gO1PkgTokenSpaceGuid.PcdO1MenuShowMacOs|TRUE
!else
  gO1PkgTokenSpaceGuid.PcdO1MenuShowMacOs|FALSE
!endif
  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0

[LibraryClasses]
  MemoryMapLib|dijunPkg/Library/MemoryMapLib/MemoryMapLib.inf
  SmBiosTableLib|dijunPkg/Library/SmBiosTableLib/SmBiosTableLib.inf
  RngLib|MdeModulePkg/Library/BaseRngLibTimerLib/BaseRngLibTimerLib.inf
  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf
  DeviceBootManagerLib|O1Pkg/Library/O1MultiBootMenuLib/O1MultiBootMenuLib.inf
  PlatformBootOptionsLib|O1Pkg/Library/O1BootOptionsLib/O1BootOptionsLib.inf
!if $(ENABLE_MACOS) == 1
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf
!endif

[Components]
  O1Pkg/Drivers/O1GopDxe/O1GopDxe.inf
  O1Pkg/Drivers/O1PmicKeyDxe/O1PmicKeyDxe.inf
  O1Pkg/Drivers/O1FdtDxe/O1FdtDxe.inf
  O1Pkg/Drivers/O1AcpiDxe/O1AcpiDxe.inf
  O1Pkg/Drivers/O1UfsDxe/O1UfsDxe.inf
  O1Pkg/Applications/O1AndroidBoot/O1AndroidBoot.inf
  O1Pkg/Applications/O1LinuxBoot/O1LinuxBoot.inf
!if $(ENABLE_MACOS) == 1
  DarwinBootPkg/Driver/DarwinBoot.inf
  UniXNUPkg/Application/UniXNU/UniXNU.inf
!endif
