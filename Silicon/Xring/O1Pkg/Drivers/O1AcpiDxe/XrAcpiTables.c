/** @file
  XRING O1 (dijun) ACPI 表构建与安装

  产出: FACP / MADT(GICC×10) / GTDT / DBG2 / SPCR / PPTT / DSDT
  挂载: gBS->InstallConfigurationTable(gEfiAcpi20TableGuid, RSDP)
**/

#include <Uefi.h>
#include <Library/UefiLib.h>
#include <Library/DebugLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/Acpi.h>

#include "XrAcpi.h"

/* ---------------- 工具 ---------------- */

STATIC
UINT8
XrChecksum (
  UINT8  *Data,
  UINTN  Len
  )
{
  UINT8  Sum = 0;

  while (Len-- != 0) {
    Sum = (UINT8)(Sum + *Data++);
  }

  return (UINT8)(0 - Sum);
}

/* Each ACPI object lives in separately tracked firmware pages. No protocol emulation. */
#define XR_MAX_OWNED_TABLES  9
STATIC EFI_PHYSICAL_ADDRESS  mOwned[XR_MAX_OWNED_TABLES];
STATIC UINTN                 mOwnedPages[XR_MAX_OWNED_TABLES];
STATIC UINTN                 mOwnedCount;
STATIC VOID                  *mOriginalAcpi[2];
STATIC BOOLEAN               mOriginalPresent[2];
STATIC BOOLEAN               mChanged[2];
STATIC BOOLEAN               mActive;
STATIC EFI_GUID              *mAcpiGuids[2] = {
  &gEfiAcpi10TableGuid, &gEfiAcpi20TableGuid
};
STATIC EFI_STATUS            mAllocationStatus;
STATIC BOOLEAN               mXhciReady;

VOID
XrAcpiSelectXhci (
  IN BOOLEAN  Ready
  )
{
  mXhciReady = Ready;
}

STATIC
VOID *
XrAllocTable (
  UINTN  Size
  )
{
  EFI_PHYSICAL_ADDRESS Address;
  EFI_STATUS           Status;
  UINTN                Pages;

  if (EFI_ERROR (mAllocationStatus)) {
    return NULL;
  }
  if ((Size == 0) || (Size > 1024 * 1024) || (mOwnedCount == XR_MAX_OWNED_TABLES)) {
    mAllocationStatus = EFI_OUT_OF_RESOURCES;
    return NULL;
  }
  Pages = EFI_SIZE_TO_PAGES (Size);
  Address = 0;
  Status = gBS->AllocatePages (AllocateAnyPages, EfiACPIReclaimMemory, Pages, &Address);
  if (EFI_ERROR (Status)) {
    mAllocationStatus = Status;
    return NULL;
  }
  mOwned[mOwnedCount] = Address;
  mOwnedPages[mOwnedCount++] = Pages;
  ZeroMem ((VOID *)(UINTN)Address, EFI_PAGES_TO_SIZE (Pages));
  return (VOID *)(UINTN)Address;
}

STATIC
EFI_STATUS
XrReleaseTables (VOID)
{
  EFI_STATUS Status;
  EFI_STATUS First;
  UINTN      Index;

  First = EFI_SUCCESS;
  for (Index = mOwnedCount; Index != 0; Index--) {
    if (mOwnedPages[Index - 1] == 0) {
      continue;
    }
    Status = gBS->FreePages (mOwned[Index - 1], mOwnedPages[Index - 1]);
    if (EFI_ERROR (Status)) {
      if (!EFI_ERROR (First)) {
        First = Status;
      }
    } else {
      mOwnedPages[Index - 1] = 0;
      mOwned[Index - 1] = 0;
    }
  }
  if (!EFI_ERROR (First)) {
    mOwnedCount = 0;
  }
  return First;
}

EFI_STATUS
XrRollbackAcpiTables (VOID)
{
  UINTN      Index;
  EFI_STATUS Status;
  EFI_STATUS First;

  First = EFI_SUCCESS;
  if (mActive) {
    for (Index = 0; Index < 2; Index++) {
      if (!mChanged[Index]) {
        continue;
      }
      Status = gBS->InstallConfigurationTable (
                      mAcpiGuids[Index],
                      mOriginalPresent[Index] ? mOriginalAcpi[Index] : NULL
                      );
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "[O1Win] ACPI GUID %g restore failed: %r; retaining owned pages\n",
               mAcpiGuids[Index], Status));
        if (!EFI_ERROR (First)) {
          First = Status;
        }
      } else {
        mChanged[Index] = FALSE;
      }
    }
    if (EFI_ERROR (First)) {
      return First;  // Never free anything reachable through an unrestored RSDP.
    }
    mActive = FALSE;
  }
  return XrReleaseTables ();
}

STATIC
VOID
XrFillHeader (
  EFI_ACPI_DESCRIPTION_HEADER  *H,
  UINT32                       Signature,
  UINT8                        Revision,
  UINT32                       Length,
  CONST CHAR8                  *OemTableId
  )
{
  H->Signature       = Signature;
  H->Length          = Length;
  H->Revision        = Revision;
  H->Checksum        = 0;
  CopyMem (H->OemId, XR_OEM_ID, 6);
  CopyMem (&H->OemTableId, OemTableId, 8);
  H->OemRevision     = 0x00000001;
  H->CreatorId       = SIGNATURE_32 ('X', 'W', 'O', 'A');
  H->CreatorRevision = 0x00000001;
}

/* ---------------- FACP ---------------- */

