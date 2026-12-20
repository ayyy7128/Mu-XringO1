#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define O1_FDT_HANDOFF_BASE   0x100480000ULL
#define O1_FDT_HANDOFF_MAGIC  0x313030544446314FULL

EFI_STATUS
EFIAPI
O1FdtDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  volatile UINT64       *Handoff;
  UINT64                FdtPa;
  UINTN                 FdtSize;
  EFI_PHYSICAL_ADDRESS  CopyAddr;
  EFI_STATUS            Status;

  Handoff = (volatile UINT64 *)(UINTN)O1_FDT_HANDOFF_BASE;
  if (Handoff[0] != O1_FDT_HANDOFF_MAGIC) {
    DEBUG ((DEBUG_ERROR, "[O1Fdt] Handoff magic mismatch: 0x%lx\n", Handoff[0]));
    return EFI_NOT_FOUND;
  }

  FdtPa = Handoff[1];
  if ((FdtPa == 0) || (FdtCheckHeader ((VOID *)(UINTN)FdtPa) != 0)) {
    DEBUG ((DEBUG_ERROR, "[O1Fdt] Invalid FDT at 0x%lx\n", FdtPa));
    return EFI_NOT_FOUND;
  }

  FdtSize = FdtTotalSize ((VOID *)(UINTN)FdtPa);
  if ((FdtSize < sizeof (FDT_HEADER)) || (FdtSize > SIZE_2MB)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Status = gBS->AllocatePages (AllocateAnyPages, EfiBootServicesData, EFI_SIZE_TO_PAGES (FdtSize), &CopyAddr);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  CopyMem ((VOID *)(UINTN)CopyAddr, (VOID *)(UINTN)FdtPa, FdtSize);
  Status = gBS->InstallConfigurationTable (&gFdtTableGuid, (VOID *)(UINTN)CopyAddr);
  DEBUG ((DEBUG_ERROR, "[O1Fdt] Installed FDT PA=0x%lx -> 0x%lx (%u B): %r\n", FdtPa, CopyAddr, (UINT32)FdtSize, Status));
  return Status;
}
