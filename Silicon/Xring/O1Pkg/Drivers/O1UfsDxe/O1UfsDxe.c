/** @file
  XRING O1 warm legacy UFS, with LUN2 read + strictly ESP-window-gated write.
  No HCE, UIC, PHY, clock, crypto, MCQ or secure-LUN commands; every sector
  outside the GPT-verified unique EFI System Partition is hard write-protected.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Guid/EventGroup.h>
#include <Guid/Fdt.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>

#define O1_UFS_UEFI
#include "O1UfsTransport.h"
#include "O1UfsTask.h"

#define O1_UFS_HCI                   0xE1A40000ULL
#define O1_UFS_MCQ                   0xE1A43000ULL
#define O1_UFS_OPR                   0xE1A44000ULL
#define O1_UFS_SCTRL                 0xE1A50000ULL
#define O1_UFS_HSS1_CRG              0xE1A83000ULL
#define O1_UFS_SYS_CTRL              0xE0009000ULL
#define O1_UFS_LPIS_ACTRL            0xE1508000ULL
#define O1_UFS_HCI_BYTES             0x3000U
#define O1_UFS_QUEUE_CONFIG_BYTES    0x400U
#define O1_UFS_OPERATION_BYTES       0x1000U
#define O1_UFS_QUEUE_LIMIT           16U
#define O1_UFS_CAP                   0x00U
#define O1_UFS_IS                    0x20U
#define O1_UFS_IE                    0x24U
#define O1_UFS_HCS                   0x30U
#define O1_UFS_HCE                   0x34U
#define O1_UFS_UIC_CMD               0x90U
#define O1_UFS_UIC_ARG1              0x94U
#define O1_UFS_UIC_ARG2              0x98U
#define O1_UFS_UIC_ARG3              0x9CU
#define O1_UFS_UTRLBA                0x50U
#define O1_UFS_UTRLBAU               0x54U
#define O1_UFS_UTRLDBR               0x58U
#define O1_UFS_UTRLCLR               0x5CU
#define O1_UFS_UTRLRSR               0x60U
#define O1_UFS_UTMRLBA               0x70U
#define O1_UFS_UTMRLBAU              0x74U
#define O1_UFS_UTMRLDBR              0x78U
#define O1_UFS_UTMRLCLR              0x7CU
#define O1_UFS_UTMRLRSR              0x80U
#define O1_UFS_MEM_CFG               0x300U
#define O1_UFS_ERROR_MASK            0x70884U
#define O1_UFS_READY_MASK            0x0FU
#define O1_UFS_SCSI_LUN              2U
#define O1_UFS_NORMAL_LUNS           4U
#define O1_UFS_POLL_US               10U
#define O1_UFS_TIMEOUT_US            1000000U
#define O1_UFS_DMA_BYTES             0x45000U
#define O1_UFS_LIST_OFFSET           0x1000U
#define O1_UFS_UCD_OFFSET            0x2000U
#define O1_UFS_TASK_OFFSET           0x3000U
#define O1_UFS_DATA_OFFSET           0x4000U
#define O1_UFS_TAIL_OFFSET           0x44000U
#define O1_UFS_GUARD_BYTE            0xA5U

UINT64 EFIAPI O1UfsReadTranslation (IN UINTN Address, IN UINTN Write);

#pragma pack (1)
typedef struct {
  VENDOR_DEVICE_PATH        Controller;
  UFS_DEVICE_PATH           Ufs;
  EFI_DEVICE_PATH_PROTOCOL  End;
} O1_UFS_DEVICE_PATH;
#pragma pack ()

STATIC O1_UFS_DEVICE_PATH mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x78cc639d, 0x8199, 0x4941, { 0x86, 0x7a, 0x40, 0x98, 0xe1, 0xa4, 0x00, 0x00 } }
  },
  { { MESSAGING_DEVICE_PATH, MSG_UFS_DP, { sizeof (UFS_DEVICE_PATH), 0 } }, 0, O1_UFS_SCSI_LUN },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC EFI_PHYSICAL_ADDRESS mAllocation;
STATIC UINT32 mUfsProgressErrors;
STATIC UINT64 mLastDrawnMiB;
STATIC UINT8                *mDma;
STATIC UINT8                *mList;
STATIC UINT8                *mUcd;
STATIC UINT8                *mTask;
STATIC UINT8                *mData;
STATIC UINT64               mListPa;
STATIC UINT64               mUcdPa;
STATIC UINT64               mTaskPa;
STATIC UINT64               mDataPa;
STATIC UINT64               mOriginalList;
STATIC UINT64               mOriginalTaskList;
STATIC UINT32               mOriginalRun;
STATIC UINT32               mOriginalTaskRun;
STATIC UINT32               mSlots;
STATIC UINT8                mTag;
STATIC UINT32               mMask;
STATIC UINT64               mBootMpidr;
STATIC UINT64               mCommands;
STATIC UINT64               mReadBytes;
STATIC UINT64               mWriteBytes;
STATIC BOOLEAN              mEspWriteEnabled;
STATIC UINT64               mEspWriteStartLba;
STATIC UINT64               mEspWriteEndLba;
STATIC BOOLEAN              mWrittenSinceFlush;
/* Cumulative completed UEFI reads/writes, including preflight and repeated reads. */
STATIC BOOLEAN              mChanged;
STATIC BOOLEAN              mReady;
STATIC BOOLEAN              mBusy;
STATIC BOOLEAN              mExited;
STATIC BOOLEAN              mOutstanding;
STATIC BOOLEAN              mTaskOutstanding;
STATIC BOOLEAN              mQuarantined;
STATIC BOOLEAN              mTaskEngine;
STATIC EFI_EVENT            mExitEvent;
STATIC EFI_HANDLE           mHandle;
STATIC EFI_BLOCK_IO_MEDIA   mMedia;
STATIC UINT8                *mSelfTestBuffer;

STATIC
UINT32
ReadRegister (IN UINT32 Offset)
{
  return MmioRead32 ((UINTN)O1_UFS_HCI + Offset);
}

STATIC
VOID
WriteRegister (IN UINT32 Offset, IN UINT32 Value)
{
  MmioWrite32 ((UINTN)O1_UFS_HCI + Offset, Value);
  ArmDataSynchronizationBarrier ();
}

STATIC
VOID
LogMessage (IN CONST CHAR8 *Message)
{
  DEBUG ((DEBUG_ERROR, "%a", Message));
}

STATIC
VOID
LogRegister (IN CONST CHAR8 *Name, IN UINT32 Offset)
{
  CHAR8 Line[128];

  AsciiSPrint (Line, sizeof (Line), "O1UFSSTATE: %a off=%x value=%08x\r\n", Name, Offset, ReadRegister (Offset));
  LogMessage (Line);
}

/* Optional display is outside the transport critical section. Missing or failed
 * display updates do not change a completed read or prove lack of I/O progress.
 */
STATIC EFI_STATUS O1UfsProgressDraw (IN UINT64 NextLba) { (VOID)NextLba; return EFI_SUCCESS; }

STATIC
BOOLEAN
ValidResources (IN VOID *Fdt, IN INT32 Node)
{
  CONST UINT32 *Reg;
  INT32 Length;
  UINT64 Base;
  UINT64 Size;
  UINTN Index;
  BOOLEAN Hci = FALSE;
  BOOLEAN Mcq = FALSE;
  BOOLEAN Opr = FALSE;

  Reg = FdtGetProp (Fdt, Node, "reg", &Length);
  if (Reg == NULL || Length < 4 * 16 || Length > 5 * 16 || Length % 16 != 0) { return FALSE; }
  for (Index = 0; Index < (UINTN)Length / 4; Index += 4) {
    Base = ((UINT64)Fdt32ToCpu (Reg[Index]) << 32) | Fdt32ToCpu (Reg[Index + 1]);
    Size = ((UINT64)Fdt32ToCpu (Reg[Index + 2]) << 32) | Fdt32ToCpu (Reg[Index + 3]);
    if (Base == O1_UFS_HCI && Size == O1_UFS_HCI_BYTES) { Hci = TRUE; }
    if (Base == O1_UFS_MCQ && (Size == O1_UFS_QUEUE_CONFIG_BYTES || Size == 0x3000)) {
      Mcq = TRUE;
      if (Size == 0x3000) { Opr = TRUE; }
    }
    if (Base == O1_UFS_OPR && Size == O1_UFS_OPERATION_BYTES) { Opr = TRUE; }
  }
  return Hci && Mcq && Opr;
}

