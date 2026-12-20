#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/SmBiosTableLib.h>

#define DIJUN_PHYSICAL_RAM_BYTES  (16ULL * SIZE_1GB)
#define DIJUN_BANK1_BASE          0x100000000ULL

VOID
PlatformUpdateSmBiosTables (
  IN OUT EFI_SMBIOS_TABLES  *SmBiosTables
  )
{
  if (SmBiosTables == NULL) {
    return;
  }

  if (SmBiosTables->Type16 != NULL) {
    SmBiosTables->Type16->Table.MaximumCapacity         = (UINT32)(DIJUN_PHYSICAL_RAM_BYTES / SIZE_1KB);
    SmBiosTables->Type16->Table.ExtendedMaximumCapacity = 0;
  }

  if (SmBiosTables->Type17 != NULL) {
    SmBiosTables->Type17->Table.Size         = (UINT16)(DIJUN_PHYSICAL_RAM_BYTES / SIZE_1MB);
    SmBiosTables->Type17->Table.ExtendedSize = 0;
    SmBiosTables->Type17->Table.VolatileSize = DIJUN_PHYSICAL_RAM_BYTES;
  }

  if (SmBiosTables->Type19 != NULL) {
    SmBiosTables->Type19->Table.StartingAddress = (UINT32)(DIJUN_BANK1_BASE / SIZE_1KB);
    SmBiosTables->Type19->Table.EndingAddress   = (UINT32)((DIJUN_BANK1_BASE + DIJUN_PHYSICAL_RAM_BYTES - 1ULL) / SIZE_1KB);
  }
}

VOID
PlatformSmBiosCleanUp (
  IN OUT EFI_SMBIOS_TABLES  *SmBiosTables
  )
{
  (VOID)SmBiosTables;
}