STATIC
VOID *
XrBuildFacp (
  VOID
  )
{
  EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE  *F;

  F = XrAllocTable (sizeof (*F));
  if (F == NULL) {
    return NULL;
  }

  XrFillHeader (&F->Header, SIGNATURE_32 ('F', 'A', 'C', 'P'), 6, sizeof (*F), "FACP    ");

  F->Reserved0              = 0;
  F->PreferredPmProfile     = 1;              /* mobile */
  F->SciInt                 = 0;
  F->SmiCmd                 = 0;
  F->AcpiEnable             = 0;
  F->AcpiDisable            = 0;
  F->S4BiosReq              = 0;
  F->PstateCnt              = 0;
  F->Pm1aEvtBlk             = 0;
  F->Pm1bEvtBlk             = 0;
  F->Pm1aCntBlk             = 0;
  F->Pm1bCntBlk             = 0;
  F->Pm2CntBlk              = 0;
  F->PmTmrBlk               = 0;
  F->Gpe0Blk                = 0;
  F->Gpe1Blk                = 0;
  F->Pm1EvtLen              = 0;
  F->Pm1CntLen              = 0;
  F->Pm2CntLen              = 0;
  F->PmTmrLen               = 0;
  F->Gpe0BlkLen             = 0;
  F->Gpe1BlkLen             = 0;
  F->Gpe1Base               = 0;
  F->CstCnt                 = 0;
  F->PLvl2Lat               = 0xFFFF;
  F->PLvl3Lat               = 0xFFFF;
  F->FlushSize              = 0;
  F->FlushStride            = 0;
  F->DutyOffset             = 0;
  F->DutyWidth              = 0;
  F->DayAlrm                = 0;
  F->MonAlrm                = 0;
  F->Century                = 0;
  F->IaPcBootArch           = 0;
  F->Reserved1              = 0;
  F->Flags                  = EFI_ACPI_6_5_HW_REDUCED_ACPI;

  ZeroMem (&F->ResetReg, sizeof (F->ResetReg));
  F->ResetValue             = 0;
  F->ArmBootArch            = XR_FADT_ARM_BOOT_ARCH;
  F->MinorVersion           = 5;              /* FADT 6.x 的 minor */

  F->XFirmwareCtrl          = 0;
  F->XDsdt                  = 0;              /* 由调用方回填 */

  ZeroMem (&F->XPm1aEvtBlk, sizeof (F->XPm1aEvtBlk));
  ZeroMem (&F->XPm1bEvtBlk, sizeof (F->XPm1bEvtBlk));
  ZeroMem (&F->XPm1aCntBlk, sizeof (F->XPm1aCntBlk));
  ZeroMem (&F->XPm1bCntBlk, sizeof (F->XPm1bCntBlk));
  ZeroMem (&F->XPm2CntBlk, sizeof (F->XPm2CntBlk));
  ZeroMem (&F->XPmTmrBlk, sizeof (F->XPmTmrBlk));
  ZeroMem (&F->XGpe0Blk, sizeof (F->XGpe0Blk));
  ZeroMem (&F->XGpe1Blk, sizeof (F->XGpe1Blk));
  ZeroMem (&F->SleepControlReg, sizeof (F->SleepControlReg));
  ZeroMem (&F->SleepStatusReg, sizeof (F->SleepStatusReg));

  F->HypervisorVendorIdentity = 0;

  return F;
}

/* ---------------- MADT ---------------- */

STATIC
VOID *
XrBuildMadt (
  VOID
  )
{
  EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER  *Madt;
  EFI_ACPI_6_5_GIC_STRUCTURE                          *Gicc;
  EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE               *Gicd;
  UINTN                                               Size;
  UINTN                                               Index;

  Size  = sizeof (EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER);
  Size += XR_NR_CPUS * sizeof (EFI_ACPI_6_5_GIC_STRUCTURE);
  Size += sizeof (EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE);

  Madt = XrAllocTable (Size);
  if (Madt == NULL) {
    return NULL;
  }

  XrFillHeader (&Madt->Header, SIGNATURE_32 ('A', 'P', 'I', 'C'), 5, (UINT32)Size, "MADT    ");
  Madt->LocalApicAddress = 0;  /* Reserved on ARM; GICD is its own MADT record. */
  Madt->Flags = 0;  /* 未提供 PIC */

  Gicc = (EFI_ACPI_6_5_GIC_STRUCTURE *)((UINT8 *)Madt + sizeof (EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER));
  for (Index = 0; Index < XR_NR_CPUS; Index++) {
    SetMem (Gicc, sizeof (*Gicc), 0);
    Gicc->Type                         = EFI_ACPI_6_5_GIC;
    Gicc->Length                       = sizeof (EFI_ACPI_6_5_GIC_STRUCTURE);
    Gicc->Reserved                     = 0;
    Gicc->CPUInterfaceNumber           = (UINT32)Index;
    Gicc->AcpiProcessorUid             = (UINT32)Index;
    Gicc->Flags                        = EFI_ACPI_6_5_GIC_ENABLED;
    Gicc->ParkingProtocolVersion       = 0;
    Gicc->PerformanceInterruptGsiv     = 23;              /* PMU overflow, PPI 7 */
    Gicc->ParkedAddress                = 0;
    Gicc->PhysicalBaseAddress          = 0;  /* GICv3 system-register CPU interface. */
    Gicc->GICV                         = 0;
    Gicc->GICH                         = 0;
    Gicc->VGICMaintenanceInterrupt     = XR_VGIC_MI_GSIV;
    Gicc->GICRBaseAddress              = XR_GICR_BASE + Index * XR_GICR_STRIDE;
    Gicc->MPIDR                        = (UINT64)Index << 8;   /* DT cpu reg: Aff1=Index */
    Gicc->ProcessorPowerEfficiencyClass = (Index < 2) ? 0 : ((Index < 4) ? 1 : ((Index < 8) ? 2 : 3));
    Gicc->Reserved2                    = 0;
    Gicc->SpeOverflowInterrupt         = 0;
    Gicc->TrbeInterrupt                = 0;
    Gicc++;
  }

  Gicd = (EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE *)Gicc;
  Gicd->Type = EFI_ACPI_6_5_GICD;
  Gicd->Length = sizeof (*Gicd);
  Gicd->GicId = 0;
  Gicd->PhysicalBaseAddress = XR_GICD_BASE;
  Gicd->SystemVectorBase = 0;
  Gicd->GicVersion = EFI_ACPI_6_5_GIC_V3;
  return Madt;
}