STATIC
BOOLEAN
ValidDmaContract (IN VOID *Fdt, IN INT32 Node)
{
  CONST VOID *Property;
  INT32 Length;
  INT32 Current;

  Property = FdtGetProp (Fdt, Node, "iommus", &Length);
  if (Property != NULL) { return FALSE; }
  for (Current = Node; Current >= 0; Current = FdtParentOffset (Fdt, Current)) {
    Property = FdtGetProp (Fdt, Current, "dma-ranges", &Length);
    if (Property != NULL && Length != 0) { return FALSE; }
  }
  // This matches the fixed normal-UFS platform, not dynamic DMA proof.
  return TRUE;
}

STATIC
BOOLEAN
LegacyState (VOID)
{
  UINT32 Queue;

  if ((ReadRegister (O1_UFS_HCE) & 3) != 1 || ReadRegister (O1_UFS_MEM_CFG) != 0 ||
      ReadRegister (O1_UFS_IE) != 0 || (ReadRegister (O1_UFS_HCS) & 0x3F) != O1_UFS_READY_MASK ||
      (ReadRegister (O1_UFS_IS) & O1_UFS_ERROR_MASK) != 0) { return FALSE; }
  if ((ReadRegister (O1_UFS_CAP) & 0x40000000U) != 0) {
    if ((ReadRegister (4) & 31) + 1 > O1_UFS_QUEUE_LIMIT) { return FALSE; }
    for (Queue = 0; Queue < O1_UFS_QUEUE_LIMIT; Queue++) {
      if (((MmioRead32 ((UINTN)O1_UFS_MCQ + Queue * 0x40) |
            MmioRead32 ((UINTN)O1_UFS_MCQ + Queue * 0x40 + 0x20)) & BIT31) != 0) { return FALSE; }
    }
  }
  return TRUE;
}

