## @file
#  Xring O1 SoC Common DSC Include.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  USE_PHYSICAL_TIMER = 0

!include SiliciumPkg/SiliciumPkg.dsc.inc

[BuildOptions]
  *_*_AARCH64_CC_FLAGS = -march=armv9.2-a+crypto+rcpc -fno-stack-protector -Wno-sometimes-uninitialized -Wno-unused-const-variable -Wno-deprecated-non-prototype

[PcdsFixedAtBuild]
  # ACPI
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemId|"XRING "
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemTableId|0x314F474E495258
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemRevision|0x00000001

  # CPU (Xring O1: 2+4+2+2 = 10 cores, 4 clusters)
  gArmPlatformTokenSpaceGuid.PcdCoreCount|10
  gArmPlatformTokenSpaceGuid.PcdClusterCount|4

  # GICv3
  gArmTokenSpaceGuid.PcdGicDistributorBase|0xEBC00000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0xEBC80000

  # ARM Generic Timer PPIs (from live FDT: sec=29, phys=30, virt=27, hyp=26)
  gArmTokenSpaceGuid.PcdArmArchTimerSecIntrNum|29
  gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|30
  gArmTokenSpaceGuid.PcdArmArchTimerVirtIntrNum|27
  gArmTokenSpaceGuid.PcdArmArchTimerHypIntrNum|26

  # SMBIOS
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosProcessorModel|"Xring O1 @ 3.90 GHz"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosProcessorPartNumber|"O1"

[LibraryClasses]
  NonDiscoverableDeviceRegistrationLib|MdeModulePkg/Library/NonDiscoverableDeviceRegistrationLib/NonDiscoverableDeviceRegistrationLib.inf
!if $(TARGET) == DEBUG
  SerialPortLib|O1Pkg/Library/O1RamLogLib/O1RamLogLib.inf
  DebugLib|MdePkg/Library/BaseDebugLibSerialPort/BaseDebugLibSerialPort.inf
!endif