/* ---------------- GTDT ---------------- */

STATIC
VOID *
XrBuildGtdt (
  VOID
  )
{
  EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE  *G;

  G = XrAllocTable (sizeof (*G));
  if (G == NULL) {
    return NULL;
  }

  XrFillHeader (&G->Header, SIGNATURE_32 ('G', 'T', 'D', 'T'), 3, sizeof (*G), "GTDT    ");

  G->CntControlBasePhysicalAddress = MAX_UINT64; /* No memory-mapped control block. */
  G->Reserved                      = 0;
  G->SecurePL1TimerGSIV            = XR_TIMER_S_PL1_GSIV;
  G->SecurePL1TimerFlags           = XR_GTDT_TIMER_FLAGS;
  G->NonSecurePL1TimerGSIV         = XR_TIMER_NS_PL1_GSIV;
  G->NonSecurePL1TimerFlags        = XR_GTDT_TIMER_FLAGS;
  G->VirtualTimerGSIV              = XR_TIMER_VIRT_GSIV;
  G->VirtualTimerFlags             = XR_GTDT_TIMER_FLAGS;
  G->NonSecurePL2TimerGSIV         = XR_TIMER_EL2_GSIV;
  G->NonSecurePL2TimerFlags        = XR_GTDT_TIMER_FLAGS;
  G->CntReadBasePhysicalAddress    = MAX_UINT64; /* No memory-mapped read block. */
  G->PlatformTimerCount            = 0;
  G->PlatformTimerOffset           = 0;
  G->VirtualPL2TimerGSIV           = 0;
  G->VirtualPL2TimerFlags          = 0;

  return G;
}

/* ---------------- DBG2 ---------------- */

#pragma pack(1)
typedef struct {
  UINT8   Revision;
  UINT16  Length;
  UINT8   RegCount;
  UINT16  NsStringLength;
  UINT16  NsStringOffset;
  UINT16  OemDataLength;
  UINT16  OemDataOffset;
  UINT16  PortType;
  UINT16  PortSubtype;
  UINT16  Reserved;
  UINT16  BaseAddrRegOffset;
  UINT16  AddrSizeRegOffset;
} XR_DBG2_DEV_INFO;
#pragma pack()

#define XR_DBG2_NS_STRING  "\\_SB.UAR3"

STATIC __attribute__((unused))
VOID *
XrBuildDbg2 (
  VOID
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *T;
  XR_DBG2_DEV_INFO             *Dev;
  UINT8                        *U8;
  UINTN                         Size;
  UINTN                         DevOffset;
  UINTN                         GasOffset;
  UINTN                         SizeRegOffset;
  UINTN                         NsOffset;
  UINTN                         NsLen;

  NsLen         = sizeof (XR_DBG2_NS_STRING);   /* 含 NUL */
  DevOffset     = sizeof (EFI_ACPI_DESCRIPTION_HEADER) + 8; /* Offset + count. */
  GasOffset     = DevOffset + sizeof (XR_DBG2_DEV_INFO);
  SizeRegOffset = GasOffset + sizeof (EFI_ACPI_6_5_GENERIC_ADDRESS_STRUCTURE);
  NsOffset      = SizeRegOffset + sizeof (UINT32);

  Size = NsOffset + NsLen;
  T    = XrAllocTable (Size);
  if (T == NULL) {
    return NULL;
  }

  XrFillHeader (T, SIGNATURE_32 ('D', 'B', 'G', '2'), 0, (UINT32)Size, "DBG2    ");
  U8 = (UINT8 *)T;

  *(UINT32 *)(U8 + 36) = (UINT32)DevOffset; /* OffsetDbgDeviceInfo */
  *(UINT32 *)(U8 + 40) = 1;                 /* NumberDbgDeviceInfo */

  Dev = (XR_DBG2_DEV_INFO *)(U8 + DevOffset);
  SetMem (Dev, sizeof (*Dev), 0);
  Dev->Revision           = 0;
  Dev->Length             = (UINT16)(Size - DevOffset);
  Dev->RegCount           = 1;
  Dev->NsStringLength    = (UINT16)NsLen;
  Dev->NsStringOffset    = (UINT16)(NsOffset - DevOffset);
  Dev->OemDataLength      = 0;
  Dev->OemDataOffset      = 0;
  Dev->PortType           = 0x8000;       /* Generic UART */
  Dev->PortSubtype        = 0x0000;       /* FIFO UART */
  Dev->Reserved           = 0;
  Dev->BaseAddrRegOffset  = (UINT16)(GasOffset - DevOffset);
  Dev->AddrSizeRegOffset  = (UINT16)(SizeRegOffset - DevOffset);

  {
    EFI_ACPI_6_5_GENERIC_ADDRESS_STRUCTURE  *Gas;

    Gas    = (EFI_ACPI_6_5_GENERIC_ADDRESS_STRUCTURE *)(U8 + GasOffset);
    ZeroMem (Gas, sizeof (*Gas));
    Gas->AddressSpaceId    = EFI_ACPI_6_5_SYSTEM_MEMORY;
    Gas->RegisterBitWidth  = 8;
    Gas->RegisterBitOffset = 0;
    Gas->AccessSize        = 3;             /* GAS enum 3 = DWORD, not 4 (QWORD). */
    Gas->Address           = XR_UART_BASE;
  }

  {
    UINT32 AddressSize = 0x1000;
    CopyMem (U8 + SizeRegOffset, &AddressSize, sizeof (AddressSize));
  }
  CopyMem (U8 + NsOffset, XR_DBG2_NS_STRING, NsLen);

  return T;
}

