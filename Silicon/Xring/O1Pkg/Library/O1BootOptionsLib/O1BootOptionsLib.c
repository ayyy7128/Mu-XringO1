// SPDX-License-Identifier: BSD-2-Clause-Patent

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PlatformBootOptionsLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootManagerLib.h>

extern EFI_GUID gO1AndroidBootFileGuid;

VOID
GetPlatformBootOptions (
  OUT EFI_PLATFORM_BOOT_OPTION **BootOption,
  OUT UINT8                     *BootOptionCount
  )
{
  EFI_PLATFORM_BOOT_OPTION  *List;
  CHAR8                     *Suffix;
  CHAR16                    *AppName;

  List = AllocateZeroPool (sizeof (EFI_PLATFORM_BOOT_OPTION));
  AppName = AllocateZeroPool (64 * sizeof (CHAR16));
  if (List == NULL || AppName == NULL) {
    if (List != NULL) {
      FreePool (List);
    }
    if (AppName != NULL) {
      FreePool (AppName);
    }
    *BootOption      = NULL;
    *BootOptionCount = 0;
    return;
  }

  Suffix                = (CHAR8 *)FixedPcdGetPtr (PcdO1AndroidSlotSuffix);
  UnicodeSPrint (AppName, 64 * sizeof (CHAR16), L"Android (HyperOS Slot _%c)", (UINTN)Suffix[1]);
  List[0].AppName       = AppName;
  List[0].AppGuid       = &gO1AndroidBootFileGuid;
  List[0].LoadAttribute = LOAD_OPTION_ACTIVE;

  *BootOption      = List;
  *BootOptionCount = 1;
}
