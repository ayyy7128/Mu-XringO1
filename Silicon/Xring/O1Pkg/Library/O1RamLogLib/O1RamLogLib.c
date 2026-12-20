#include <Base.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/PcdLib.h>
#include <Library/SerialPortLib.h>

#define PERSISTENT_RAM_SIG 0x43474244U /* "DBGC" */

typedef struct {
  UINT32  Sig;
  UINT32  Start;
  UINT32  Size;
  UINT8   Data[];
} PERSISTENT_RAM_BUFFER;

STATIC
UINT32
BufCapacity (
  IN UINT32  RegionSize
  )
{
  return (RegionSize > sizeof (PERSISTENT_RAM_BUFFER)) ? (RegionSize - sizeof (PERSISTENT_RAM_BUFFER)) : 0;
}

EFI_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
  UINT64                          Base;
  UINT32                          Size;
  UINT32                          Cap;
  volatile PERSISTENT_RAM_BUFFER  *Buf;

  Base = FixedPcdGet64 (PcdO1RamoopsConsoleBase);
  Size = FixedPcdGet32 (PcdO1RamoopsConsoleSize);
  Cap  = BufCapacity (Size);
  if ((Base == 0) || (Cap == 0)) {
    return EFI_SUCCESS;
  }

  Buf = (volatile PERSISTENT_RAM_BUFFER *)(UINTN)Base;
  if ((Buf->Sig != PERSISTENT_RAM_SIG) || (Buf->Start >= Cap) || (Buf->Size > Cap)) {
    Buf->Sig   = PERSISTENT_RAM_SIG;
    Buf->Start = 0;
    Buf->Size  = 0;
    WriteBackDataCacheRange ((VOID *)(UINTN)Buf, sizeof (*Buf));
    ArmDataSynchronizationBarrier ();
  }

  return EFI_SUCCESS;
}

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  UINT64                          Base;
  UINT32                          Size;
  UINT32                          Cap;
  volatile PERSISTENT_RAM_BUFFER  *Buf;
  UINTN                           Idx;
  UINT32                          Pos;
  BOOLEAN                         IrqState;

  if ((Buffer == NULL) || (NumberOfBytes == 0)) {
    return 0;
  }

  Base = FixedPcdGet64 (PcdO1RamoopsConsoleBase);
  Size = FixedPcdGet32 (PcdO1RamoopsConsoleSize);
  Cap  = BufCapacity (Size);
  if ((Base == 0) || (Cap == 0)) {
    return NumberOfBytes;
  }

  IrqState = ArmGetInterruptState ();
  if (IrqState) {
    ArmDisableInterrupts ();
  }

  Buf = (volatile PERSISTENT_RAM_BUFFER *)(UINTN)Base;
  if ((Buf->Sig != PERSISTENT_RAM_SIG) || (Buf->Start >= Cap) || (Buf->Size > Cap)) {
    Buf->Sig   = PERSISTENT_RAM_SIG;
    Buf->Start = 0;
    Buf->Size  = 0;
  }

  Pos = Buf->Start;
  for (Idx = 0; Idx < NumberOfBytes; Idx++) {
    Buf->Data[Pos] = Buffer[Idx];
    Pos++;
    if (Pos >= Cap) {
      Pos = 0;
    }
    if (Buf->Size < Cap) {
      Buf->Size++;
    }
  }
  Buf->Start = Pos;
  MemoryFence ();
  ArmDataSynchronizationBarrier ();

  if (IrqState) {
    ArmEnableInterrupts ();
  }
  return NumberOfBytes;
}

UINTN
EFIAPI
SerialPortRead (
  OUT UINT8  *Buffer,
  IN  UINTN  NumberOfBytes
  )
{
  return 0;
}

BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  return FALSE;
}

EFI_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32  Control
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32  *Control
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64              *BaudRate,
  IN OUT UINT32              *ReceiveFifoDepth,
  IN OUT UINT32              *Timeout,
  IN OUT EFI_PARITY_TYPE     *Parity,
  IN OUT UINT8               *DataBits,
  IN OUT EFI_STOP_BITS_TYPE  *StopBits
  )
{
  return EFI_UNSUPPORTED;
}