/* ---------------- SPCR ---------------- */

#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER               Header;
  UINT8                                     InterfaceType;
  UINT8                                     Reserved1[3];
  EFI_ACPI_6_5_GENERIC_ADDRESS_STRUCTURE    BaseAddress;
  UINT8                                     InterruptType;
  UINT8                                     Irq;
  UINT32                                    Gsiv;
  UINT8                                     BaudRate;
  UINT8                                     Parity;
  UINT8                                     StopBits;
  UINT8                                     FlowControl;
  UINT8                                     TerminalType;
  UINT8                                     Language;
  UINT16                                    PciDeviceId;
  UINT16                                    PciVendorId;
  UINT8                                     PciBusNumber;
  UINT8                                     PciDeviceNumber;
  UINT8                                     PciFunctionNumber;
  UINT32                                    PciFlags;
  UINT8                                     PciSegment;
  UINT32                                    Reserved2;
} XR_SPCR_TABLE;
#pragma pack()

STATIC __attribute__((unused))
VOID *
XrBuildSpcr (
  VOID
  )
{
  XR_SPCR_TABLE  *S;

  S = XrAllocTable (sizeof (*S));
  if (S == NULL) {
    return NULL;
  }

  /* This 80-byte layout is SPCR revision 2, not the larger revision 4 layout. */
  XrFillHeader (&S->Header, SIGNATURE_32 ('S', 'P', 'C', 'R'), 2, sizeof (*S), "SPCR    ");
  S->InterfaceType       = 0x00;            /* Full 16550 */
  S->Reserved1[0]        = 0;
  S->Reserved1[1]        = 0;
  S->Reserved1[2]        = 0;

  S->BaseAddress.AddressSpaceId    = EFI_ACPI_6_5_SYSTEM_MEMORY;
  S->BaseAddress.RegisterBitWidth  = 8;
  S->BaseAddress.RegisterBitOffset = 0;
  S->BaseAddress.AccessSize        = 3;      /* GAS DWORD access enum. */
  S->BaseAddress.Address           = XR_UART_BASE;

  S->InterruptType       = 0x08;            /* bit3: GIC SPI */
  S->Irq                 = 0;
  S->Gsiv                = XR_UART_GSIV;
  S->BaudRate            = 7;               /* 115200 */
  S->Parity              = 0;
  S->StopBits            = 1;
  S->FlowControl         = 0;
  S->TerminalType        = 3;               /* ANSI */
  S->Language            = 0;
  S->PciDeviceId         = 0xFFFF;
  S->PciVendorId         = 0xFFFF;
  S->PciBusNumber        = 0;
  S->PciDeviceNumber     = 0;
  S->PciFunctionNumber   = 0;
  S->PciFlags            = 0;
  S->PciSegment          = 0;
  S->Reserved2           = 0;

  return S;
}

/* ---------------- PPTT ---------------- */

/* 4 簇拓扑（实机 DTB cpu-map）：cluster0=2核 cluster1=2核 cluster2=4核 cluster3=2核 */
STATIC CONST UINT8  mClusterSizes[4] = { 2, 2, 4, 2 };
#define XR_NR_CLUSTERS  4

STATIC
VOID *
XrBuildPptt (
  VOID
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *T;
  UINT8                        *U8;
  UINTN                         Size;
  UINTN                         PkgOffset;
  UINTN                         ClusterOffsets[XR_NR_CLUSTERS];
  UINTN                         CoreBase;
  UINTN                         Index;
  UINTN                         CoreIndex;

  PkgOffset = sizeof (EFI_ACPI_DESCRIPTION_HEADER);
  CoreBase  = PkgOffset + 20 + XR_NR_CLUSTERS * 20;
  Size      = CoreBase + XR_NR_CPUS * 20;

  T = XrAllocTable (Size);
  if (T == NULL) {
    return NULL;
  }

  XrFillHeader (T, SIGNATURE_32 ('P', 'P', 'T', 'T'), 4, (UINT32)Size, "PPTT    ");
  U8 = (UINT8 *)T;

  /* Package 节点 */
  U8[PkgOffset + 0] = 0;                       /* Type 0: hierarchy node */
  U8[PkgOffset + 1] = 20;                      /* Length */
  *(UINT32 *)(U8 + PkgOffset + 4)  = XR_PPTT_PKG_FLAGS;
  *(UINT32 *)(U8 + PkgOffset + 8)  = 0;            /* Parent: none (null offset). */
  *(UINT32 *)(U8 + PkgOffset + 12) = 0;            /* ProcId unused */
  *(UINT32 *)(U8 + PkgOffset + 16) = 0;

  /* Cluster 节点 */
  for (Index = 0; Index < XR_NR_CLUSTERS; Index++) {
    UINTN  N = PkgOffset + 20 + Index * 20;

    ClusterOffsets[Index] = N;
    U8[N + 0] = 0;                            /* Type 0 */
    U8[N + 1] = 20;                           /* Length */
    *(UINT32 *)(U8 + N + 4)  = 0;             /* flags: 非 package 非 leaf */
    *(UINT32 *)(U8 + N + 8)  = (UINT32)PkgOffset;  /* Parent = package */
    *(UINT32 *)(U8 + N + 12) = 0;
    *(UINT32 *)(U8 + N + 16) = 0;
  }

  /* Core 节点（AcpiProcessorId 0..9 与 MADT GICC 一致）*/
  CoreIndex = 0;
  for (Index = 0; Index < XR_NR_CLUSTERS; Index++) {
    UINTN  n;

    for (n = 0; n < mClusterSizes[Index]; n++) {
      UINT8  *N = U8 + CoreBase + CoreIndex * 20;

      N[0]      = 0;                              /* Type 0 */
      N[1]      = 20;                             /* Length */
      *(UINT32 *)(N + 4)  = XR_PPTT_CORE_FLAGS;
      *(UINT32 *)(N + 8)  = (UINT32)ClusterOffsets[Index];  /* Parent = cluster */
      *(UINT32 *)(N + 12) = (UINT32)CoreIndex;    /* ACPI Processor UID */
      *(UINT32 *)(N + 16) = 0;
      CoreIndex++;
    }
  }

  return T;
}

