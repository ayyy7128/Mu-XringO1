// SPDX-License-Identifier: BSD-2-Clause-Patent

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PlatformBootOptionsLib.h>
#include <Library/UefiBootManagerLib.h>

extern EFI_GUID gO1AndroidBootFileGuid;

VOID
GetPlatformBootOptions (
  OUT EFI_PLATFORM_BOOT_OPTION **BootOption,
  OUT UINT8                     *BootOptionCount
  )
{
  EFI_PLATFORM_BOOT_OPTION  *List;

  List = AllocateZeroPool (sizeof (EFI_PLATFORM_BOOT_OPTION));
  if (List == NULL) {
    *BootOption      = NULL;
    *BootOptionCount = 0;
    return;
  }

  List[0].AppName       = L"Android (HyperOS Slot _a)";
  List[0].AppGuid       = &gO1AndroidBootFileGuid;
  List[0].LoadAttribute = LOAD_OPTION_ACTIVE;

  *BootOption      = List;
  *BootOptionCount = 1;
}