STATIC
EFI_STATUS
WaitRegister (IN UINT32 Offset, IN UINT32 Mask, IN UINT32 Expected)
{
  UINT32 Elapsed;

  for (Elapsed = 0; Elapsed < O1_UFS_TIMEOUT_US; Elapsed += O1_UFS_POLL_US) {
    if ((ReadRegister (Offset) & Mask) == Expected) { return EFI_SUCCESS; }
    MicroSecondDelay (O1_UFS_POLL_US);
  }
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
WaitMmio32 (
  IN UINTN  Address,
  IN UINT32 Mask,
  IN UINT32 Expected,
  IN UINT32 TimeoutUs
  )
{
  UINT32 Elapsed;

  for (Elapsed = 0; Elapsed < TimeoutUs; Elapsed += O1_UFS_POLL_US) {
    if ((MmioRead32 (Address) & Mask) == Expected) { return EFI_SUCCESS; }
    MicroSecondDelay (O1_UFS_POLL_US);
  }
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
UfsSendUic (
  IN UINT32  Opcode,
  OUT UINT32 *Result
  )
{
  EFI_STATUS Status;
  UINT32     Value;

  Value = ReadRegister (O1_UFS_IS);
  if ((Value & 0x400U) != 0) { WriteRegister (O1_UFS_IS, 0x400U); }
  Status = WaitMmio32 ((UINTN)O1_UFS_HCI + O1_UFS_HCS, 0x8U, 0x8U, 5000000U);
  if (EFI_ERROR (Status)) { return Status; }
  WriteRegister (O1_UFS_UIC_ARG1, 0);
  WriteRegister (O1_UFS_UIC_ARG2, 0);
  WriteRegister (O1_UFS_UIC_ARG3, 0);
  WriteRegister (O1_UFS_UIC_CMD, Opcode);
  Status = WaitMmio32 ((UINTN)O1_UFS_HCI + O1_UFS_IS, 0x400U, 0x400U, 10000000U);
  if (!EFI_ERROR (Status)) { WriteRegister (O1_UFS_IS, 0x400U); }
  if (Result != NULL) { *Result = ReadRegister (O1_UFS_UIC_ARG2); }
  return Status;
}

STATIC
EFI_STATUS
UfsLinkStartupRecovery (VOID)
{
  EFI_STATUS Status;
  EFI_STATUS UicStatus;
  UINT32     Attempt;
  UINT32     Hcs;
  UINT32     Result;
  CHAR8      Line[192];

  WriteRegister (O1_UFS_HCE, 1);
  Status = WaitRegister (O1_UFS_HCE, 1, 1);
  if (EFI_ERROR (Status)) { return Status; }
  for (Attempt = 0; Attempt < 3; Attempt++) {
    Result = 0;
    UicStatus = UfsSendUic (0x16, &Result);
    Hcs = ReadRegister (O1_UFS_HCS);
    AsciiSPrint (Line, sizeof (Line),
        "O1UFS: link attempt=%u uic=%Lx result=%08x hcs=%08x is=%08x\r\n",
        Attempt, (UINT64)UicStatus, Result, Hcs, ReadRegister (O1_UFS_IS));
    LogMessage (Line);
    if (!EFI_ERROR (UicStatus) && (Hcs & 1) != 0) { return EFI_SUCCESS; }
    UicStatus = UfsSendUic (0x14, &Result);
    if (EFI_ERROR (UicStatus)) { return UicStatus; }
    UicStatus = UfsSendUic (0x12, &Result);
    if (EFI_ERROR (UicStatus)) { return UicStatus; }
  }
  return EFI_TIMEOUT;
}

STATIC VOID MarkDma (IN UINT64 State) { (VOID)State; }

STATIC
BOOLEAN
GuardsIntact (VOID)
{
  UINTN Index;

  InvalidateDataCacheRange (mDma, EFI_PAGE_SIZE);
  InvalidateDataCacheRange (mDma + O1_UFS_TAIL_OFFSET, EFI_PAGE_SIZE);
  ArmDataSynchronizationBarrier ();
  for (Index = 0; Index < EFI_PAGE_SIZE; Index++) {
    if (mDma[Index] != O1_UFS_GUARD_BYTE || mDma[O1_UFS_TAIL_OFFSET + Index] != O1_UFS_GUARD_BYTE) {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC
VOID
Quarantine (IN CONST CHAR8 *Reason)
{
  CHAR8 Line[256];

  mReady = FALSE;
  mQuarantined = TRUE;
  MarkDma (2);
  AsciiSPrint (Line, sizeof (Line),
      "O1UFS: QUARANTINE %a dbr=%08x tm=%08x is=%08x; buffers retained; no reuse/retry/Android return\r\n",
      Reason, ReadRegister (O1_UFS_UTRLDBR), ReadRegister (O1_UFS_UTMRLDBR), ReadRegister (O1_UFS_IS));
  LogMessage (Line);
}

STATIC
VOID
HaltQuarantined (VOID)
{
  ArmDisableInterrupts ();
  ArmWriteCntvCtl (ArmReadCntvCtl () & ~1ULL);
  ArmWriteCntpCtl (ArmReadCntpCtl () & ~1ULL);
  CpuDeadLoop ();
  for (;;) { CpuPause (); }
}

STATIC
BOOLEAN
DisjointInheritedLists (IN UINT64 Allocation)
{
  UINT64 List;
  UINT64 TaskList;

  List = ReadRegister (O1_UFS_UTRLBA) | ((UINT64)ReadRegister (O1_UFS_UTRLBAU) << 32);
  TaskList = ReadRegister (O1_UFS_UTMRLBA) | ((UINT64)ReadRegister (O1_UFS_UTMRLBAU) << 32);
  if (Allocation > MAX_UINT64 - O1_UFS_DMA_BYTES || List == 0 || TaskList == 0 ||
      List > MAX_UINT64 - EFI_PAGE_SIZE || TaskList > MAX_UINT64 - EFI_PAGE_SIZE ||
      (List & 1023) != 0 || (TaskList & 1023) != 0) { return FALSE; }
  return !(Allocation < List + EFI_PAGE_SIZE && List < Allocation + O1_UFS_DMA_BYTES) &&
         !(Allocation < TaskList + EFI_PAGE_SIZE && TaskList < Allocation + O1_UFS_DMA_BYTES);
}

STATIC
EFI_STATUS
AllocateDma (VOID)
{
  EFI_STATUS Status;
  UINTN Offset;
  UINTN Write;
  UINT64 Par;
  UINT64 Pa;
  BOOLEAN Interrupts;
  CHAR8 Line[256];

  mAllocation = 0xFFFFFFFFULL;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType,
                              EFI_SIZE_TO_PAGES (O1_UFS_DMA_BYTES), &mAllocation);
  if (EFI_ERROR (Status)) {
    mAllocation = 0x1FFFFE000ULL;
    Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType,
                                EFI_SIZE_TO_PAGES (O1_UFS_DMA_BYTES), &mAllocation);
  }
  if (EFI_ERROR (Status)) { return Status; }
  if (!DisjointInheritedLists (mAllocation)) {
    Status = EFI_UNSUPPORTED;
    goto Reject;
  }
  mDma = (VOID *)(UINTN)mAllocation;
  // AT/PAR must not race an interrupt's translation instruction.
  Interrupts = ArmGetInterruptState ();
  ArmDisableInterrupts ();
  Status = EFI_SUCCESS;
  for (Offset = 0; Offset < O1_UFS_DMA_BYTES && !EFI_ERROR (Status); Offset += EFI_PAGE_SIZE) {
    for (Write = 0; Write < 2; Write++) {
      Par = O1UfsReadTranslation ((UINTN)mDma + Offset, Write);
      Pa = Par & 0x0000FFFFFFFFF000ULL;
      if ((Par & 1) != 0 || Pa != mAllocation + Offset || ((Par >> 56) & 0xFF) != 0xFF) {
        Status = EFI_UNSUPPORTED;
        break;
      }
    }
  }
  if (Interrupts) { ArmEnableInterrupts (); }
  if (EFI_ERROR (Status)) { goto Reject; }
  if ((ReadRegister (O1_UFS_CAP) & BIT24) == 0 && mAllocation + O1_UFS_DMA_BYTES > 0x100000000ULL) {
    Status = EFI_UNSUPPORTED;
    goto Reject;
  }
  mList = mDma + O1_UFS_LIST_OFFSET;
  mUcd = mDma + O1_UFS_UCD_OFFSET;
  mTask = mDma + O1_UFS_TASK_OFFSET;
  mData = mDma + O1_UFS_DATA_OFFSET;
  mListPa = mAllocation + O1_UFS_LIST_OFFSET;
  mUcdPa = mAllocation + O1_UFS_UCD_OFFSET;
  mTaskPa = mAllocation + O1_UFS_TASK_OFFSET;
  mDataPa = mAllocation + O1_UFS_DATA_OFFSET;
  if (O1UfsValidateUtrl (mListPa, mSlots) != O1_UFS_VALID) {
    Status = EFI_UNSUPPORTED;
    goto Reject;
  }
  SetMem (mDma, O1_UFS_DMA_BYTES, O1_UFS_GUARD_BYTE);
  ZeroMem (mList, 3 * EFI_PAGE_SIZE + O1_UFS_MAX_DATA_BYTES);
  for (Offset = 0; Offset < mSlots; Offset++) { O1UfsStoreLe32 (mList + Offset * 32 + 8, 0x0F); }
  WriteBackInvalidateDataCacheRange (mDma, O1_UFS_DMA_BYTES);
  ArmDataSynchronizationBarrier ();
  AsciiSPrint (Line, sizeof (Line),
      "O1UFS: DMA cpu-RW-pages=%u VA=PA=%Lx..%Lx attr=FF; bus qualification pending real completion\r\n",
      (UINT32)EFI_SIZE_TO_PAGES (O1_UFS_DMA_BYTES), mAllocation, mAllocation + O1_UFS_DMA_BYTES);
  LogMessage (Line);
  return EFI_SUCCESS;

Reject:
  gBS->FreePages (mAllocation, EFI_SIZE_TO_PAGES (O1_UFS_DMA_BYTES));
  mAllocation = 0;
  mDma = NULL;
  return Status;
}

STATIC
EFI_STATUS
StopFetch (VOID)
{
  EFI_STATUS Status;

  WriteRegister (O1_UFS_UTRLRSR, 0);
  WriteRegister (O1_UFS_UTMRLRSR, 0);
  Status = WaitRegister (O1_UFS_UTRLRSR, 1, 0);
  if (!EFI_ERROR (Status)) { Status = WaitRegister (O1_UFS_UTMRLRSR, 1, 0); }
  if (EFI_ERROR (Status)) { return Status; }
  MicroSecondDelay (1000);
  if (ReadRegister (O1_UFS_UTRLDBR) != 0 || ReadRegister (O1_UFS_UTMRLDBR) != 0 ||
      ReadRegister (O1_UFS_UTRLRSR) != 0 || ReadRegister (O1_UFS_UTMRLRSR) != 0 || !LegacyState ()) {
    return EFI_NOT_READY;
  }
  // A fetch gate, not proof that inherited device tasks or all bus DMA drained.
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
TaskCommand (IN UINT8 Lun, IN UINT8 Tag, IN UINT8 Function, IN BOOLEAN Owned, OUT UINT8 *Service)
{
  EFI_STATUS Status;
  O1_UFS_VALIDATION Validation;
  CHAR8 Line[192];

  if (!mTaskEngine || mQuarantined || Service == NULL || ReadRegister (O1_UFS_UTMRLDBR) != 0 ||
      ReadRegister (O1_UFS_UTMRLRSR) != 1) { return EFI_NOT_READY; }
  Validation = O1UfsBuildTask (Lun, Tag, 0, Function, Owned, mTask, EFI_PAGE_SIZE);
  if (Validation != O1_UFS_VALID) { return EFI_INVALID_PARAMETER; }
  WriteBackInvalidateDataCacheRange (mTask, EFI_PAGE_SIZE);
  ArmDataSynchronizationBarrier ();
  mTaskOutstanding = TRUE;
  WriteRegister (O1_UFS_UTMRLDBR, 1);
  Status = WaitRegister (O1_UFS_UTMRLDBR, 1, 0);
  if (EFI_ERROR (Status)) {
    // Clear this TM slot only, while its list is still running. Never clear all.
    WriteRegister (O1_UFS_UTMRLCLR, ~1U);
    WaitRegister (O1_UFS_UTMRLDBR, 1, 0);
    WriteRegister (O1_UFS_UTMRLRSR, 0);
    WaitRegister (O1_UFS_UTMRLRSR, 1, 0);
    Quarantine ("TM completion timeout; task ownership unresolved");
    return EFI_TIMEOUT;
  }
  ArmDataSynchronizationBarrier ();
  InvalidateDataCacheRange (mTask, EFI_PAGE_SIZE);
  ArmDataSynchronizationBarrier ();
  Validation = O1UfsVerifyTask (Lun, Tag, 0, Function, mTask, EFI_PAGE_SIZE, Service);
  if (Validation != O1_UFS_VALID || !GuardsIntact () || (ReadRegister (O1_UFS_IS) & O1_UFS_ERROR_MASK) != 0) {
    AsciiSPrint (Line, sizeof (Line), "O1UFS: TM invalid lun=%u tag=%u function=%x validation=%u ocs=%x header=%02x%02x%02x%02x/%02x%02x%02x%02x\r\n",
        Lun, Tag, Function, (UINT32)Validation, O1UfsLoadLe32 (mTask + 8) & 0x0F,
        mTask[48], mTask[49], mTask[50], mTask[51], mTask[52], mTask[53], mTask[54], mTask[55]);
    LogMessage (Line);
    Quarantine ("TM identity/status/DMA guard invalid");
    return EFI_DEVICE_ERROR;
  }
  mTaskOutstanding = FALSE;
  if ((ReadRegister (O1_UFS_IS) & BIT9) != 0) { WriteRegister (O1_UFS_IS, BIT9); }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
AcquireLists (VOID)
{
  EFI_STATUS Status;
  UINT8 Lun;
  UINT8 Tag;
  UINT8 Service;
  CHAR8 Line[192];

  if (!LegacyState () || ReadRegister (O1_UFS_UTRLDBR) != 0 || ReadRegister (O1_UFS_UTMRLDBR) != 0 ||
      ReadRegister (O1_UFS_IS) != 0) { return EFI_NOT_READY; }
  mOriginalList = ReadRegister (O1_UFS_UTRLBA) | ((UINT64)ReadRegister (O1_UFS_UTRLBAU) << 32);
  mOriginalTaskList = ReadRegister (O1_UFS_UTMRLBA) | ((UINT64)ReadRegister (O1_UFS_UTMRLBAU) << 32);
  mOriginalRun = ReadRegister (O1_UFS_UTRLRSR);
  mOriginalTaskRun = ReadRegister (O1_UFS_UTMRLRSR);
  if (mOriginalRun > 1 || mOriginalTaskRun > 1 || (mOriginalList & 1023) != 0 ||
      (mOriginalTaskList & 1023) != 0 || mOriginalList == 0 || mOriginalTaskList == 0 ||
      mOriginalList > MAX_UINT64 - EFI_PAGE_SIZE || mOriginalTaskList > MAX_UINT64 - EFI_PAGE_SIZE ||
      (mAllocation < mOriginalList + EFI_PAGE_SIZE && mOriginalList < mAllocation + O1_UFS_DMA_BYTES) ||
      (mAllocation < mOriginalTaskList + EFI_PAGE_SIZE && mOriginalTaskList < mAllocation + O1_UFS_DMA_BYTES)) {
    return EFI_UNSUPPORTED;
  }
  MarkDma (1);
  mChanged = TRUE;
  Status = StopFetch ();
  if (EFI_ERROR (Status)) {
    Quarantine ("inherited list fetch gate did not stabilize");
    return Status;
  }
  // Inherited pages are neither dereferenced nor released. Only the gated TM
  // fetch engine is pointed to new pages; actual query replies qualify it.
  WriteRegister (O1_UFS_UTMRLBA, (UINT32)mTaskPa);
  WriteRegister (O1_UFS_UTMRLBAU, (UINT32)(mTaskPa >> 32));
  if ((ReadRegister (O1_UFS_UTMRLBA) | ((UINT64)ReadRegister (O1_UFS_UTMRLBAU) << 32)) != mTaskPa) {
    Quarantine ("TM base register readback differs");
    return EFI_DEVICE_ERROR;
  }
  WriteRegister (O1_UFS_UTMRLRSR, 1);
  mTaskEngine = TRUE;
  // Normal LUNs 0..3 were independently observed in Android. Never query a
  // well-known boot, device-management or RPMB LUN, and never abort an old task.
  for (Lun = 0; Lun < O1_UFS_NORMAL_LUNS; Lun++) {
    for (Tag = 0; Tag < mSlots; Tag++) {
      Status = TaskCommand (Lun, Tag, O1_UFS_QUERY_TASK, FALSE, &Service);
      if (EFI_ERROR (Status)) { return Status; }
      if (Service != 0) {
        AsciiSPrint (Line, sizeof (Line), "O1UFS: inherited QUERY lun=%u tag=%u service=%x; not aborting\r\n", Lun, Tag, Service);
        LogMessage (Line);
        // The real query completed, but it did not establish absence. No data
        // request was submitted; restore the inherited configuration on exit.
        return EFI_NOT_READY;
      }
    }
  }
  if (ReadRegister (O1_UFS_UTRLDBR) != 0 || ReadRegister (O1_UFS_UTRLRSR) != 0 || !LegacyState ()) {
    Quarantine ("transfer state changed during inherited task queries");
    return EFI_NOT_READY;
  }
  WriteRegister (O1_UFS_UTRLBA, (UINT32)mListPa);
  WriteRegister (O1_UFS_UTRLBAU, (UINT32)(mListPa >> 32));
  if ((ReadRegister (O1_UFS_UTRLBA) | ((UINT64)ReadRegister (O1_UFS_UTRLBAU) << 32)) != mListPa) {
    Quarantine ("transfer base register readback differs");
    return EFI_DEVICE_ERROR;
  }
  WriteRegister (O1_UFS_UTRLRSR, 1);
  LogMessage ("O1UFS: list fetch gated; real QUERY_TASK normal-LUN task absence verified; old pages retained\r\n");
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
CleanOwnedTask (IN CONST O1_UFS_REQUEST *Request)
{
  EFI_STATUS Status;
  UINT8 Service;
  UINT32 Poll;

  if (!mOutstanding) { return EFI_SUCCESS; }
  // QUERY precedes ABORT to avoid racing a not-yet-issued command. The entire
  // cleanup is bounded and refers only to this driver's fixed submitted tag.
  for (Poll = 0; Poll < 3; Poll++) {
    Status = TaskCommand (Request->Lun, Request->TaskTag, O1_UFS_QUERY_TASK, TRUE, &Service);
    if (EFI_ERROR (Status)) { return Status; }
    if (Service == 8) {
      Status = TaskCommand (Request->Lun, Request->TaskTag, O1_UFS_ABORT_TASK, TRUE, &Service);
      if (EFI_ERROR (Status) || Service != 0) { return EFI_DEVICE_ERROR; }
      WriteRegister (O1_UFS_UTRLCLR, ~mMask);
      Status = WaitRegister (O1_UFS_UTRLDBR, mMask, 0);
      if (EFI_ERROR (Status)) { return Status; }
      continue;
    }
    if (Service != 0) { return EFI_DEVICE_ERROR; }
    if ((ReadRegister (O1_UFS_UTRLDBR) & mMask) != 0) {
      MicroSecondDelay (200);
      if ((ReadRegister (O1_UFS_UTRLDBR) & mMask) != 0) { continue; }
    }
    mOutstanding = FALSE;
    return EFI_SUCCESS;
  }
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
Submit (IN CONST O1_UFS_REQUEST *Request, OUT O1_UFS_COMPLETION *Completion)
{
  EFI_STATUS Status;
  EFI_STATUS Cleanup;
  O1_UFS_VALIDATION Validation;
  UINT8 *Descriptor;
  UINT32 Bytes;
  UINT32 Elapsed;
  UINT32 Doorbell;
  CHAR8 Line[256];

  if (Completion == NULL) { return EFI_INVALID_PARAMETER; }
  ZeroMem (Completion, sizeof (*Completion));
  if (mQuarantined || mExited || mOutstanding || mTaskOutstanding || Request == NULL ||
      Request->TaskTag != mTag || !LegacyState () || ReadRegister (O1_UFS_UTRLRSR) != 1 ||
      ReadRegister (O1_UFS_UTRLDBR) != 0) { return EFI_NOT_READY; }
  Validation = O1UfsValidateRequest (Request, &Bytes);
  if (Validation != O1_UFS_VALID) { return EFI_INVALID_PARAMETER; }
  Descriptor = mList + mTag * O1_UFS_UTRD_BYTES;
  Validation = O1UfsBuildDescriptors (Request, mUcdPa, Bytes != 0 ? mDataPa : 0,
                                     Descriptor, O1_UFS_UTRD_BYTES, mUcd, EFI_PAGE_SIZE);
  if (Validation != O1_UFS_VALID) { return EFI_INVALID_PARAMETER; }
  if (Bytes != 0) {
    if (O1UfsIsWriteRequest (Request)) {
      /* Caller already copied write payload into mData; clean cache to PoC before DMA */
      WriteBackDataCacheRange (mData, ALIGN_VALUE (Bytes, EFI_PAGE_SIZE));
    } else {
      SetMem (mData, Bytes, 0xCC);
      WriteBackInvalidateDataCacheRange (mData, ALIGN_VALUE (Bytes, EFI_PAGE_SIZE));
    }
  }
  WriteBackInvalidateDataCacheRange (mUcd, EFI_PAGE_SIZE);
  WriteBackInvalidateDataCacheRange (mList, EFI_PAGE_SIZE);
  ArmDataSynchronizationBarrier ();
  mOutstanding = TRUE;
  ++mCommands;
  WriteRegister (O1_UFS_UTRLDBR, mMask);
  Status = EFI_TIMEOUT;
  for (Elapsed = 0; Elapsed < O1_UFS_TIMEOUT_US; Elapsed += O1_UFS_POLL_US) {
    Doorbell = ReadRegister (O1_UFS_UTRLDBR);
    if ((Doorbell & ~mMask) != 0 || (ReadRegister (O1_UFS_IS) & O1_UFS_ERROR_MASK) != 0) {
      Status = EFI_DEVICE_ERROR;
      break;
    }
    if ((Doorbell & mMask) == 0) {
      ArmDataSynchronizationBarrier ();
      InvalidateDataCacheRange (mList, EFI_PAGE_SIZE);
      InvalidateDataCacheRange (mUcd, EFI_PAGE_SIZE);
      if (Bytes != 0 && !O1UfsIsWriteRequest (Request)) {
        InvalidateDataCacheRange (mData, ALIGN_VALUE (Bytes, EFI_PAGE_SIZE));
      }
      ArmDataSynchronizationBarrier ();
      Validation = O1UfsVerifyUtrd (Request, mUcdPa, Descriptor, O1_UFS_UTRD_BYTES,
                                   mUcd + O1_UFS_RESPONSE_OFFSET, O1_UFS_UPIU_BYTES, Completion);
      if (!GuardsIntact ()) {
        Quarantine ("DMA guard changed");
        return EFI_DEVICE_ERROR;
      }
      if (Validation == O1_UFS_VALID && Completion->Outcome == O1_UFS_OUTCOME_COMPLETED) {
        mOutstanding = FALSE;
        if ((ReadRegister (O1_UFS_IS) & 1) != 0) { WriteRegister (O1_UFS_IS, 1); }
        return EFI_SUCCESS;
      }
      Status = EFI_DEVICE_ERROR;
      break;
    }
    MicroSecondDelay (O1_UFS_POLL_US);
  }
  AsciiSPrint (Line, sizeof (Line),
      "O1UFS: request=%Lu txn=%x lun=%u tag=%u op=%x failed=%Lx dbr=%08x ocs=%x rsp=%x scsi=%x validation=%u\r\n",
      mCommands, Request->Transaction, Request->Lun, Request->TaskTag, Request->Cdb[0], (UINT64)Status,
      ReadRegister (O1_UFS_UTRLDBR), O1UfsLoadLe32 (Descriptor + 8) & 0x0F,
      Completion->Response, Completion->ScsiStatus, (UINT32)Completion->Validation);
  LogMessage (Line);
  Cleanup = CleanOwnedTask (Request);
  if (!EFI_ERROR (Cleanup) && ReadRegister (O1_UFS_UTRLDBR) == 0 && ReadRegister (O1_UFS_UTMRLDBR) == 0) {
    Cleanup = StopFetch ();
  } else if (!EFI_ERROR (Cleanup)) {
    Cleanup = EFI_NOT_READY;
  }
  if (EFI_ERROR (Cleanup)) {
    // Best-effort own-slot clear/gate; no success claim from the gate alone.
    if ((ReadRegister (O1_UFS_UTRLDBR) & mMask) != 0 && ReadRegister (O1_UFS_UTRLRSR) == 1) {
      WriteRegister (O1_UFS_UTRLCLR, ~mMask);
      WaitRegister (O1_UFS_UTRLDBR, mMask, 0);
    }
    WriteRegister (O1_UFS_UTRLRSR, 0);
    WriteRegister (O1_UFS_UTMRLRSR, 0);
    Quarantine ("owned task/list cleanup not verified");
  } else {
    mReady = FALSE;
    LogMessage ("O1UFS: failed request; own task absent and lists gated; transport disabled, no retry\r\n");
  }
  return Status;
}

STATIC
EFI_STATUS
ReleaseLists (VOID)
{
  EFI_STATUS Status;

  if (!mChanged) { return EFI_SUCCESS; }
  if (mQuarantined || mOutstanding || mTaskOutstanding) { return EFI_NOT_READY; }
  Status = StopFetch ();
  if (EFI_ERROR (Status) || !GuardsIntact ()) {
    Quarantine ("release did not reach stopped empty lists");
    return EFI_DEVICE_ERROR;
  }
  WriteRegister (O1_UFS_UTRLBA, (UINT32)mOriginalList);
  WriteRegister (O1_UFS_UTRLBAU, (UINT32)(mOriginalList >> 32));
  WriteRegister (O1_UFS_UTMRLBA, (UINT32)mOriginalTaskList);
  WriteRegister (O1_UFS_UTMRLBAU, (UINT32)(mOriginalTaskList >> 32));
  if ((ReadRegister (O1_UFS_UTRLBA) | ((UINT64)ReadRegister (O1_UFS_UTRLBAU) << 32)) != mOriginalList ||
      (ReadRegister (O1_UFS_UTMRLBA) | ((UINT64)ReadRegister (O1_UFS_UTMRLBAU) << 32)) != mOriginalTaskList) {
    Quarantine ("original list base restoration differs");
    return EFI_DEVICE_ERROR;
  }
  WriteRegister (O1_UFS_UTMRLRSR, mOriginalTaskRun);
  WriteRegister (O1_UFS_UTRLRSR, mOriginalRun);
  if (ReadRegister (O1_UFS_UTMRLRSR) != mOriginalTaskRun || ReadRegister (O1_UFS_UTRLRSR) != mOriginalRun) {
    Quarantine ("original list run state restoration differs");
    return EFI_DEVICE_ERROR;
  }
  // No old doorbell or interrupt status is replayed. Reserved DMA pages stay
  // allocated across EBS; this is not a firmware-wide bus-drain assertion.
  mChanged = FALSE;
  mReady = FALSE;
  MarkDma (0);
  LogMessage ("O1UFS: original list bases/run restored; no task/doorbell/status replay; own pages reserved\r\n");
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
ReadRequest (IN EFI_LBA Lba, IN UINT32 Blocks, OUT O1_UFS_COMPLETION *Completion)
{
  O1_UFS_REQUEST Request;

  ZeroMem (Completion, sizeof (*Completion));
  if (O1UfsPrepareRead (O1_UFS_SCSI_LUN, mTag, Lba, Blocks, mMedia.LastBlock,
                        mMedia.BlockSize, &Request) != O1_UFS_VALID) { return EFI_INVALID_PARAMETER; }
  return Submit (&Request, Completion);
}

STATIC
EFI_STATUS
WriteRequest (IN EFI_LBA Lba, IN UINT32 Blocks, OUT O1_UFS_COMPLETION *Completion)
{
  O1_UFS_REQUEST Request;
  O1_UFS_VALIDATION V;

  ZeroMem (Completion, sizeof (*Completion));
  V = O1UfsPrepareWrite (
        O1_UFS_SCSI_LUN,
        mTag,
        Lba,
        Blocks,
        mMedia.LastBlock,
        mMedia.BlockSize,
        mEspWriteEnabled ? 1U : 0U,
        mEspWriteStartLba,
        mEspWriteEndLba,
        &Request
        );
  if (V == O1_UFS_WRITE_PROTECTED) { return EFI_WRITE_PROTECTED; }
  if (V != O1_UFS_VALID) { return EFI_INVALID_PARAMETER; }
  return Submit (&Request, Completion);
}

STATIC
EFI_STATUS
SyncCacheRequest (OUT O1_UFS_COMPLETION *Completion)
{
  O1_UFS_REQUEST Request;

  ZeroMem (Completion, sizeof (*Completion));
  if (O1UfsPrepareSyncCache10 (O1_UFS_SCSI_LUN, mTag, &Request) != O1_UFS_VALID) {
    return EFI_INVALID_PARAMETER;
  }
  return Submit (&Request, Completion);
}

STATIC
VOID
DiscoverEspWriteWindow (
  VOID
  )
{
  UINT8              Lba1Hdr[512];
  UINT64             FirstUsable = 0ULL;
  UINT64             LastUsable  = 0ULL;
  UINT64             EntryLba    = 0ULL;
  UINT32             EntryCount  = 0U;
  UINT32             EntrySize   = 0U;
  UINT32             EntryCrc    = 0U;
  UINT64             TotalBytes;
  UINT32             EntryBlocks;
  UINT64             EspStart    = 0ULL;
  UINT64             EspEnd      = 0ULL;
  O1_UFS_COMPLETION  Completion;
  EFI_STATUS         Status;
  CHAR8              Line[256];

  mEspWriteEnabled  = FALSE;
  mEspWriteStartLba = 0ULL;
  mEspWriteEndLba   = 0ULL;

  /* Caller just verified LBA 1 ("EFI PART") is currently in mData */
  CopyMem (Lba1Hdr, mData, sizeof (Lba1Hdr));
  if (!O1UfsVerifyGptHeader (
         Lba1Hdr,
         mMedia.BlockSize,
         mMedia.LastBlock,
         &FirstUsable,
         &LastUsable,
         &EntryLba,
         &EntryCount,
         &EntrySize,
         &EntryCrc
         ))
  {
    LogMessage ("O1UFS: GPT header CRC/bounds check failed; keeping BlockIo strictly read-only\r\n");
    return;
  }

  TotalBytes  = (UINT64)EntryCount * (UINT64)EntrySize;
  EntryBlocks = (UINT32)((TotalBytes + mMedia.BlockSize - 1ULL) / mMedia.BlockSize);
  if ((EntryBlocks == 0U) || ((UINT64)EntryBlocks * mMedia.BlockSize > O1_UFS_MAX_DATA_BYTES)) {
    LogMessage ("O1UFS: GPT entry array too large; keeping BlockIo strictly read-only\r\n");
    return;
  }

  Status = ReadRequest (EntryLba, EntryBlocks, &Completion);
  if (EFI_ERROR (Status)) {
    LogMessage ("O1UFS: Failed reading GPT entries; keeping BlockIo strictly read-only\r\n");
    return;
  }

  if (!O1UfsFindUniqueEspInGpt (
         mData,
         EntryCount,
         EntrySize,
         EntryCrc,
         mMedia.BlockSize,
         FirstUsable,
         LastUsable,
         mMedia.LastBlock,
         &EspStart,
         &EspEnd
         ))
  {
    LogMessage ("O1UFS: Unique verified ESP partition not found in GPT; keeping BlockIo strictly read-only\r\n");
    return;
  }

  Status = ReadRequest (EspStart, 1U, &Completion);
  if (EFI_ERROR (Status) || !O1UfsIsValidFatBootSector (mData, mMedia.BlockSize)) {
    LogMessage ("O1UFS: Candidate ESP first sector is not a valid FAT boot sector; keeping BlockIo strictly read-only\r\n");
    return;
  }

  mEspWriteStartLba = EspStart;
  mEspWriteEndLba   = EspEnd;
  mEspWriteEnabled  = TRUE;
  mMedia.ReadOnly   = FALSE;
  AsciiSPrint (
    Line,
    sizeof (Line),
    "O1UFS: ESP-only write window armed [%Lx .. %Lx] (%Lu MiB); all other LBAs hard write-protected\r\n",
    mEspWriteStartLba,
    mEspWriteEndLba,
    ((mEspWriteEndLba - mEspWriteStartLba + 1ULL) * (UINT64)mMedia.BlockSize) >> 20
    );
  LogMessage (Line);
}

STATIC
EFI_STATUS
EFIAPI
UfsReset (IN EFI_BLOCK_IO_PROTOCOL *This, IN BOOLEAN ExtendedVerification)
{
  (VOID)ExtendedVerification;
  if (This == NULL || This->Media != &mMedia) { return EFI_INVALID_PARAMETER; }
  // Reset is an observational protocol operation, never a controller reset.
  return mReady && !mExited && !mQuarantined ? EFI_SUCCESS : EFI_NOT_READY;
}

STATIC
EFI_STATUS
EFIAPI
UfsRead (
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, OUT VOID *Buffer
  )
{
  EFI_STATUS Status;
  EFI_STATUS Release;
  O1_UFS_COMPLETION Completion;
  EFI_TPL OldTpl;
  UINTN Blocks;
  UINT32 ChunkBlocks;
  UINTN Bytes;
  UINT8 *Output = Buffer;
  CHAR8 Line[160];

  if (This == NULL || This->Media != &mMedia) { return EFI_INVALID_PARAMETER; }
  if (MediaId != mMedia.MediaId) { return EFI_MEDIA_CHANGED; }
  if (!mReady || mExited || mQuarantined || !mMedia.MediaPresent) { return EFI_NOT_READY; }
  if (BufferSize == 0) { return EFI_SUCCESS; }
  if (Buffer == NULL) { return EFI_INVALID_PARAMETER; }
  if (BufferSize % mMedia.BlockSize != 0) { return EFI_BAD_BUFFER_SIZE; }
  Blocks = BufferSize / mMedia.BlockSize;
  if (Lba > mMedia.LastBlock || Blocks - 1 > mMedia.LastBlock - Lba ||
      (UINTN)Buffer > MAX_UINTN - BufferSize ||
      ((UINT64)(UINTN)Buffer < mAllocation + O1_UFS_DMA_BYTES &&
       mAllocation < (UINT64)(UINTN)Buffer + BufferSize)) { return EFI_INVALID_PARAMETER; }
  if (ArmReadMpidr () != mBootMpidr) { return EFI_UNSUPPORTED; }
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mBusy) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }
  mBusy = TRUE;
  MarkDma (1);
  Status = EFI_SUCCESS;
  while (Blocks != 0) {
    ChunkBlocks = (UINT32)MIN (Blocks, O1_UFS_MAX_DATA_BYTES / mMedia.BlockSize);
    Status = ReadRequest (Lba, ChunkBlocks, &Completion);
    if (EFI_ERROR (Status)) { break; }
    Bytes = (UINTN)ChunkBlocks * mMedia.BlockSize;
    CopyMem (Output, mData, Bytes);
    Output += Bytes;
    Lba += ChunkBlocks;
    Blocks -= ChunkBlocks;
    mReadBytes += Bytes;
  }
  if (EFI_ERROR (Status) && !mQuarantined) {
    Release = ReleaseLists ();
    if (EFI_ERROR (Release)) { Quarantine ("failed read release unresolved"); }
    mMedia.MediaPresent = FALSE;
  }
  mBusy = FALSE;
  if (mQuarantined) { HaltQuarantined (); }
  gBS->RestoreTPL (OldTpl);
  if (mCommands <= 16 || EFI_ERROR (Status)) {
    AsciiSPrint (Line, sizeof (Line), "O1UFS: ReadBlocks bytes=%Lu status=%Lx total=%Lu\r\n",
        (UINT64)BufferSize, (UINT64)Status, mReadBytes);
    LogMessage (Line);
  }
  if (!EFI_ERROR (Status) && OldTpl == TPL_APPLICATION &&
      FALSE && RShiftU64 (mReadBytes, 20) != mLastDrawnMiB) {
    Release = O1UfsProgressDraw (Lba);
    if (EFI_ERROR (Release) && Release != EFI_NOT_READY && mUfsProgressErrors < 3) {
      mUfsProgressErrors++;
      AsciiSPrint (Line, sizeof (Line), "O1UFS: optional display status=%Lx; completed cumulative reads=%Lu\r\n",
          (UINT64)Release, mReadBytes);
      LogMessage (Line);
    }
  }
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
UfsWrite (
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, IN VOID *Buffer
  )
{
  EFI_STATUS        Status;
  EFI_STATUS        Release;
  O1_UFS_COMPLETION Completion;
  EFI_TPL           OldTpl;
  UINTN             Blocks;
  UINT32            ChunkBlocks;
  UINTN             Bytes;
  CONST UINT8       *Input = Buffer;
  CHAR8             Line[192];

  if (This == NULL || This->Media != &mMedia) { return EFI_INVALID_PARAMETER; }
  if (MediaId != mMedia.MediaId) { return EFI_MEDIA_CHANGED; }
  if (!mReady || mExited || mQuarantined || !mMedia.MediaPresent) { return EFI_NOT_READY; }
  if (BufferSize == 0) { return EFI_SUCCESS; }
  if (Buffer == NULL) { return EFI_INVALID_PARAMETER; }
  if (BufferSize % mMedia.BlockSize != 0) { return EFI_BAD_BUFFER_SIZE; }
  Blocks = BufferSize / mMedia.BlockSize;
  if (Lba > mMedia.LastBlock || Blocks - 1 > mMedia.LastBlock - Lba ||
      (UINTN)Buffer > MAX_UINTN - BufferSize ||
      ((UINT64)(UINTN)Buffer < mAllocation + O1_UFS_DMA_BYTES &&
       mAllocation < (UINT64)(UINTN)Buffer + BufferSize)) { return EFI_INVALID_PARAMETER; }

  /* First-layer hard guardrail: strictly reject any write touching outside [mEspWriteStartLba, mEspWriteEndLba] */
  if (!mEspWriteEnabled ||
      Lba < mEspWriteStartLba ||
      Lba > mEspWriteEndLba ||
      (UINT64)(Blocks - 1) > (mEspWriteEndLba - Lba))
  {
    AsciiSPrint (Line, sizeof (Line),
        "O1UFS: BLOCKED out-of-ESP write LBA=%Lx blocks=%Lu (allowed=[%Lx..%Lx])\r\n",
        (UINT64)Lba, (UINT64)Blocks, mEspWriteStartLba, mEspWriteEndLba);
    LogMessage (Line);
    return EFI_WRITE_PROTECTED;
  }

  if (ArmReadMpidr () != mBootMpidr) { return EFI_UNSUPPORTED; }
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mBusy) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }
  mBusy = TRUE;
  MarkDma (1);
  Status = EFI_SUCCESS;
  while (Blocks != 0) {
    ChunkBlocks = (UINT32)MIN (Blocks, O1_UFS_MAX_DATA_BYTES / mMedia.BlockSize);
    Bytes = (UINTN)ChunkBlocks * mMedia.BlockSize;
    CopyMem (mData, Input, Bytes);
    Status = WriteRequest (Lba, ChunkBlocks, &Completion);
    if (EFI_ERROR (Status)) { break; }
    Input += Bytes;
    Lba += ChunkBlocks;
    Blocks -= ChunkBlocks;
    mWriteBytes += Bytes;
    mWrittenSinceFlush = TRUE;
  }
  if (EFI_ERROR (Status) && Status != EFI_WRITE_PROTECTED && !mQuarantined) {
    Release = ReleaseLists ();
    if (EFI_ERROR (Release)) { Quarantine ("failed write release unresolved"); }
    mMedia.MediaPresent = FALSE;
  }
  mBusy = FALSE;
  if (mQuarantined) { HaltQuarantined (); }
  gBS->RestoreTPL (OldTpl);
  AsciiSPrint (Line, sizeof (Line), "O1UFS: WriteBlocks bytes=%Lu status=%Lx total_write=%Lu\r\n",
      (UINT64)BufferSize, (UINT64)Status, mWriteBytes);
  LogMessage (Line);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
UfsFlush (IN EFI_BLOCK_IO_PROTOCOL *This)
{
  EFI_STATUS        Status;
  O1_UFS_COMPLETION Completion;
  EFI_TPL           OldTpl;

  if (This == NULL || This->Media != &mMedia) { return EFI_INVALID_PARAMETER; }
  if (!mReady || mExited || mBusy || mOutstanding || mTaskOutstanding || mQuarantined) { return EFI_NOT_READY; }
  if (!mWrittenSinceFlush) { return EFI_SUCCESS; }
  if (ArmReadMpidr () != mBootMpidr) { return EFI_UNSUPPORTED; }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mBusy) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }
  mBusy = TRUE;
  MarkDma (1);
  Status = SyncCacheRequest (&Completion);
  if (!EFI_ERROR (Status)) {
    mWrittenSinceFlush = FALSE;
  }
  mBusy = FALSE;
  if (mQuarantined) { HaltQuarantined (); }
  gBS->RestoreTPL (OldTpl);
  return Status;
}

STATIC EFI_BLOCK_IO_PROTOCOL mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION, &mMedia, UfsReset, UfsRead, UfsWrite, UfsFlush
};

STATIC
VOID
EFIAPI
ReadyToBootSelfTest (
  IN EFI_EVENT Event,
  IN VOID      *Context
  )
{
  EFI_STATUS Status;
  CHAR8      Line[192];

  (VOID)Event;
  (VOID)Context;
  if (!mReady || mBusy || mQuarantined || mExited) { return; }
  if (mSelfTestBuffer == NULL) {
    Status = gBS->AllocatePool (EfiBootServicesData, (UINTN)mMedia.BlockSize, (VOID **)&mSelfTestBuffer);
    if (EFI_ERROR (Status)) { return; }
  }
  Status = UfsRead (&mBlockIo, mMedia.MediaId, 0, mMedia.BlockSize, mSelfTestBuffer);
  AsciiSPrint (Line, sizeof (Line),
      "O1UFS: ReadyToBoot read LBA0 status=%Lx hcs=%08x is=%08x dbr=%08x\r\n",
      (UINT64)Status, ReadRegister (O1_UFS_HCS), ReadRegister (O1_UFS_IS),
      ReadRegister (O1_UFS_UTRLDBR));
  LogMessage (Line);
}

STATIC VOID EFIAPI PrepareWindowsNative (IN EFI_EVENT Event, IN VOID *Context) { (VOID)Event; (VOID)Context; }

STATIC
VOID
UfsSubsysClkOn (
  VOID
  )
{
  MmioWrite32 ((UINTN)O1_UFS_HSS1_CRG + 0x44, 0x20002000U);
  MmioWrite32 ((UINTN)O1_UFS_HSS1_CRG + 0x48, 0x10001000U);
  MmioWrite32 ((UINTN)O1_UFS_HSS1_CRG + 0x00, 0x0003002CU);
  MmioWrite32 ((UINTN)O1_UFS_HSS1_CRG + 0x10, 0x00000001U);
}

STATIC
EFI_STATUS
UfsSubsysPowerOn (
  VOID
  )
{
  EFI_STATUS Status;

  /*
   * XRING O1 UFS subsystem power-on, as used by the stock UFS test driver:
   * leave the isolation group, wait for the LPIS power-domain handshake,
   * open the HSS1 clocks, then request the LPIS HSS1 bus out of idle.
   * The MPHY firmware/calibration is deliberately not reset here: this
   * driver inherits an already linked controller.
   */
  MmioWrite32 ((UINTN)O1_UFS_SYS_CTRL + 0x120, 0x00010000U);
  ArmDataSynchronizationBarrier ();
  Status = WaitMmio32 ((UINTN)O1_UFS_LPIS_ACTRL + 0x714, 0x8000U, 0x8000U, 100000U);
  if (EFI_ERROR (Status)) { return Status; }

  UfsSubsysClkOn ();

  MmioWrite32 ((UINTN)O1_UFS_LPIS_ACTRL + 0x4C0, 0x00180000U);
  ArmDataSynchronizationBarrier ();
  return WaitMmio32 ((UINTN)O1_UFS_LPIS_ACTRL + 0x4C4, 0x18U, 0U, 100000U);
}

STATIC
VOID
WindowsControllerHandoff (VOID)
{
  EFI_STATUS Status;
  EFI_STATUS HceStatus;
  EFI_STATUS PowerStatus;
  EFI_STATUS LinkStatus;
  CHAR8 Line[256];

  // Keep the inherited controller registers clocked while stopping its lists.
  UfsSubsysClkOn ();
  Status = StopFetch ();
  WriteRegister (O1_UFS_IE, 0);
  /*
   * v68: hand the controller to Windows exactly as the UEFI read path left
   * it.  A HCE=0 -> 1 cycle plus link startup at ExitBootServices makes the
   * UniPro link report up while the device stops answering UPIUs, which is
   * exactly the failure seen when storufs later sends NOP OUT.
   */
  HceStatus = EFI_SUCCESS;
  PowerStatus = EFI_SUCCESS;
  LinkStatus = EFI_SUCCESS;
  if (FALSE) {
    (VOID)UfsSubsysPowerOn ();
    (VOID)UfsLinkStartupRecovery ();
  }
  AsciiSPrint (Line, sizeof (Line),
      "O1UFS: Windows handoff stop=%Lx hce=%Lx power=%Lx link=%Lx is=%08x hcs=%08x sys=%08x lpis=%08x/%08x hss1=%08x/%08x\r\n",
      (UINT64)Status, (UINT64)HceStatus, (UINT64)PowerStatus, (UINT64)LinkStatus,
      ReadRegister (O1_UFS_IS), ReadRegister (O1_UFS_HCS),
      MmioRead32 ((UINTN)O1_UFS_SYS_CTRL + 0x120),
      MmioRead32 ((UINTN)O1_UFS_LPIS_ACTRL + 0x714),
      MmioRead32 ((UINTN)O1_UFS_LPIS_ACTRL + 0x4C4),
      MmioRead32 ((UINTN)O1_UFS_HSS1_CRG + 0x44),
      MmioRead32 ((UINTN)O1_UFS_HSS1_CRG + 0x48));
  LogMessage (Line);
}

STATIC
VOID
EFIAPI
ExitBootServices (IN EFI_EVENT Event, IN VOID *Context)
{
  EFI_STATUS Status;
  CHAR8 Line[192];

  (VOID)Event;
  (VOID)Context;
  if (mExited) { return; }
  if (mBusy || mOutstanding || mTaskOutstanding || mQuarantined) {
    Quarantine ("EBS attempted with unresolved DMA");
    HaltQuarantined ();
  }
  Status = EFI_SUCCESS;
  if (mChanged) {
    MarkDma (1);
    Status = ReleaseLists ();
    if (EFI_ERROR (Status)) { HaltQuarantined (); }
  }
  if (*(volatile UINT64 *)(UINTN)0x100480010ULL != 0x4F31414E44524F49ULL && *(volatile UINT64 *)(UINTN)0x100480010ULL != 0x4F314D41434F5331ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Keep ReleaseLists()-restored ABL UFS state intact for Android xr_ufs.ko */
    WindowsControllerHandoff ();
  }
  mExited = TRUE;
  AsciiSPrint (Line, sizeof (Line), "O1UFS: EBS commands=%Lu readbytes=%Lu writebytes=%Lu release=%Lx esp_rw=%u\r\n",
      mCommands, mReadBytes, mWriteBytes, (UINT64)Status, mEspWriteEnabled ? 1U : 0U);
  LogMessage (Line);
}

STATIC
EFI_STATUS
StartReadOnly (IN VOID *Fdt, IN INT32 Node)
{
  EFI_STATUS Status;
  EFI_STATUS Release;
  O1_UFS_REQUEST Request;
  O1_UFS_COMPLETION Completion;
  O1_UFS_CAPACITY Capacity;
  UINTN Index;
  CHAR8 Line[256];

  if (!ValidDmaContract (Fdt, Node) || !LegacyState ()) { return EFI_UNSUPPORTED; }
  mBootMpidr = ArmReadMpidr ();
  mSlots = (ReadRegister (O1_UFS_CAP) & 31) + 1;
  mTag = (UINT8)(mSlots - 1);
  mMask = 1U << mTag;
  Status = AllocateDma ();
  if (EFI_ERROR (Status)) { return Status; }
  Status = AcquireLists ();
  if (EFI_ERROR (Status)) { goto Failed; }
  ZeroMem (&Completion, sizeof (Completion));
  if (O1UfsPrepareRequest (0, 0, mTag, NULL, 0, 0, 0, &Request) != O1_UFS_VALID) {
    Status = EFI_INVALID_PARAMETER;
    goto Failed;
  }
  Status = Submit (&Request, &Completion);
  if (EFI_ERROR (Status)) { goto Failed; }
  LogMessage ("O1UFS: real NOP response identity/OCS verified in new descriptor pages\r\n");
  if (O1UfsPrepareCapacity16 (O1_UFS_SCSI_LUN, mTag, &Request) != O1_UFS_VALID) {
    Status = EFI_INVALID_PARAMETER;
    goto Failed;
  }
  ZeroMem (&Completion, sizeof (Completion));
  Status = Submit (&Request, &Completion);
  if (EFI_ERROR (Status)) { goto Failed; }
  if (O1UfsParseCapacity16 (mData, 32, &Capacity) != O1_UFS_VALID) {
    Status = EFI_UNSUPPORTED;
    goto Failed;
  }
  ZeroMem (&mMedia, sizeof (mMedia));
  mMedia.MediaId = 1;
  mMedia.MediaPresent = TRUE;
  mMedia.ReadOnly = TRUE;
  mMedia.IoAlign = 1;
  mMedia.BlockSize = Capacity.BlockSize;
  mMedia.LastBlock = Capacity.LastLba;
  AsciiSPrint (Line, sizeof (Line), "O1UFS: real CAPACITY lun=%u last=%Lx block=%u bytes=%Lu readonly=1\r\n",
      O1_UFS_SCSI_LUN, Capacity.LastLba, Capacity.BlockSize, Capacity.ByteCapacity);
  LogMessage (Line);
  Status = ReadRequest (1, 1, &Completion);
  if (EFI_ERROR (Status)) { goto Failed; }
  if (CompareMem (mData, "EFI PART", 8) != 0) {
    Status = EFI_COMPROMISED_DATA;
    goto Failed;
  }
  // Unused UTRDs must still match the initial no-command rows.
  InvalidateDataCacheRange (mList, EFI_PAGE_SIZE);
  for (Index = 0; Index < mSlots; Index++) {
    if (Index != mTag && (O1UfsLoadLe32 (mList + Index * 32 + 8) != 0x0F ||
                         O1UfsLoadLe64 (mList + Index * 32 + 16) != 0)) {
      Quarantine ("unexpected DMA into an unsubmitted transfer slot");
      Status = EFI_DEVICE_ERROR;
      goto Failed;
    }
  }
  LogMessage ("O1UFS: real READ LBA1 GPT signature verified; discovering unique ESP write window\r\n");
  DiscoverEspWriteWindow ();
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, ExitBootServices, NULL,
                              &gEfiEventExitBootServicesGuid, &mExitEvent);
  if (EFI_ERROR (Status)) { goto Failed; }
  if (FALSE) {
    EFI_EVENT PrepareEvent;
    Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, PrepareWindowsNative, NULL,
                                NULL, &PrepareEvent);
    if (EFI_ERROR (Status)) { goto Failed; }
  }
  mReady = TRUE;
  mHandle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (&mHandle,
      &gEfiDevicePathProtocolGuid, &mDevicePath, &gEfiBlockIoProtocolGuid, &mBlockIo, NULL);
  if (EFI_ERROR (Status)) {
    mReady = FALSE;
    MarkDma (1);
    goto Failed;
  }
  LogMessage ("O1UFS: published real readonly BlockIo LUN2 after device responses and GPT sector read\r\n");
  if (FALSE) {
    EFI_EVENT ReadyEvent;
    Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, ReadyToBootSelfTest, NULL,
                                &gEfiEventReadyToBootGuid, &ReadyEvent);
    if (!EFI_ERROR (Status)) {
      LogMessage ("O1UFS: ReadyToBoot self-test armed\r\n");
    }
  }
  return EFI_SUCCESS;

Failed:
  if (!mQuarantined) {
    Release = ReleaseLists ();
    if (EFI_ERROR (Release)) { Quarantine ("initialization rollback unresolved"); }
  }
  if (mQuarantined) { HaltQuarantined (); }
  if (mExitEvent != NULL) { gBS->CloseEvent (mExitEvent); mExitEvent = NULL; }
  // Changed-controller DMA pages remain reserved even after a clean release.
  // Reusing them is a separate bus-drain qualification, not rollback success.
  if (!mChanged && mAllocation != 0 && !mTaskEngine) {
    gBS->FreePages (mAllocation, EFI_SIZE_TO_PAGES (O1_UFS_DMA_BYTES));
    mAllocation = 0;
    mDma = NULL;
  }
  MarkDma (0);
  return Status;
}