/* ---------------- DSDT ---------------- */

STATIC
VOID *
XrBuildDsdt (
  VOID
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *T;
  UINT8                        *Aml;
  UINTN                        Size;

  /* iasl 产物包含完整表头，直接整表拷贝再改 OEM 字段 */
  Aml  = mXhciReady ? mXrDsdtFullAml : mXrDsdtAml;
  Size = mXhciReady ? mXrDsdtFullAmlSize : mXrDsdtAmlSize;
  if ((Size < sizeof (*T)) || (Size > 1024 * 1024) ||
      (((EFI_ACPI_DESCRIPTION_HEADER *)Aml)->Signature !=
       SIGNATURE_32 ('D', 'S', 'D', 'T')) ||
      (((EFI_ACPI_DESCRIPTION_HEADER *)Aml)->Length != Size) ||
      (XrChecksum (Aml, Size) != 0)) {
    mAllocationStatus = EFI_COMPROMISED_DATA;
    return NULL;
  }

  T = XrAllocTable (Size);
  if (T == NULL) {
    return NULL;
  }

  CopyMem (T, Aml, Size);
  CopyMem (T->OemId, XR_OEM_ID, 6);
  CopyMem (&T->OemTableId, "XRDJ    ", 8);
  T->CreatorId       = SIGNATURE_32 ('X', 'W', 'O', 'A');
  T->CreatorRevision = 0x00000001;
  T->Checksum        = 0;
  T->Checksum        = XrChecksum ((UINT8 *)T, Size);

  return T;
}

/* ---------------- 入口 ---------------- */

EFI_STATUS
XrInstallAcpiTables (
  VOID
  )
{
  EFI_ACPI_6_5_ROOT_SYSTEM_DESCRIPTION_POINTER *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                 *Tables[4];
  EFI_ACPI_DESCRIPTION_HEADER                 *Xsdt;
  EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE    *Facp;
  EFI_ACPI_DESCRIPTION_HEADER                 *Dsdt;
  UINTN                                       Index;
  UINTN                                       GuidIndex;
  UINTN                                       Size;
  UINT64                                      Address;
  EFI_STATUS                                  Status;
  EFI_STATUS                                  Cleanup;

  if (mActive || (mOwnedCount != 0)) {
    return EFI_ALREADY_STARTED;
  }
  ZeroMem (mOriginalAcpi, sizeof (mOriginalAcpi));
  ZeroMem (mOriginalPresent, sizeof (mOriginalPresent));
  ZeroMem (mChanged, sizeof (mChanged));
  mAllocationStatus = EFI_SUCCESS;
  for (Index = 0; Index < gST->NumberOfTableEntries; Index++) {
    for (GuidIndex = 0; GuidIndex < 2; GuidIndex++) {
      if (CompareMem (&gST->ConfigurationTable[Index].VendorGuid,
                      mAcpiGuids[GuidIndex], sizeof (EFI_GUID)) == 0) {
        // Ambiguous or null original configuration entries cannot be safely restored.
        if (mOriginalPresent[GuidIndex] ||
            (gST->ConfigurationTable[Index].VendorTable == NULL)) {
          return EFI_COMPROMISED_DATA;
        }
        mOriginalPresent[GuidIndex] = TRUE;
        mOriginalAcpi[GuidIndex] = gST->ConfigurationTable[Index].VendorTable;
      }
    }
  }

  Dsdt = XrBuildDsdt ();
  Facp = XrBuildFacp ();
  Tables[0] = (EFI_ACPI_DESCRIPTION_HEADER *)Facp;
  Tables[1] = XrBuildMadt ();
  Tables[2] = XrBuildGtdt ();
  Tables[3] = XrBuildPptt ();
  if (EFI_ERROR (mAllocationStatus)) {
    Status = mAllocationStatus;
    goto Failed;
  }
  if ((Dsdt == NULL) || (Facp == NULL)) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Failed;
  }
  Facp->XDsdt = (UINT64)(UINTN)Dsdt;
  // DSDT is reachable through FADT, not an extra XSDT entry.
  for (Index = 0; Index < 4; Index++) {
    if (Tables[Index] == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      goto Failed;
    }
    Tables[Index]->Checksum = 0;
    Tables[Index]->Checksum = XrChecksum ((UINT8 *)Tables[Index], Tables[Index]->Length);
  }

  Size = sizeof (EFI_ACPI_DESCRIPTION_HEADER) + 4 * sizeof (UINT64);
  Xsdt = XrAllocTable (Size);
  Rsdp = XrAllocTable (sizeof (*Rsdp));
  if ((Xsdt == NULL) || (Rsdp == NULL)) {
    Status = mAllocationStatus;
    goto Failed;
  }
  XrFillHeader (Xsdt, SIGNATURE_32 ('X', 'S', 'D', 'T'), 1, (UINT32)Size, "XSDT    ");
  for (Index = 0; Index < 4; Index++) {
    Address = (UINT64)(UINTN)Tables[Index];
    CopyMem ((UINT8 *)Xsdt + sizeof (*Xsdt) + Index * sizeof (Address),
             &Address, sizeof (Address));  // XSDT slots are not naturally aligned.
  }
  Xsdt->Checksum = XrChecksum ((UINT8 *)Xsdt, Size);
  CopyMem (&Rsdp->Signature, "RSD PTR ", 8);
  CopyMem (Rsdp->OemId, XR_OEM_ID, 6);
  Rsdp->Revision = 2;
  Rsdp->RsdtAddress = 0;
  Rsdp->Length = sizeof (*Rsdp);
  Rsdp->XsdtAddress = (UINT64)(UINTN)Xsdt;
  Rsdp->Checksum = XrChecksum ((UINT8 *)Rsdp, 20);
  Rsdp->ExtendedChecksum = XrChecksum ((UINT8 *)Rsdp, sizeof (*Rsdp));

  mActive = TRUE;
  // There is no ACPI 1.0 RSDT: temporarily remove the old 1.0 entry, restore on return.
  if (mOriginalPresent[0]) {
    Status = gBS->InstallConfigurationTable (mAcpiGuids[0], NULL);
    if (EFI_ERROR (Status)) {
      goto Failed;
    }
    mChanged[0] = TRUE;
  }
  Status = gBS->InstallConfigurationTable (mAcpiGuids[1], Rsdp);
  if (EFI_ERROR (Status)) {
    goto Failed;
  }
  mChanged[1] = TRUE;
  DEBUG ((DEBUG_ERROR, "[O1Win] ACPI install: 4 XSDT tables + DSDT, RSDP=%p status=%r; unverified platform\n",
         Rsdp, Status));
  return Status;
