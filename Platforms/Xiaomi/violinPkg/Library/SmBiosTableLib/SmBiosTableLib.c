#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/SmBiosTableLib.h>

#define VIOLIN_PHYSICAL_RAM_BYTES  (12ULL * SIZE_1GB)
#define VIOLIN_BANK1_BASE          0x100000000ULL

VOID
PlatformUpdateSmBiosTables (
  IN OUT EFI_SMBIOS_TABLES  *SmBiosTables
  )
{
  if (SmBiosTables == NULL) {
    return;
  }

  if (SmBiosTables->Type16 != NULL) {
    SmBiosTables->Type16->Table.MaximumCapacity         = (UINT32)(VIOLIN_PHYSICAL_RAM_BYTES / SIZE_1KB);
    SmBiosTables->Type16->Table.ExtendedMaximumCapacity = 0;
  }

  if (SmBiosTables->Type17 != NULL) {
    SmBiosTables->Type17->Table.Size         = (UINT16)(VIOLIN_PHYSICAL_RAM_BYTES / SIZE_1MB);
    SmBiosTables->Type17->Table.ExtendedSize = 0;
    SmBiosTables->Type17->Table.VolatileSize = VIOLIN_PHYSICAL_RAM_BYTES;
  }

  if (SmBiosTables->Type19 != NULL) {
    SmBiosTables->Type19->Table.StartingAddress = (UINT32)(VIOLIN_BANK1_BASE / SIZE_1KB);
    SmBiosTables->Type19->Table.EndingAddress   = (UINT32)((VIOLIN_BANK1_BASE + VIOLIN_PHYSICAL_RAM_BYTES - 1ULL) / SIZE_1KB);
  }
}

VOID
PlatformSmBiosCleanUp (
  IN OUT EFI_SMBIOS_TABLES  *SmBiosTables
  )
{
  (VOID)SmBiosTables;
}