EFI_STATUS
EFIAPI
O1UfsEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  VOID *Fdt;
  INT32 Node;
  EFI_STATUS Status;
  UINT32 Cap;
  UINT32 MemCfg;
  UINT32 McqCap;
  UINT32 Queue;
  UINT32 Sq;
  UINT32 Cq;
  UINT32 SqDao;
  UINT32 CqDao;
  CHAR8 Line[256];
  UINTN Sample;

  (VOID)ImageHandle;
  (VOID)SystemTable;
  Fdt = NULL;
  Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, &Fdt);
  if (EFI_ERROR (Status) || Fdt == NULL || FdtCheckHeader (Fdt) != 0) {
    LogMessage ("O1UFS: FDT missing or invalid\r\n");
    return EFI_NOT_FOUND;
  }
  Node = FdtNodeOffsetByCompatible (Fdt, -1, "xring,ufs");
  if (Node < 0 || !ValidResources (Fdt, Node)) {
    LogMessage ("O1UFS: xring,ufs DT node or resources invalid\r\n");
    return EFI_UNSUPPORTED;
  }
  LogMessage ("O1UFSSTATE: BEGIN actual DT-matched post-EBS controller; MMIO-read-only\r\n");
  Cap = ReadRegister (O1_UFS_CAP);
  McqCap = ReadRegister (4);
  MemCfg = ReadRegister (O1_UFS_MEM_CFG);
  LogRegister ("CAP", 0x00);
  LogRegister ("MCQCAP", 0x04);
  LogRegister ("VER", 0x08);
  LogRegister ("QVER", 0xE4);
  LogRegister ("QCLK0", 0xC0);
  LogRegister ("QCLK1", 0xC4);
  LogRegister ("QCLK2", 0xD8);
  LogRegister ("AHIT", 0x18);
  LogRegister ("IS", 0x20);
  LogRegister ("IE", 0x24);
  LogRegister ("HCS", 0x30);
  LogRegister ("HCE", 0x34);
  LogRegister ("UECPA", 0x38);
  LogRegister ("UECDL", 0x3C);
  LogRegister ("UECN", 0x40);
  LogRegister ("UECT", 0x44);
  LogRegister ("UECDME", 0x48);
  LogRegister ("UTRLBA", 0x50);
  LogRegister ("UTRLBAU", 0x54);
  LogRegister ("UTRLDBR", 0x58);
  LogRegister ("UTRLCLR", 0x5C);
  LogRegister ("UTRLRSR", 0x60);
  LogRegister ("REG64_UNIDENTIFIED", 0x64);
  LogRegister ("UTMRLBA", 0x70);
  LogRegister ("UTMRLBAU", 0x74);
  LogRegister ("UTMRLDBR", 0x78);
  LogRegister ("UTMRLRSR", 0x80);
  LogRegister ("MEM_CFG", 0x300);
  LogRegister ("MCQ_CFG", 0x380);
  AsciiSPrint (Line, sizeof (Line), "O1UFSSTATE: mode=%a cap-mcq=%u queue-count=%u transport=not-submitted\r\n",
      (MemCfg & 1) ? "MCQ" : "legacy", (Cap & 0x40000000U) != 0, (McqCap & 31) + 1);
  LogMessage (Line);
  if ((Cap & 0x40000000U) != 0) {
    for (Sample = 0; Sample < 2; Sample++) {
      for (Queue = 0; Queue < O1_UFS_QUEUE_LIMIT; Queue++) {
        Sq = MmioRead32 ((UINTN)O1_UFS_MCQ + Queue * 0x40);
        Cq = MmioRead32 ((UINTN)O1_UFS_MCQ + Queue * 0x40 + 0x20);
        if (((Sq | Cq) & BIT31) == 0) { continue; }
        SqDao = MmioRead32 ((UINTN)O1_UFS_MCQ + Queue * 0x40 + 0x0C);
        CqDao = MmioRead32 ((UINTN)O1_UFS_MCQ + Queue * 0x40 + 0x2C);
        AsciiSPrint (Line, sizeof (Line), "O1UFSSTATE: sample=%u q=%u sqattr=%08x cqattr=%08x sqdao=%x cqdao=%x\r\n",
            (UINT32)Sample, Queue, Sq, Cq, SqDao, CqDao);
        LogMessage (Line);
        if (SqDao == 0x4000 + Queue * 0x100 && CqDao == SqDao + 0x80) {
          AsciiSPrint (Line, sizeof (Line), "O1UFSSTATE: sample=%u q=%u sqhp=%x sqtp=%x cqhp=%x cqtp=%x\r\n",
              (UINT32)Sample, Queue, ReadRegister (SqDao), ReadRegister (SqDao + 4),
              ReadRegister (CqDao), ReadRegister (CqDao + 4));
          LogMessage (Line);
        }
      }
      MicroSecondDelay (1000);
    }
  }
  LogRegister ("HCS_END", 0x30);
  LogRegister ("HCE_END", 0x34);
  LogRegister ("UTRLDBR_END", 0x58);
  LogMessage ("O1UFSSTATE: END controller unchanged; no queue submit or clock/PHY writes\r\n");
  if (!TRUE) { return EFI_SUCCESS; }
  Status = StartReadOnly (Fdt, Node);
  AsciiSPrint (Line, sizeof (Line), "O1UFS: readonly initialization=%Lx media-present=%u\r\n", (UINT64)Status, mReady);
  LogMessage (Line);
  return Status;
}