Failed:
  Cleanup = XrRollbackAcpiTables ();
  DEBUG ((DEBUG_ERROR, "[O1Win] ACPI install failed: %r rollback=%r\n", Status, Cleanup));
  return EFI_ERROR (Cleanup) ? Cleanup : Status;
}

/* ---------------- Minimal single-BSP RAM-only native ACPI ---------------- */

/*
  Compiled and disassembled with iasl 20230628 (0 errors/warnings):
    DefinitionBlock ("", "DSDT", 2, "XRINGO", "XRRAMCPU", 1) {
      Scope (\_SB) {
        Device (CPU0) {
          Name (_HID, "ACPI0007")
          Name (_UID, Zero)
          Name (_STA, 0x0F)
        }
      }
    }
  Full compiled table, 77 bytes. No resource, operation region, peripheral,
  power-management method, or secondary CPU. Tests round-trip the AML body
  through iasl; header/checksum are refreshed with the existing helpers.
*/
STATIC CONST UINT8  mWindowsRamDsdtAml[] = {
  0x44, 0x53, 0x44, 0x54, 0x10, 0x01, 0x00, 0x00, 0x02, 0xA4, 0x58, 0x52, 0x49, 0x4E, 0x47, 0x4F, 0x58, 0x52, 0x52, 0x41, 0x4D, 0x58, 0x48, 0x43, 0x01, 0x00, 0x00, 0x00, 0x49, 0x4E, 0x54, 0x4C, 0x28, 0x06, 0x23, 0x20, 0x10, 0x4B, 0x0E, 0x5F, 0x53, 0x42, 0x5F, 0x5B, 0x82, 0x21, 0x43, 0x50, 0x55, 0x30, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x41, 0x43, 0x50, 0x49, 0x30, 0x30, 0x30, 0x37, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x00, 0x08, 0x5F, 0x53, 0x54, 0x41, 0x0A, 0x0F, 0x5B, 0x82, 0x16, 0x50, 0x57, 0x52, 0x42, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0C, 0x41, 0xD0, 0x0C, 0x0C, 0x08, 0x5F, 0x53, 0x54, 0x41, 0x0A, 0x0F, 0x5B, 0x82, 0x48, 0x0A, 0x58, 0x48, 0x43, 0x30, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x50, 0x4E, 0x50, 0x30, 0x44, 0x31, 0x30, 0x00, 0x08, 0x5F, 0x43, 0x43, 0x41, 0x01, 0x08, 0x5F, 0x53, 0x54, 0x52, 0x11, 0x46, 0x04, 0x0A, 0x42, 0x58, 0x00, 0x52, 0x00, 0x49, 0x00, 0x4E, 0x00, 0x47, 0x00, 0x20, 0x00, 0x4F, 0x00, 0x31, 0x00, 0x20, 0x00, 0x55, 0x00, 0x53, 0x00, 0x42, 0x00, 0x20, 0x00, 0x33, 0x00, 0x2E, 0x00, 0x30, 0x00, 0x20, 0x00, 0x48, 0x00, 0x6F, 0x00, 0x73, 0x00, 0x74, 0x00, 0x20, 0x00, 0x43, 0x00, 0x6F, 0x00, 0x6E, 0x00, 0x74, 0x00, 0x72, 0x00, 0x6F, 0x00, 0x6C, 0x00, 0x6C, 0x00, 0x65, 0x00, 0x72, 0x00, 0x00, 0x00, 0x08, 0x5F, 0x43, 0x52, 0x53, 0x11, 0x3C, 0x0A, 0x39, 0x8A, 0x2B, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAC, 0xE1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xAC, 0xE1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x89, 0x06, 0x00, 0x05, 0x01, 0x50, 0x00, 0x00, 0x00, 0x79, 0x00
};

STATIC
VOID *
XrBuildWindowsRamDsdt (
  VOID
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *T;

  T = XrAllocTable (sizeof (mWindowsRamDsdtAml));
  if (T == NULL) {
    return NULL;
  }
  CopyMem (T, mWindowsRamDsdtAml, sizeof (mWindowsRamDsdtAml));
  XrFillHeader (T, SIGNATURE_32 ('D', 'S', 'D', 'T'), 2,
                sizeof (mWindowsRamDsdtAml), "XRRAMCPU");
  T->Checksum = XrChecksum ((UINT8 *)T, T->Length);
  return T;
}

STATIC
VOID *
XrBuildWindowsRamMadt (
  UINT64                BspMpidr,
  EFI_PHYSICAL_ADDRESS  GicdAddress,
  EFI_PHYSICAL_ADDRESS  GicrAddress
  )
{
  EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER  *M;
  EFI_ACPI_6_5_GIC_STRUCTURE                         *C;
  EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE              *D;
  UINTN                                              Size;

  Size = sizeof (*M) + sizeof (*C) + sizeof (*D);
  M = XrAllocTable (Size);
  if (M == NULL) {
    return NULL;
  }
  XrFillHeader (&M->Header, SIGNATURE_32 ('A', 'P', 'I', 'C'),
                EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION,
                (UINT32)Size, "RAMMADT ");
  C = (EFI_ACPI_6_5_GIC_STRUCTURE *)((UINT8 *)M + sizeof (*M));
  C->Type             = EFI_ACPI_6_5_GIC;
  C->Length           = sizeof (*C);
  C->CPUInterfaceNumber = 0;
  C->AcpiProcessorUid = 0;
  C->Flags            = EFI_ACPI_6_5_GIC_ENABLED;
  C->GICRBaseAddress  = GicrAddress;
  // MADT MPIDR contains only Aff3:Aff2:Aff1:Aff0, not MPIDR_EL1 U/MT/RES1.
  C->MPIDR            = BspMpidr & 0x000000FF00FFFFFFULL;
  // PMU, VGIC maintenance, SPE/TRBE and parking interfaces are not qualified.
  D = (EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE *)((UINT8 *)C + sizeof (*C));
  D->Type                = EFI_ACPI_6_5_GICD;
  D->Length              = sizeof (*D);
  D->PhysicalBaseAddress = GicdAddress;
  D->GicVersion          = EFI_ACPI_6_5_GIC_V3;
  return M;
}

STATIC
VOID *
XrBuildWindowsRamGtdt (
  CONST XR_WINDOWS_RAM_TIMER_GSIV  *TimerGsiv
  )
{
  EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE  *G;

  G = XrAllocTable (sizeof (*G));
  if (G == NULL) {
    return NULL;
  }
  XrFillHeader (&G->Header, SIGNATURE_32 ('G', 'T', 'D', 'T'),
                EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE_REVISION,
                sizeof (*G), "RAMGTDT ");
  G->CntControlBasePhysicalAddress = MAX_UINT64;
  G->CntReadBasePhysicalAddress    = MAX_UINT64;
  G->NonSecurePL1TimerGSIV         = TimerGsiv->NonSecurePL1;
  // Architected timer PPIs are level, active-high; keep legacy full tables separate.
  G->NonSecurePL1TimerFlags        = 0;
  G->VirtualTimerGSIV              = TimerGsiv->Virtual;
  G->VirtualTimerFlags             = 0;
  // No secure/EL2, platform timer, MMIO counter, or always-on capability claim.
  return G;
}

STATIC
EFI_STATUS
XrInstallWindowsRamAcpiProfile (
  UINT64                          BspMpidr,
  EFI_PHYSICAL_ADDRESS            Gicd,
  EFI_PHYSICAL_ADDRESS            Gicr,
  CONST XR_WINDOWS_RAM_TIMER_GSIV  *TimerGsiv,
  UINT64                          Frequency,
  BOOLEAN                         Qemu
  )
{
  EFI_ACPI_6_5_ROOT_SYSTEM_DESCRIPTION_POINTER  *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                  *Tables[3];
  EFI_ACPI_DESCRIPTION_HEADER                  *Xsdt;
  EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE     *Facp;
  EFI_ACPI_DESCRIPTION_HEADER                  *Dsdt;
  UINTN                                        Index;
  UINTN                                        GuidIndex;
  UINTN                                        Size;
  UINT64                                       Address;
  EFI_STATUS                                   Status;
  EFI_STATUS                                   Cleanup;

  if (mActive || (mOwnedCount != 0)) {
    return EFI_ALREADY_STARTED;
  }
  // GICv3 distributor/redistributor frames are 64-KiB aligned. Timers are PPIs.
  // CNTFRQ is a 32-bit architectural register, not an invented GTDT field.
  if ((TimerGsiv == NULL) || (Frequency == 0) || (Frequency > MAX_UINT32) ||
      (Gicd == 0) || (Gicr == 0) || (Gicd == Gicr) ||
      ((Gicd & 0xFFFF) != 0) || ((Gicr & 0xFFFF) != 0) ||
      (TimerGsiv->NonSecurePL1 < 16) || (TimerGsiv->NonSecurePL1 > 31) ||
      (TimerGsiv->Virtual < 16) || (TimerGsiv->Virtual > 31) ||
      (TimerGsiv->NonSecurePL1 == TimerGsiv->Virtual) ||
      (gBS == NULL) || (gST == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  if (Qemu && (Gicd != 0x08000000 || Gicr != 0x080A0000 ||
      (BspMpidr & 0x000000FF00FFFFFFULL) != 0 || TimerGsiv->NonSecurePL1 != 30 || TimerGsiv->Virtual != 27)) {
    return EFI_UNSUPPORTED;
  }
  if ((gST->NumberOfTableEntries != 0) && (gST->ConfigurationTable == NULL)) {
    return EFI_COMPROMISED_DATA;
  }

  // Same snapshot/ownership transaction as the default path, which is unchanged.
  ZeroMem (mOriginalAcpi, sizeof (mOriginalAcpi));
  ZeroMem (mOriginalPresent, sizeof (mOriginalPresent));
  ZeroMem (mChanged, sizeof (mChanged));
  mAllocationStatus = EFI_SUCCESS;
  for (Index = 0; Index < gST->NumberOfTableEntries; Index++) {
    for (GuidIndex = 0; GuidIndex < 2; GuidIndex++) {
      if (CompareMem (&gST->ConfigurationTable[Index].VendorGuid,
                      mAcpiGuids[GuidIndex], sizeof (EFI_GUID)) == 0) {
        if (mOriginalPresent[GuidIndex] ||
            (gST->ConfigurationTable[Index].VendorTable == NULL)) {
          return EFI_COMPROMISED_DATA;
        }
        mOriginalPresent[GuidIndex] = TRUE;
        mOriginalAcpi[GuidIndex] = gST->ConfigurationTable[Index].VendorTable;
      }
    }
  }

  Dsdt = XrBuildWindowsRamDsdt ();
  Facp = XrBuildFacp ();
  Tables[0] = (EFI_ACPI_DESCRIPTION_HEADER *)Facp;
  Tables[1] = XrBuildWindowsRamMadt (BspMpidr, Gicd, Gicr);
  Tables[2] = XrBuildWindowsRamGtdt (TimerGsiv);
  if (EFI_ERROR (mAllocationStatus)) {
    Status = mAllocationStatus;
    goto Failed;
  }
  if ((Dsdt == NULL) || (Facp == NULL)) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Failed;
  }
  if (Qemu) {
    EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE *Gtdt = (VOID *)Tables[2];
    Facp->ArmBootArch |= EFI_ACPI_6_5_ARM_PSCI_USE_HVC;
    Gtdt->NonSecurePL1TimerFlags = 0; // QEMU: level, active-high, validated by caller.
    Gtdt->VirtualTimerFlags = 0;
  }
  Facp->PreferredPmProfile = EFI_ACPI_6_5_PM_PROFILE_UNSPECIFIED;
  Facp->XDsdt = (UINT64)(UINTN)Dsdt;
  // No 32-bit DSDT/FACS reference or legacy PM register; PSCI uses SMC.
  for (Index = 0; Index < 3; Index++) {
    if (Tables[Index] == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      goto Failed;
    }
    Tables[Index]->Checksum = 0;
    Tables[Index]->Checksum = XrChecksum ((UINT8 *)Tables[Index], Tables[Index]->Length);
  }

  Size = sizeof (*Xsdt) + 3 * sizeof (UINT64);
  Xsdt = XrAllocTable (Size);
  Rsdp = XrAllocTable (sizeof (*Rsdp));
  if ((Xsdt == NULL) || (Rsdp == NULL)) {
    Status = mAllocationStatus;
    goto Failed;
  }
  XrFillHeader (Xsdt, SIGNATURE_32 ('X', 'S', 'D', 'T'), 1, (UINT32)Size, "RAMXSDT ");
  for (Index = 0; Index < 3; Index++) {
    Address = (UINT64)(UINTN)Tables[Index];
    CopyMem ((UINT8 *)Xsdt + sizeof (*Xsdt) + Index * sizeof (Address),
             &Address, sizeof (Address));
  }
  Xsdt->Checksum = XrChecksum ((UINT8 *)Xsdt, Size);
  CopyMem (&Rsdp->Signature, "RSD PTR ", 8);
  CopyMem (Rsdp->OemId, XR_OEM_ID, 6);
  Rsdp->Revision = EFI_ACPI_6_5_ROOT_SYSTEM_DESCRIPTION_POINTER_REVISION;
  Rsdp->RsdtAddress = 0;
  Rsdp->Length = sizeof (*Rsdp);
  Rsdp->XsdtAddress = (UINT64)(UINTN)Xsdt;
  Rsdp->Checksum = XrChecksum ((UINT8 *)Rsdp, 20);
  Rsdp->ExtendedChecksum = XrChecksum ((UINT8 *)Rsdp, sizeof (*Rsdp));

  mActive = TRUE;
  if (mOriginalPresent[0]) {
    Status = gBS->InstallConfigurationTable (mAcpiGuids[0], NULL);
    if (EFI_ERROR (Status)) {
      goto Failed;
    }
    mChanged[0] = TRUE;
  }
  Status = gBS->InstallConfigurationTable (mAcpiGuids[1], Rsdp);
  if (EFI_ERROR (Status)) {
    goto Failed;
  }
  mChanged[1] = TRUE;
  DEBUG ((DEBUG_ERROR, "[O1Win] BSP RAM ACPI: 3 XSDT tables + CPU-only DSDT, RSDP=%p; Windows platform unverified\n",
         Rsdp));
  return Status;
Failed:
  Cleanup = XrRollbackAcpiTables ();
  DEBUG ((DEBUG_ERROR, "[O1Win] BSP RAM ACPI install failed: %r rollback=%r\n", Status, Cleanup));
  return EFI_ERROR (Cleanup) ? Cleanup : Status;
}

EFI_STATUS
XrInstallWindowsRamAcpi (
  UINT64 BspMpidr, EFI_PHYSICAL_ADDRESS Gicd, EFI_PHYSICAL_ADDRESS Gicr,
  CONST XR_WINDOWS_RAM_TIMER_GSIV *TimerGsiv, UINT64 Frequency
  )
{
  return XrInstallWindowsRamAcpiProfile (BspMpidr, Gicd, Gicr, TimerGsiv, Frequency, FALSE);
}

EFI_STATUS
XrInstallWindowsQemuRamAcpi (
  UINT64 BspMpidr, EFI_PHYSICAL_ADDRESS Gicd, EFI_PHYSICAL_ADDRESS Gicr,
  CONST XR_WINDOWS_RAM_TIMER_GSIV *TimerGsiv, UINT64 Frequency
  )
{
  return XrInstallWindowsRamAcpiProfile (BspMpidr, Gicd, Gicr, TimerGsiv, Frequency, TRUE);
}
