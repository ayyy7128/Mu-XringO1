#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleFileSystem.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include "XrAcpi.h"

extern CONST UINT16  mXrUsbComboFw[];
extern UINTN         mXrUsbComboFwSize;

STATIC EFI_EVENT  mO1EbsNotifyEvent;
STATIC EFI_EVENT  mO1EbsCallbackEvent;
STATIC BOOLEAN    mO1XhciReady;
STATIC EFI_FILE_HANDLE  mO1LogRoot;
STATIC UINTN            mO1LogOffset;
STATIC BOOLEAN          mO1LogReady;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  *mO1Gop;
STATIC UINT32           mO1Stage;
STATIC UINT32           mO1FailCode;
STATIC UINT32           mO1TcaTcpcPre;
STATIC EFI_HANDLE       mO1UsbDeviceHandle;
STATIC BOOLEAN          mO1TcpcPresent;
STATIC UINT8            mO1TcpcSavedRole;

STATIC
VOID
O1GfxFill (
  IN UINT32  X,
  IN UINT32  Y,
  IN UINT32  Width,
  IN UINT32  Height,
  IN UINT8   Red,
  IN UINT8   Green,
  IN UINT8   Blue
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Pixel;

  if (mO1Gop == NULL) {
    return;
  }
  Pixel.Blue     = Blue;
  Pixel.Green    = Green;
  Pixel.Red      = Red;
  Pixel.Reserved = 0;
  mO1Gop->Blt (
             mO1Gop,
             &Pixel,
             EfiBltVideoFill,
             0,
             0,
             X,
             Y,
             Width,
             Height,
             0
             );
}

STATIC
VOID
O1GfxInit (
  VOID
  )
{
  EFI_STATUS  Status;

  Status = gBS->LocateProtocol (
                  &gEfiGraphicsOutputProtocolGuid,
                  NULL,
                  (VOID **)&mO1Gop
                  );
  if (EFI_ERROR (Status)) {
    mO1Gop = NULL;
    return;
  }
}

STATIC
VOID
O1GfxStage (
  VOID
  )
{
}

STATIC
VOID
O1GfxResult (
  IN BOOLEAN  Success
  )
{
  if (mO1Gop == NULL) {
    return;
  }
  if (Success) {
    O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
               mO1Gop->Mode->Info->VerticalResolution, 0, 0xFF, 0);
  } else {
    O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
               mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0, 0);
  }
}

STATIC
VOID
O1GfxResultCode (
  IN UINT32  Code
  )
{
  if (mO1Gop == NULL) {
    return;
  }
  switch (Code) {
    case 1:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0xFF, 0);
      break;
    case 2:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0, 0, 0xFF);
      break;
    case 3:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0, 0xFF, 0xFF);
      break;
    case 4:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0, 0xFF);
      break;
    case 6:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0x80, 0);
      break;
    case 7:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0x80, 0, 0xFF);
      break;
    case 8:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0x80, 0x80, 0x80);
      break;
    case 9:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0x80, 0);
      break;
    case 10:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0xFF, 0xFF);
      break;
    case 11:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0, 0, 0xFF);
      break;
    case 12:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0xFF, 0, 0x80);
      break;
    case 13:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0, 0xFF, 0xFF);
      break;
    case 14:
      O1GfxFill (0, 0, mO1Gop->Mode->Info->HorizontalResolution,
                 mO1Gop->Mode->Info->VerticalResolution, 0, 0x80, 0);
      break;
    default:
      O1GfxResult (FALSE);
      break;
  }
}

STATIC
VOID
O1LogLine (
  IN CONST CHAR8  *Text
  )
{
  EFI_STATUS  Status;
  EFI_FILE_HANDLE  File;
  UINTN       Length;
  UINTN       Size;

  if (!mO1LogReady || (mO1LogRoot == NULL)) {
    return;
  }

  Status = mO1LogRoot->Open (
                         mO1LogRoot,
                         &File,
                         L"\\O1USB.LOG",
                         EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                         0
                         );
  if (EFI_ERROR (Status)) {
    return;
  }

  Length = AsciiStrLen (Text);
  Size   = Length;
  Status = File->SetPosition (File, mO1LogOffset);
  if (!EFI_ERROR (Status)) {
    Status = File->Write (File, &Size, (VOID *)Text);
  }
  File->Flush (File);
  File->Close (File);
  if (!EFI_ERROR (Status) && (Size == Length)) {
    mO1LogOffset += Length;
  }
}

STATIC
VOID
O1LogPrint (
  IN CONST CHAR8  *Format,
  ...
  )
{
  VA_LIST  Marker;
  CHAR8    Buffer[192];
  UINTN    Length;

  VA_START (Marker, Format);
  Length = AsciiVSPrint (Buffer, sizeof (Buffer), Format, Marker);
  VA_END (Marker);
  if (Length >= sizeof (Buffer)) {
    Buffer[sizeof (Buffer) - 1] = '\0';
  }
  O1LogLine (Buffer);
}

STATIC
BOOLEAN
O1LogInit (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles;
  UINTN       HandleCount;
  UINTN       Index;
  EFI_FILE_HANDLE  Root;
  EFI_FILE_HANDLE  Dir;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;

  Handles = NULL;
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiSimpleFileSystemProtocolGuid,
                    (VOID **)&FileSystem
                    );
    if (EFI_ERROR (Status)) {
      continue;
    }
    Status = FileSystem->OpenVolume (FileSystem, &Root);
    if (EFI_ERROR (Status)) {
      continue;
    }
    Status = Root->Open (Root, &Dir, L"\\EFI", EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) {
      Dir->Close (Dir);
      mO1LogRoot = Root;
      break;
    }
    Root->Close (Root);
  }
  gBS->FreePool (Handles);
  if (mO1LogRoot == NULL) {
    return FALSE;
  }

  Status = mO1LogRoot->Open (
                         mO1LogRoot,
                         &Dir,
                         L"\\O1USB.LOG",
                         EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                         0
                         );
  if (!EFI_ERROR (Status)) {
    Dir->Delete (Dir);
  }

  Status = mO1LogRoot->Open (
                         mO1LogRoot,
                         &Dir,
                         L"\\O1USB.LOG",
                         EFI_FILE_MODE_CREATE | EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                         0
                         );
  if (EFI_ERROR (Status)) {
    mO1LogRoot->Close (mO1LogRoot);
    mO1LogRoot = NULL;
    return FALSE;
  }
  Dir->Close (Dir);
  mO1LogOffset = 0;
  mO1LogReady  = TRUE;
  return TRUE;
}

STATIC
VOID
O1LogStage (
  IN CONST CHAR8  *Text
  )
{
  mO1Stage++;
  O1GfxStage ();
  O1LogPrint ("%a\n", Text);
  gBS->Stall (100000);
}

#define O1_USB_HSS1_BASE       0xE1A83000ULL
#define O1_USB_LPIS_BASE       0xE1508000ULL
#define O1_LPIS_CRG_BASE       0xE0020000ULL
#define O1_USB_SCTRL_BASE      0xE1890000ULL
#define O1_USB_DWC3_BASE       0xE1AC0000ULL
#define O1_USB_COMBO_BASE      0xE1800000ULL
#define O1_USB_TCA_BASE        0xE1840000ULL

#define O1_PERI_CRG_BASE       0xEC001000ULL
#define O1_PERI_IOM_BASE        0xEC130000ULL
#define O1_PERIL_IOC_BASE       0xEC138000ULL
#define O1_CSI_IOC_BASE         0xE6603000ULL
#define O1_HSS2_IOC_BASE        0xCF000000ULL
#define O1_HSS2_IOM_BASE        0xCF001000ULL
#define O1_GPIO5_BASE           0xEC128100ULL
#define O1_GPIO6_BASE           0xEC128180ULL
#define O1_GPIO7_BASE           0xEC128200ULL
#define O1_I2C6_BASE            0xEC106000ULL
#define O1_I2C12_BASE           0xEC10C000ULL

#define O1_HSS1_CLKGT0_W1S     0x0000U
#define O1_HSS1_CLKGT0_RO      0x0008U
#define O1_HSS1_CLKGT2_W1S     0x0010U
#define O1_HSS1_CLKGT2_RO      0x0018U
#define O1_HSS1_RST0_W1S       0x0020U
#define O1_HSS1_RST0_W1C       0x0024U
#define O1_HSS1_RST0_RO        0x0028U
#define O1_HSS1_CLKGT0_USB     0x1C001FC0U
#define O1_HSS1_CLKGT2_USB     0x00000006U
#define O1_HSS1_RST0_APB       0x00003E00U
#define O1_HSS1_RST0_SCTRL_APB 0x00000200U
#define O1_HSS1_RST0_VCC       0x00004000U
#define O1_HSS1_RST0_USB_ALL   0x00007E00U

#define O1_LPIS_USB_REQ        0x04C0U
#define O1_LPIS_USB_IDLE       0x04C4U
#define O1_LPIS_USB_IDLE_MASK  0x00000104U
#define O1_LPIS_USB_IDLEREQ    0x00040000U
#define O1_LPIS_CRG_RST0_W1S   0x0820U
#define O1_LPIS_CRG_RST0_RO    0x0828U
#define O1_LPIS_CRG_RST_MASK   0x00008009U

#define O1_USBS_VERSION        0x0000U
#define O1_USBS_PIPE_PCLK_SEL  0x000CU
#define O1_USBS_DEBUG_STATUS   0x0034U
#define O1_USBS_VBUS_CC_SEL    0x0040U
#define O1_USBS_HOST_MIS_ENABLE 0x0070U
#define O1_USBS_PIPE_PCLK_RO   0x0090U
#define O1_USBS_INTR_MASK      0x00BCU
#define O1_USBS_CTRL_RST_W1S   0x00C0U
#define O1_USBS_CTRL_RST_RO    0x00C8U
#define O1_USBS_PLL_CPBIAS     0x010CU
#define O1_USBS_EUSB_SOFT_EN   0x0138U
#define O1_USBS_TEST_IDDQ      0x0150U
#define O1_USBS_EUSB_RST_W1C   0x0170U
#define O1_USBS_UTMI_CLK_FORCE 0x0184U
#define O1_USBS_STANDBY_CTRL   0x0228U
#define O1_USBS_PHY_TEST_MODE  0x0224U
#define O1_USBS_COMBO_PRESENT  0x023CU
#define O1_USBS_COMBO_APB0     0x0250U
#define O1_USBS_COMBO_RST_W1S  0x0290U
#define O1_USBS_COMBO_RST_W1C  0x0294U
#define O1_USBS_COMBO_PWR_EN   0x02A0U
#define O1_USBS_COMBO_STABLE   0x02A4U
#define O1_USBS_COMBO_SRAM     0x02A8U
#define O1_USBS_COMBO_SRAM_OK  0x02ACU
#define O1_USBS_COMBOPHY_BYPASS 0x02BCU
#define O1_USBS_STAR_FIX_DISABLE 0x004CU

#define O1_USBS_INTR_ACPU      0x00000001U
#define O1_USBS_INTR_ADSP      0x00000004U
#define O1_USBS_PIPE_PCLK_EN   0x00000001U
#define O1_USBS_XHC_BME        0x00000002U
#define O1_USBS_COMBO_PWR_MASK 0x00000007U
#define O1_USBS_COMBO_STB_MASK 0x00000003U
#define O1_USBS_COMBO_APB_MASK 0x00000003U
#define O1_USBS_COMBO_BOOT_CLR 0x0000001EU
#define O1_USBS_BYPASS_U2ONLY  0x00000003U
#define O1_USBS_STAR_DECOUPLE_U3 0x00000008U
#define O1_GPIO_DDR            0x04U
#define O1_GPIO_DR0            0x08U
#define O1_GPIO_DR1            0x0CU
#define O1_GPIO_154_BIT        9U
#define O1_GPIO_210_BIT        27U
#define O1_GPIO_212_BIT        29U
#define O1_GPIO_229_BIT        14U

#define O1_IOC_CFG_154         0x0058U
#define O1_IOC_MUX_154         0x0058U
#define O1_IOC_CFG_156         0x0060U
#define O1_IOC_MUX_156         0x0060U
#define O1_IOC_CFG_157         0x0064U
#define O1_IOC_MUX_157         0x0064U
#define O1_IOC_CFG_210         0x0080U
#define O1_IOC_MUX_210         0x019CU
#define O1_IOC_CFG_212         0x0088U
#define O1_IOC_MUX_212         0x01A4U
#define O1_IOC_CFG_229         0x0818U
#define O1_IOC_MUX_229         0x0818U

#define O1_PERI_CRG_CLKGT1_W1S 0x0010U
#define O1_PERI_CRG_CLKGT1_RO  0x0018U
#define O1_PERI_CRG_CLKGT2_W1S 0x0020U
#define O1_PERI_CRG_CLKGT2_RO  0x0028U
#define O1_PERI_CRG_RST1_W1S   0x0110U
#define O1_PERI_CRG_RST1_RO    0x0118U
#define O1_PERI_CRG_RST2_W1S   0x0120U
#define O1_PERI_CRG_RST2_RO    0x0128U
#define O1_PERI_CRG_I2C6       0x00000040U
#define O1_PERI_CRG_I2C12      0x00001000U

/* SC660X Type-C TCPC on I2C6 (0x62): forces Host Rp for C-C cables & restores DRP for Android */
#define O1_SC660X_TCPC_ADDR     0x62U
#define O1_SC660X_VID           0x311CU
#define O1_SC660X_PID           0x6600U
#define O1_TCPC_VID_L           0x00U
#define O1_TCPC_ROLE_CTRL       0x1AU
#define O1_TCPC_COMMAND         0x23U
#define O1_TCPC_CMD_DIS_SNK_VB  0x44U
#define O1_TCPC_CMD_DIS_SRC_VB  0x66U
#define O1_TCPC_CMD_SRC_VB_DEF  0x77U
#define O1_TCPC_CMD_LOOK4CONN   0x99U

#define O1_I2C_CON             0x00U
#define O1_I2C_TAR             0x04U
#define O1_I2C_DATA_CMD        0x10U
#define O1_I2C_FS_HCNT         0x1CU
#define O1_I2C_FS_LCNT         0x20U
#define O1_I2C_INTR_MASK       0x30U
#define O1_I2C_RAW_INTR        0x34U
#define O1_I2C_CLR_INTR        0x40U
#define O1_I2C_CLR_ABRT        0x54U
#define O1_I2C_ENABLE          0x6CU
#define O1_I2C_STATUS          0x70U
#define O1_I2C_RXFLR           0x78U
#define O1_I2C_ENABLE_STAT     0x9CU

#define O1_USBS_CTRL_RST_W1C   0x00C4U

#define O1_TCA_INTR_EN         0x04U
#define O1_TCA_INTR_STS        0x08U
#define O1_TCA_TCPC            0x14U
#define O1_TCA_CFG1            0x24U
#define O1_TCA_PSTATE0         0x50U
#define O1_TCA_PSTATE1         0x54U
#define O1_TCA_DBG0            0x28U
#define O1_TCA_DBG2            0x30U
#define O1_TCA_GEN_STATUS      O1_TCA_DBG0
#define O1_TCA_CTRL_SYNC_MODE0 O1_TCA_DBG2
#define O1_TCA_EVT_ACK         0x00000001U
#define O1_TCA_EVT_TIMEOUT     0x00000002U
#define O1_TCA_PHYSTATUS       0x01000100U

#define O1_DWC3_GCTL           0xC110U
#define O1_DWC3_GSTS           0xC118U
#define O1_DWC3_GUCTL1         0xC11CU
#define O1_DWC3_GSNPSID        0xC120U
#define O1_DWC3_GUCTL          0xC12CU
#define O1_DWC3_GBMUCTL        0xC164U
#define O1_DWC3_DCTL           0xC704U
#define O1_DWC3_DSTS           0xC70CU
#define O1_DWC3_GUSB2PHYCFG0   0xC200U
#define O1_DWC3_GUSB3PIPECTL0  0xC2C0U

#define O1_DWC3_GCTL_DSBLCLKGTNG  0x00000001U
#define O1_DWC3_GCTL_CORESOFTRST  0x00000800U
#define O1_DWC3_GCTL_PRTCAP_MASK  0x00003000U
#define O1_DWC3_GCTL_PRTCAP_HOST  0x00001000U
#define O1_DWC3_GSTS_CURMOD_MASK  0x00000003U
#define O1_DWC3_GSTS_CURMOD_HOST  0x00000001U
#define O1_DWC3_GBMUCTL_ACTIVE_ID 0x00000002U
#define O1_DWC3_GUCTL1_LPM_DIS    0x00006000U
#define O1_DWC3_GUCTL_REFCLK_MASK 0xFFC00000U
#define O1_DWC3_GUCTL_REFCLK_34   0x0D000000U
#define O1_DWC3_U2_SUSPHY         0x00000040U
#define O1_DWC3_U2_ENBLSLPM       0x00000100U
#define O1_DWC3_U2_ULPI_UTMI      0x00000010U
#define O1_DWC3_U2_PHYIF_MASK     0x00000008U
#define O1_DWC3_U2_USBTRDTIM_MASK 0x00003C00U
#define O1_DWC3_U2_USBTRDTIM_8BIT 0x00002400U
#define O1_DWC3_U2_PHYSOFTRST     0x80000000U
#define O1_DWC3_U3_UX_EXIT_PX     0x08000000U
#define O1_DWC3_U3_SUSPHY         0x00020000U
#define O1_DWC3_U3_PHYSOFTRST     0x80000000U
#define O1_DWC3_DCTL_RUN_STOP     0x80000000U
#define O1_DWC3_DCTL_CSFTRST      0x40000000U
#define O1_DWC3_DSTS_DEVCTRLHLT   0x00400000U

STATIC
UINT32
O1MmioRead32 (
  IN UINT64  Base,
  IN UINT32  Offset
  )
{
  return MmioRead32 ((UINTN)(Base + Offset));
}

STATIC
VOID
O1MmioWrite32 (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  MmioWrite32 ((UINTN)(Base + Offset), Value);
}

STATIC
VOID
O1IocUpdate32 (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Mask,
  IN UINT32  Value
  )
{
  UINT32  Reg;

  Reg  = O1MmioRead32 (Base, Offset);
  Reg &= ~Mask;
  Reg |= Value & Mask;
  O1MmioWrite32 (Base, Offset, Reg);
}

STATIC
VOID
O1IocSetMux (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Function
  )
{
  O1IocUpdate32 (Base, Offset, 7U, Function);
}

STATIC
VOID
O1IocSetPadCfg (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  O1IocUpdate32 (Base, Offset, 0xFFU, Value);
}

STATIC
VOID
O1GpioSetOutput (
  IN UINT64   Base,
  IN UINT32   Pin,
  IN BOOLEAN  High
  )
{
  UINT32  Reg;
  UINT32  Bit;

  Reg = O1MmioRead32 (Base, O1_GPIO_DDR);
  O1MmioWrite32 (Base, O1_GPIO_DDR, Reg | (1U << Pin));

  if (Pin < 16) {
    O1MmioWrite32 (
      Base,
      O1_GPIO_DR0,
      (1U << (Pin + 16)) | (High ? (1U << Pin) : 0U)
      );
  } else {
    Bit = Pin - 16;
    O1MmioWrite32 (
      Base,
      O1_GPIO_DR1,
      (1U << (Bit + 16)) | (High ? (1U << Bit) : 0U)
      );
  }
}

STATIC
BOOLEAN
O1I2c12EnsureClock (
  VOID
  )
{
  UINT32  Reg;

  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT1_RO) &
       O1_PERI_CRG_I2C12) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT1_W1S,
                   O1_PERI_CRG_I2C12);
  }
  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT2_RO) &
       O1_PERI_CRG_I2C12) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT2_W1S,
                   O1_PERI_CRG_I2C12);
  }
  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST1_RO) &
       O1_PERI_CRG_I2C12) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST1_W1S,
                   O1_PERI_CRG_I2C12);
  }
  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST2_RO) &
       O1_PERI_CRG_I2C12) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST2_W1S,
                   O1_PERI_CRG_I2C12);
  }

  MicroSecondDelay (200);
  Reg = O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT1_RO) &
        O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT2_RO) &
        O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST1_RO) &
        O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST2_RO);
  return (Reg & O1_PERI_CRG_I2C12) != 0;
}

STATIC
VOID
O1I2c12ConfigurePins (
  VOID
  )
{
  O1IocSetPadCfg (O1_PERIL_IOC_BASE, O1_IOC_CFG_156, 0x20U);
  O1IocSetMux (O1_PERI_IOM_BASE, O1_IOC_MUX_156, 1U);
  O1IocSetPadCfg (O1_PERIL_IOC_BASE, O1_IOC_CFG_157, 0x20U);
  O1IocSetMux (O1_PERI_IOM_BASE, O1_IOC_MUX_157, 1U);
}

STATIC
BOOLEAN
O1I2cSetEnable (
  IN BOOLEAN  Enable
  )
{
  UINTN  Poll;

  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_ENABLE, Enable ? 1U : 0U);
  for (Poll = 0; Poll < 200; Poll++) {
    if ((O1MmioRead32 (O1_I2C12_BASE, O1_I2C_ENABLE_STAT) & 1U) ==
        (Enable ? 1U : 0U)) {
      return TRUE;
    }
    MicroSecondDelay (10);
  }
  return FALSE;
}

STATIC
BOOLEAN
O1I2cWaitIdle (
  VOID
  )
{
  UINTN  Poll;

  for (Poll = 0; Poll < 2000; Poll++) {
    if ((O1MmioRead32 (O1_I2C12_BASE, O1_I2C_STATUS) & 0x21U) == 0) {
      return TRUE;
    }
    MicroSecondDelay (10);
  }
  return FALSE;
}

STATIC
BOOLEAN
O1Ptn3222Write (
  IN UINT8  Register,
  IN UINT8  Value
  )
{
  BOOLEAN  Aborted;
  UINTN    Poll;

  if (!O1I2cWaitIdle () || !O1I2cSetEnable (FALSE)) {
    return FALSE;
  }
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_INTR_MASK, 0);
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_CON, 0x65U);
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_FS_HCNT, 0x58U);
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_FS_LCNT, 0xA4U);
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_TAR, 0x4FU);
  (VOID)O1MmioRead32 (O1_I2C12_BASE, O1_I2C_CLR_INTR);
  if (!O1I2cSetEnable (TRUE)) {
    return FALSE;
  }
  for (Poll = 0; Poll < 64; Poll++) {
    if (O1MmioRead32 (O1_I2C12_BASE, O1_I2C_RXFLR) == 0) {
      break;
    }
    (VOID)O1MmioRead32 (O1_I2C12_BASE, O1_I2C_DATA_CMD);
  }
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_DATA_CMD, Register);
  O1MmioWrite32 (O1_I2C12_BASE, O1_I2C_DATA_CMD, (UINT32)Value | 0x200U);
  Aborted = FALSE;
  for (Poll = 0; Poll < 2000; Poll++) {
    if ((O1MmioRead32 (O1_I2C12_BASE, O1_I2C_RAW_INTR) & (1U << 6)) != 0) {
      (VOID)O1MmioRead32 (O1_I2C12_BASE, O1_I2C_CLR_ABRT);
      Aborted = TRUE;
      break;
    }
    if (((O1MmioRead32 (O1_I2C12_BASE, O1_I2C_RAW_INTR) & (1U << 9)) != 0) &&
        ((O1MmioRead32 (O1_I2C12_BASE, O1_I2C_STATUS) & (1U << 2)) != 0) &&
        ((O1MmioRead32 (O1_I2C12_BASE, O1_I2C_STATUS) & (1U << 5)) == 0)) {
      break;
    }
    MicroSecondDelay (10);
  }
  (VOID)O1MmioRead32 (O1_I2C12_BASE, O1_I2C_CLR_INTR);
  (VOID)O1I2cSetEnable (FALSE);
  return !Aborted && (Poll < 2000);
}

STATIC
BOOLEAN
O1Ptn3222Init (
  VOID
  )
{
  BOOLEAN  I2cReady;

  O1IocSetPadCfg (O1_PERIL_IOC_BASE, O1_IOC_CFG_154, 0x20U);
  O1IocSetMux (O1_PERI_IOM_BASE, O1_IOC_MUX_154, 0U);

  O1GpioSetOutput (O1_GPIO5_BASE, O1_GPIO_154_BIT, FALSE);
  MicroSecondDelay (2000);
  O1GpioSetOutput (O1_GPIO5_BASE, O1_GPIO_154_BIT, TRUE);
  MicroSecondDelay (2000);

  O1I2c12ConfigurePins ();
  I2cReady = O1I2c12EnsureClock ();
  O1LogPrint ("[O1USB] I2C12/Ptn clk=%u\n", I2cReady);
  if (!I2cReady) {
    O1LogPrint ("[O1USB] I2C12 clock/reset not ready\n");
    return FALSE;
  }

  if (!O1Ptn3222Write (0x05U, 0x11U) ||
      !O1Ptn3222Write (0x06U, 0x43U) ||
      !O1Ptn3222Write (0x07U, 0x22U) ||
      !O1Ptn3222Write (0x08U, 0x66U) ||
      !O1Ptn3222Write (0x0AU, 0x03U)) {
    O1LogPrint ("[O1USB] PTN3222 I2C write failed\n");
    return FALSE;
  }

  return TRUE;
}

STATIC
BOOLEAN
O1I2c6EnsureClock (
  VOID
  )
{
  UINT32  Reg;

  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT1_RO) &
       O1_PERI_CRG_I2C6) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT1_W1S, O1_PERI_CRG_I2C6);
  }
  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT2_RO) &
       O1_PERI_CRG_I2C6) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT2_W1S, O1_PERI_CRG_I2C6);
  }
  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST1_RO) &
       O1_PERI_CRG_I2C6) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST1_W1S, O1_PERI_CRG_I2C6);
  }
  if ((O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST2_RO) &
       O1_PERI_CRG_I2C6) == 0) {
    O1MmioWrite32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST2_W1S, O1_PERI_CRG_I2C6);
  }

  MicroSecondDelay (100);
  Reg = O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT1_RO) &
        O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_CLKGT2_RO) &
        O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST1_RO) &
        O1MmioRead32 (O1_PERI_CRG_BASE, O1_PERI_CRG_RST2_RO);
  return (Reg & O1_PERI_CRG_I2C6) != 0;
}

STATIC
BOOLEAN
O1I2c6SetEnable (
  IN BOOLEAN  Enable
  )
{
  UINTN  Poll;

  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_ENABLE, Enable ? 1U : 0U);
  for (Poll = 0; Poll < 200; Poll++) {
    if ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_ENABLE_STAT) & 1U) ==
        (Enable ? 1U : 0U)) {
      return TRUE;
    }
    MicroSecondDelay (10);
  }
  return FALSE;
}

STATIC
BOOLEAN
O1I2c6Prepare (
  IN UINT8  Addr7
  )
{
  UINTN  Poll;

  for (Poll = 0; Poll < 500; Poll++) {
    if ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_STATUS) & 0x21U) == 0) {
      break;
    }
    MicroSecondDelay (10);
  }
  if ((Poll >= 500) || !O1I2c6SetEnable (FALSE)) {
    return FALSE;
  }
  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_INTR_MASK, 0);
  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_CON, 0x65U);
  if (O1MmioRead32 (O1_I2C6_BASE, O1_I2C_FS_HCNT) == 0U) {
    O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_FS_HCNT, 90U);
    O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_FS_LCNT, 160U);
  }
  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_TAR, Addr7);
  (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_CLR_INTR);
  if (!O1I2c6SetEnable (TRUE)) {
    return FALSE;
  }
  for (Poll = 0; Poll < 64; Poll++) {
    if (O1MmioRead32 (O1_I2C6_BASE, O1_I2C_RXFLR) == 0) {
      break;
    }
    (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_DATA_CMD);
  }
  return TRUE;
}

STATIC
BOOLEAN
O1I2c6WriteReg8 (
  IN UINT8  Addr7,
  IN UINT8  Register,
  IN UINT8  Value
  )
{
  BOOLEAN  Aborted;
  UINTN    Poll;

  if (!O1I2c6EnsureClock () || !O1I2c6Prepare (Addr7)) {
    return FALSE;
  }
  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_DATA_CMD, Register);
  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_DATA_CMD, (UINT32)Value | 0x200U);
  Aborted = FALSE;
  for (Poll = 0; Poll < 2000; Poll++) {
    if ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_RAW_INTR) & (1U << 6)) != 0) {
      (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_CLR_ABRT);
      Aborted = TRUE;
      break;
    }
    if (((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_STATUS) & (1U << 2)) != 0) &&
        ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_STATUS) & 1U) == 0)) {
      break;
    }
    MicroSecondDelay (10);
  }
  (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_CLR_INTR);
  (VOID)O1I2c6SetEnable (FALSE);
  return !Aborted && (Poll < 2000);
}

STATIC
BOOLEAN
O1I2c6ReadRegBytes (
  IN  UINT8  Addr7,
  IN  UINT8  Register,
  OUT UINT8  *OutBuf,
  IN  UINTN  Len
  )
{
  UINTN    TxIssued;
  UINTN    RxReceived;
  UINTN    Poll;
  BOOLEAN  Aborted;
  BOOLEAN  Ok;

  if ((OutBuf == NULL) || (Len == 0) || (Len > 8) ||
      !O1I2c6EnsureClock () || !O1I2c6Prepare (Addr7)) {
    return FALSE;
  }

  O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_DATA_CMD, Register);
  TxIssued   = 0;
  RxReceived = 0;
  Aborted    = FALSE;
  for (Poll = 0; (RxReceived < Len) && (Poll < 2000); Poll++) {
    if ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_RAW_INTR) & (1U << 6)) != 0) {
      (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_CLR_ABRT);
      Aborted = TRUE;
      break;
    }
    while (TxIssued < Len) {
      UINT32  Cmd = 0x100U;
      if (TxIssued == 0) {
        Cmd |= 0x400U;
      }
      if (TxIssued + 1U == Len) {
        Cmd |= 0x200U;
      }
      O1MmioWrite32 (O1_I2C6_BASE, O1_I2C_DATA_CMD, Cmd);
      TxIssued++;
    }
    while ((RxReceived < Len) &&
           ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_STATUS) & (1U << 3)) != 0)) {
      OutBuf[RxReceived++] = (UINT8)(O1MmioRead32 (O1_I2C6_BASE, O1_I2C_DATA_CMD) & 0xFFU);
    }
    if (RxReceived < Len) {
      MicroSecondDelay (10);
    }
  }

  Ok = FALSE;
  if (!Aborted && (RxReceived == Len)) {
    for (Poll = 0; Poll < 1000; Poll++) {
      if ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_RAW_INTR) & (1U << 6)) != 0) {
        (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_CLR_ABRT);
        break;
      }
      if (((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_RAW_INTR) & (1U << 9)) != 0) &&
          ((O1MmioRead32 (O1_I2C6_BASE, O1_I2C_STATUS) & (1U << 5)) == 0)) {
        Ok = TRUE;
        break;
      }
      MicroSecondDelay (10);
    }
  }

  (VOID)O1MmioRead32 (O1_I2C6_BASE, O1_I2C_CLR_INTR);
  (VOID)O1I2c6SetEnable (FALSE);
  return Ok;
}

STATIC
VOID
O1UsbTypecForceSource (
  VOID
  )
{
  UINT8   IdBuf[4];
  UINT16  Vid;
  UINT16  Pid;
  UINT8   SavedRole;
  UINT32  OtgEnBit;

  mO1TcpcPresent   = FALSE;
  mO1TcpcSavedRole = 0x4AU;

  if (!O1I2c6ReadRegBytes (O1_SC660X_TCPC_ADDR, O1_TCPC_VID_L, IdBuf, 4U)) {
    O1LogPrint ("[O1USB] SC660X TCPC read ID failed\n");
    return;
  }
  Vid = (UINT16)((UINT16)IdBuf[0] | ((UINT16)IdBuf[1] << 8));
  Pid = (UINT16)((UINT16)IdBuf[2] | ((UINT16)IdBuf[3] << 8));
  if ((Vid != O1_SC660X_VID) || (Pid != O1_SC660X_PID)) {
    O1LogPrint ("[O1USB] SC660X unexpected ID %04x:%04x\n", Vid, Pid);
    return;
  }

  SavedRole = 0x4AU;
  (VOID)O1I2c6ReadRegBytes (O1_SC660X_TCPC_ADDR, O1_TCPC_ROLE_CTRL, &SavedRole, 1U);
  mO1TcpcSavedRole = SavedRole;
  mO1TcpcPresent   = TRUE;

  /* ErrorRecovery detach pulse: drop OTG GPIOs + CC Open/Open for 250ms so any
   * already-attached C-C DRP peer exits Host+Source mode cleanly before we present Rp. */
  OtgEnBit = FixedPcdGet32 (PcdO1UsbOtgEnGpio7Bit);
  if (OtgEnBit < 32U) {
    O1GpioSetOutput (O1_GPIO7_BASE, OtgEnBit, FALSE);
  }
  O1GpioSetOutput (O1_GPIO6_BASE, O1_GPIO_210_BIT, FALSE);
  (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_COMMAND, O1_TCPC_CMD_DIS_SRC_VB);
  (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_COMMAND, O1_TCPC_CMD_DIS_SNK_VB);
  (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_ROLE_CTRL, 0x0FU);
  MicroSecondDelay (250000);

  /* Present Rp (1.5A) on both CC1 & CC2 (DRP=0, RP=01, CC2=01, CC1=01 -> 0x15) */
  (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_ROLE_CTRL, 0x15U);
  (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_COMMAND, O1_TCPC_CMD_SRC_VB_DEF);
  MicroSecondDelay (50000);
}

STATIC
UINT32
O1Read32 (
  IN UINT64  Base,
  IN UINT32  Offset
  )
{
  return O1MmioRead32 (Base, Offset);
}

STATIC
VOID
O1Write32 (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  O1MmioWrite32 (Base, Offset, Value);
}

STATIC
BOOLEAN
O1PollMask (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Mask,
  IN UINT32  Value,
  IN UINTN   TimeoutUs
  )
{
  UINTN  Elapsed;

  for (Elapsed = 0; Elapsed <= TimeoutUs; Elapsed += 10) {
    if ((O1Read32 (Base, Offset) & Mask) == Value) {
      return TRUE;
    }
    if (Elapsed != TimeoutUs) {
      MicroSecondDelay (10);
    }
  }
  return FALSE;
}

STATIC
BOOLEAN
O1PollAny (
  IN  UINT64  Base,
  IN  UINT32  Offset,
  IN  UINT32  Mask,
  IN  UINTN   TimeoutUs,
  OUT UINT32  *Value
  )
{
  UINTN  Elapsed;

  for (Elapsed = 0; Elapsed <= TimeoutUs; Elapsed += 100) {
    *Value = O1Read32 (Base, Offset);
    if ((*Value & Mask) != 0) {
      return TRUE;
    }
    if (Elapsed != TimeoutUs) {
      MicroSecondDelay (100);
    }
  }
  return FALSE;
}

STATIC
VOID
O1UsbControllerReset (
  IN BOOLEAN  Assert
  )
{
  if (Assert) {
    O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_CTRL_RST_W1C, 1U);
  } else {
    O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_CTRL_RST_W1S, 1U);
  }
}

STATIC
VOID
O1UsbSubSysReset (
  VOID
  )
{
  O1MmioWrite32 (O1_USB_HSS1_BASE, O1_HSS1_RST0_W1C, O1_HSS1_RST0_USB_ALL);
  MicroSecondDelay (100000);
}

STATIC __attribute__((unused))
BOOLEAN
O1UsbStartComboPhy (
  VOID
  )
{
  UINT32  Reg;
  UINT32  PwrEn;
  UINTN   Index;
  UINTN   Poll;

  O1LogStage ("[O1USB] 5 ComboPHY power");
  mO1TcaTcpcPre = O1Read32 (O1_USB_TCA_BASE, O1_TCA_TCPC);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_STANDBY_CTRL);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_STANDBY_CTRL, Reg & ~1U);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS,
             Reg & ~O1_USBS_BYPASS_U2ONLY);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE,
             Reg & ~O1_USBS_STAR_DECOUPLE_U3);

  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_RST_W1S, 1U);
  MicroSecondDelay (100);

  PwrEn = 0;
  for (Poll = 0; Poll < 400; Poll++) {
    PwrEn = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_PWR_EN);
    if ((PwrEn & O1_USBS_COMBO_PWR_MASK) == O1_USBS_COMBO_PWR_MASK) {
      break;
    }
    MicroSecondDelay (50);
  }
  if ((PwrEn & O1_USBS_COMBO_PWR_MASK) != O1_USBS_COMBO_PWR_MASK) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] combo power timeout\n"));
    mO1FailCode = 1;
    return FALSE;
  }

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_STABLE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_STABLE,
             Reg | O1_USBS_COMBO_STB_MASK);
  MicroSecondDelay (100);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_PRESENT);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_PRESENT, Reg | 1);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_APB0);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_APB0,
             (Reg & ~O1_USBS_COMBO_APB_MASK) | 1);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_SRAM);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_SRAM,
             Reg & ~O1_USBS_COMBO_BOOT_CLR);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_RST_W1C, 1U);

  Reg = O1Read32 (O1_USB_TCA_BASE, O1_TCA_CFG1);
  O1Write32 (O1_USB_TCA_BASE, O1_TCA_CFG1, Reg | 0x000FFFFF);

  O1LogStage ("[O1USB] 6 ComboPHY SRAM");
  if (!O1PollMask (O1_USB_SCTRL_BASE, O1_USBS_COMBO_SRAM_OK, 1, 1, 200000)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] combo SRAM init timeout\n"));
    mO1FailCode = 12;
    return FALSE;
  }

  O1LogStage ("[O1USB] 7 ComboPHY firmware");
  for (Index = 0; Index < mXrUsbComboFwSize; Index++) {
    O1Write32 (O1_USB_COMBO_BASE, 0x20000 + (UINT32)(Index * 4),
               mXrUsbComboFw[Index]);
  }
  MemoryFence ();
  MicroSecondDelay (10);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_SRAM);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBO_SRAM, Reg | 1);
  MicroSecondDelay (1000);

  return TRUE;
}

STATIC __attribute__((unused))
BOOLEAN
O1UsbComboToggleUsb (
  VOID
  )
{
  UINT32  Reg;
  UINT32  SyncMode;
  UINTN   Poll;

  O1LogStage ("[O1USB] 8 ComboPHY status");
  for (Poll = 0; Poll < 200; Poll++) {
    Reg = O1Read32 (O1_USB_TCA_BASE, O1_TCA_PSTATE0);
    if ((Reg & O1_TCA_PHYSTATUS) != O1_TCA_PHYSTATUS) {
      break;
    }
    MicroSecondDelay (500);
  }

  O1LogStage ("[O1USB] 9 TCA NC/USB");
  Reg = O1Read32 (O1_USB_TCA_BASE, O1_TCA_INTR_EN);
  O1Write32 (O1_USB_TCA_BASE, O1_TCA_INTR_EN,
             Reg | O1_TCA_EVT_ACK | O1_TCA_EVT_TIMEOUT);

  if (!O1PollAny (O1_USB_TCA_BASE, O1_TCA_INTR_STS,
                  O1_TCA_EVT_ACK | O1_TCA_EVT_TIMEOUT, 500000, &Reg)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] TCA NC event timeout\n"));
  } else {
    if ((Reg & O1_TCA_EVT_TIMEOUT) != 0) {
      O1Write32 (O1_USB_TCA_BASE, O1_TCA_INTR_STS, O1_TCA_EVT_TIMEOUT);
      DEBUG ((DEBUG_ERROR, "[O1Usb] TCA NC timeout event\n"));
    }
    if ((Reg & O1_TCA_EVT_ACK) != 0) {
      O1Write32 (O1_USB_TCA_BASE, O1_TCA_INTR_STS, O1_TCA_EVT_ACK);
    }
  }

  Reg = O1Read32 (O1_USB_TCA_BASE, O1_TCA_CTRL_SYNC_MODE0);
  Reg |= (1U << 18) | (1U << 2);
  O1Write32 (O1_USB_TCA_BASE, O1_TCA_CTRL_SYNC_MODE0, Reg);

  Reg = O1Read32 (O1_USB_TCA_BASE, O1_TCA_TCPC);
  Reg &= ~0x0000001FU;
  Reg |= 0x10U | (mO1TcaTcpcPre & 0x0CU) | 0x01U;
  O1Write32 (O1_USB_TCA_BASE, O1_TCA_TCPC, Reg);

  for (Poll = 0; Poll < 100; Poll++) {
    if ((O1Read32 (O1_USB_TCA_BASE, O1_TCA_GEN_STATUS) & 2U) == 0) {
      break;
    }
    MicroSecondDelay (250);
  }

  SyncMode = O1Read32 (O1_USB_TCA_BASE, O1_TCA_CTRL_SYNC_MODE0);
  O1Write32 (O1_USB_TCA_BASE, O1_TCA_CTRL_SYNC_MODE0,
             (SyncMode & ~0x00040004U) | 0x00000004U);

  if (!O1PollAny (O1_USB_TCA_BASE, O1_TCA_INTR_STS,
                  O1_TCA_EVT_ACK | O1_TCA_EVT_TIMEOUT, 500000, &Reg)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] TCA USB event timeout\n"));
  } else {
    if ((Reg & O1_TCA_EVT_TIMEOUT) != 0) {
      O1Write32 (O1_USB_TCA_BASE, O1_TCA_INTR_STS, O1_TCA_EVT_TIMEOUT);
      DEBUG ((DEBUG_ERROR, "[O1Usb] TCA USB timeout event\n"));
    }
    if ((Reg & O1_TCA_EVT_ACK) != 0) {
      O1Write32 (O1_USB_TCA_BASE, O1_TCA_INTR_STS, O1_TCA_EVT_ACK);
    }
  }

  MicroSecondDelay (10000);
  return TRUE;
}

STATIC
BOOLEAN
O1Hss1ReleaseMask (
  IN UINT32  Mask,
  IN UINTN   TimeoutUs
  )
{
  UINT32  Reg;
  UINTN   Elapsed;

  O1MmioWrite32 (O1_USB_HSS1_BASE, O1_HSS1_RST0_W1S, Mask);
  for (Elapsed = 0; Elapsed <= TimeoutUs; Elapsed += 10) {
    Reg = O1MmioRead32 (O1_USB_HSS1_BASE, O1_HSS1_RST0_RO);
    if ((Reg & Mask) == Mask) {
      return TRUE;
    }
    if (Elapsed != TimeoutUs) {
      MicroSecondDelay (10);
    }
  }

  DEBUG ((DEBUG_ERROR, "[O1Usb] HSS1 reset mask %08x did not settle: %08x\n",
          Mask, Reg));
  return FALSE;
}

STATIC
BOOLEAN
O1Hss1EnableClocks (
  VOID
  )
{
  UINT32  Clk0;
  UINT32  Clk2;

  O1MmioWrite32 (O1_USB_HSS1_BASE, O1_HSS1_CLKGT0_W1S, O1_HSS1_CLKGT0_USB);
  O1MmioWrite32 (O1_USB_HSS1_BASE, O1_HSS1_CLKGT2_W1S, O1_HSS1_CLKGT2_USB);
  MicroSecondDelay (1000);

  Clk0 = O1MmioRead32 (O1_USB_HSS1_BASE, O1_HSS1_CLKGT0_RO);
  Clk2 = O1MmioRead32 (O1_USB_HSS1_BASE, O1_HSS1_CLKGT2_RO);
  if (((Clk0 & O1_HSS1_CLKGT0_USB) != O1_HSS1_CLKGT0_USB) ||
      ((Clk2 & O1_HSS1_CLKGT2_USB) != O1_HSS1_CLKGT2_USB)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] HSS1 clocks incomplete: %08x %08x\n",
            Clk0, Clk2));
    return FALSE;
  }

  return TRUE;
}

STATIC
BOOLEAN
O1LpisExitBusIdle (
  VOID
  )
{
  UINT32  Reg;
  UINTN   Poll;

  Reg = O1MmioRead32 (O1_USB_LPIS_BASE, O1_LPIS_USB_IDLE);
  if ((Reg == 0) || (Reg == MAX_UINT32) ||
      ((Reg & O1_LPIS_USB_IDLE_MASK) == 0)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] LPIS idle already clear: %08x\n", Reg));
    return TRUE;
  }

  O1MmioWrite32 (O1_USB_LPIS_BASE, O1_LPIS_USB_REQ, O1_LPIS_USB_IDLEREQ);
  for (Poll = 0; Poll < 1000; Poll++) {
    Reg = O1MmioRead32 (O1_USB_LPIS_BASE, O1_LPIS_USB_IDLE);
    if ((Reg & O1_LPIS_USB_IDLE_MASK) == 0) {
      return TRUE;
    }
    MicroSecondDelay (10);
  }

  DEBUG ((DEBUG_ERROR, "[O1Usb] LPIS USB idle exit timeout: %08x\n", Reg));
  return FALSE;
}

STATIC
BOOLEAN
O1Usb2OnlySetup (
  VOID
  )
{
  UINT32  Reg;

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS,
             Reg | O1_USBS_BYPASS_U2ONLY);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE,
             Reg | O1_USBS_STAR_DECOUPLE_U3);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS);
  if ((Reg & O1_USBS_BYPASS_U2ONLY) != O1_USBS_BYPASS_U2ONLY) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] USB2-only bypass did not stick: %08x\n", Reg));
    return FALSE;
  }
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE);
  if ((Reg & O1_USBS_STAR_DECOUPLE_U3) == 0) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] USB3 decouple did not stick: %08x\n", Reg));
    return FALSE;
  }

  return TRUE;
}

STATIC
VOID
O1UsbHsPhyInit (
  VOID
  )
{
  UINT32  Reg;

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_TEST_IDDQ);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_TEST_IDDQ, Reg & ~1U);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_PHY_TEST_MODE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_PHY_TEST_MODE, Reg & ~2U);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_PLL_CPBIAS);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_PLL_CPBIAS, Reg & ~0x7FU);

  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_EUSB_RST_W1C, 1U);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_EUSB_SOFT_EN);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_EUSB_SOFT_EN, Reg | 1U);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_UTMI_CLK_FORCE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_UTMI_CLK_FORCE, Reg | 1U);

  MicroSecondDelay (100);
}

STATIC
VOID
O1UsbSetOtgPower (
  VOID
  )
{
  UINT32  OtgEnBit;

  O1IocSetPadCfg (O1_CSI_IOC_BASE, O1_IOC_CFG_210, 0x20U);
  O1IocSetMux (O1_PERI_IOM_BASE, O1_IOC_MUX_210, 0U);
  O1GpioSetOutput (O1_GPIO6_BASE, O1_GPIO_210_BIT, TRUE);

  O1IocSetPadCfg (O1_CSI_IOC_BASE, O1_IOC_CFG_212, 0x20U);
  O1IocSetMux (O1_PERI_IOM_BASE, O1_IOC_MUX_212, 0U);
  O1GpioSetOutput (O1_GPIO6_BASE, O1_GPIO_212_BIT, FALSE);

  OtgEnBit = FixedPcdGet32 (PcdO1UsbOtgEnGpio7Bit);
  O1LogPrint ("[O1USB] OTG GPIO7 bit=%u\n", OtgEnBit);
  if (OtgEnBit < 32U) {
    O1GpioSetOutput (O1_GPIO7_BASE, OtgEnBit, TRUE);
  }
  MicroSecondDelay (10000);
}

STATIC
BOOLEAN
O1Dwc3HostSetup (
  VOID
  )
{
  UINT32  Reg;
  UINT32  U2;
  UINT32  U3;

  U2 = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB2PHYCFG0);
  U2 &= ~(O1_DWC3_U2_SUSPHY |
          O1_DWC3_U2_ENBLSLPM |
          O1_DWC3_U2_ULPI_UTMI |
          O1_DWC3_U2_PHYIF_MASK |
          O1_DWC3_U2_USBTRDTIM_MASK);
  U2 |= O1_DWC3_U2_USBTRDTIM_8BIT;
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB2PHYCFG0, U2);

  U3 = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB3PIPECTL0);
  U3 &= ~(O1_DWC3_U3_SUSPHY | O1_DWC3_U3_UX_EXIT_PX);
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB3PIPECTL0, U3);

  Reg  = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GCTL);
  Reg |= O1_DWC3_GCTL_DSBLCLKGTNG | O1_DWC3_GCTL_CORESOFTRST;
  Reg &= ~O1_DWC3_GCTL_PRTCAP_MASK;
  Reg |= O1_DWC3_GCTL_PRTCAP_HOST;
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GCTL, Reg);

  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB2PHYCFG0,
             U2 | O1_DWC3_U2_PHYSOFTRST);
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB3PIPECTL0,
             U3 | O1_DWC3_U3_PHYSOFTRST);
  MicroSecondDelay (2000);

  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB2PHYCFG0,
             U2 & ~O1_DWC3_U2_PHYSOFTRST);
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB3PIPECTL0,
             U3 & ~O1_DWC3_U3_PHYSOFTRST);
  MicroSecondDelay (2000);

  Reg = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GBMUCTL);
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GBMUCTL,
             Reg & ~O1_DWC3_GBMUCTL_ACTIVE_ID);

  Reg = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GUCTL1);
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUCTL1,
             Reg | O1_DWC3_GUCTL1_LPM_DIS);

  Reg = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GUCTL);
  Reg &= ~O1_DWC3_GUCTL_REFCLK_MASK;
  Reg |= O1_DWC3_GUCTL_REFCLK_34;
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GUCTL, Reg);

  Reg = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GCTL);
  Reg |= O1_DWC3_GCTL_DSBLCLKGTNG;
  Reg &= ~O1_DWC3_GCTL_CORESOFTRST;
  Reg &= ~O1_DWC3_GCTL_PRTCAP_MASK;
  Reg |= O1_DWC3_GCTL_PRTCAP_HOST;
  O1Write32 (O1_USB_DWC3_BASE, O1_DWC3_GCTL, Reg);
  MicroSecondDelay (5000);

  return TRUE;
}

STATIC
BOOLEAN
O1UsbHostInitInner (
  VOID
  )
{
  UINT32   Reg;
  UINT32   Gctl;
  UINT32   Gsts;
  UINT32   RawId;
  BOOLEAN  PtnReady;

  O1LogStage ("[O1USB] v54g START");
  DEBUG ((DEBUG_ERROR, "[O1Usb] v54g host bring-up begin\n"));

  O1LogStage ("[O1USB] 1 HSS1 reset");
  O1UsbSubSysReset ();

  O1LogStage ("[O1USB] 2 clocks");
  if (!O1Hss1EnableClocks ()) {
    mO1FailCode = 3;
    return FALSE;
  }

  O1LogStage ("[O1USB] 3 APB");
  if (!O1Hss1ReleaseMask (O1_HSS1_RST0_APB, 2000)) {
    mO1FailCode = 4;
    return FALSE;
  }

  O1LogStage ("[O1USB] 3a LPIS");
  if (!O1LpisExitBusIdle ()) {
    mO1FailCode = 13;
    return FALSE;
  }

  O1LogStage ("[O1USB] 3b VCC");
  if (!O1Hss1ReleaseMask (O1_HSS1_RST0_VCC, 1000)) {
    mO1FailCode = 14;
    return FALSE;
  }
  MicroSecondDelay (5000);

  O1LogStage ("[O1USB] 3c SCTRL precheck");
  if ((O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_VERSION) == 0) ||
      (O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_VERSION) == MAX_UINT32)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] USB SCTRL is not responding\n"));
    mO1FailCode = 1;
    return FALSE;
  }

  O1LogStage ("[O1USB] 3d ctrl reset");
  O1UsbControllerReset (TRUE);

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_HOST_MIS_ENABLE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_HOST_MIS_ENABLE,
             Reg | O1_USBS_XHC_BME);

  O1LogStage ("[O1USB] 4 SCTRL");

  O1LogStage ("[O1USB] 5 PTN3222");
  PtnReady = O1Ptn3222Init ();
  O1LogPrint ("[O1USB] PTN ready=%u\n", PtnReady);
  if (!PtnReady) {
    mO1FailCode = 6;
    return FALSE;
  }

  O1LogStage ("[O1USB] 6 HS PHY");
  O1UsbHsPhyInit ();

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_PIPE_PCLK_SEL);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_PIPE_PCLK_SEL,
             Reg | O1_USBS_PIPE_PCLK_EN);

  if (!O1Usb2OnlySetup ()) {
    mO1FailCode = 12;
    return FALSE;
  }

  O1LogStage ("[O1USB] 7 OTG 5V + TypeC Rp");
  O1UsbTypecForceSource ();
  O1UsbSetOtgPower ();
  if (mO1TcpcPresent) {
    MicroSecondDelay (300000);
  }

  O1LogStage ("[O1USB] 8 VBUS/ctrl reset");
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_VBUS_CC_SEL);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_VBUS_CC_SEL, (Reg & ~1U) | 2U);
  MicroSecondDelay (5000);

  O1UsbControllerReset (FALSE);
  if (!O1PollMask (O1_USB_SCTRL_BASE, O1_USBS_CTRL_RST_RO, 1U, 1U, 50000)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] controller reset did not release\n"));
    mO1FailCode = 12;
    return FALSE;
  }

  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_INTR_MASK);
  Reg &= ~O1_USBS_INTR_ACPU;
  Reg |= O1_USBS_INTR_ADSP;
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_INTR_MASK, Reg);

  O1LogPrint (
    "[O1USB] PIPE=%02x/%08x SCTRLDBG=%08x\n",
    O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_PIPE_PCLK_SEL),
    O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_PIPE_PCLK_RO),
    O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_DEBUG_STATUS)
    );

  O1LogStage ("[O1USB] 9 DWC3 ID");
  RawId = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GSNPSID);
  O1LogPrint ("[O1USB] GSNPSID=%08x\n", RawId);
  if ((RawId == 0) || (RawId == MAX_UINT32)) {
    DEBUG ((DEBUG_ERROR, "[O1Usb] DWC3 is not responding\n"));
    mO1FailCode = 2;
    return FALSE;
  }

  O1LogStage ("[O1USB] 10 DWC3 host");
  if (!O1Dwc3HostSetup ()) {
    return FALSE;
  }

  Gctl = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GCTL);
  Gsts = O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GSTS);
  O1LogPrint (
    "[O1USB] GCTL=%08x GSTS=%08x U2=%08x U3=%08x\n",
    Gctl,
    Gsts,
    O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB2PHYCFG0),
    O1Read32 (O1_USB_DWC3_BASE, O1_DWC3_GUSB3PIPECTL0)
    );
  if ((gST != NULL) && (gST->ConOut != NULL)) {
    Print (L"[O1USB] GCTL=%08x GSTS=%08x\r\n", Gctl, Gsts);
  }
  DEBUG ((DEBUG_ERROR, "[O1Usb] post GCTL=%08x GSTS=%08x\n", Gctl, Gsts));

  if ((Gctl & O1_DWC3_GCTL_PRTCAP_MASK) != O1_DWC3_GCTL_PRTCAP_HOST) {
    if ((Gctl & O1_DWC3_GCTL_CORESOFTRST) != 0) {
      mO1FailCode = 8;
    } else {
      switch ((Gctl & O1_DWC3_GCTL_PRTCAP_MASK) >> 12) {
        case 2:
          mO1FailCode = 9;
          break;
        case 3:
          mO1FailCode = 11;
          break;
        default:
          mO1FailCode = 10;
          break;
      }
    }
    DEBUG ((DEBUG_ERROR, "[O1Usb] GCTL host direction did not stick\n"));
    return FALSE;
  }
  if ((Gsts & O1_DWC3_GSTS_CURMOD_MASK) != O1_DWC3_GSTS_CURMOD_HOST) {
    mO1FailCode = 5;
    DEBUG ((DEBUG_ERROR, "[O1Usb] DWC3 did not enter host mode\n"));
    O1LogStage ("[O1USB] FAIL not host");
    return FALSE;
  }

  mO1XhciReady = TRUE;
  DEBUG ((DEBUG_ERROR, "[O1Usb] xHCI host ready, PTN=%u\n", PtnReady));
  return TRUE;
}

STATIC
BOOLEAN
O1UsbHostInit (
  VOID
  )
{
  BOOLEAN  Ready;

  mO1FailCode = 0;
  Ready = O1UsbHostInitInner ();
  if (Ready) {
    O1LogStage ("[O1USB] HOST READY");
  } else {
    O1GfxResultCode (mO1FailCode);
    O1LogStage ("[O1USB] FAIL - see last stage");
    gBS->Stall (3000000);
  }
  return Ready;
}

STATIC
VOID
O1ClearPanAndSpan (
  VOID
  )
{
  UINT64 Sctlr;

  if ((ArmReadCurrentEL () >> 2) != 1) {
    return;
  }

  __asm__ volatile ("mrs %0, sctlr_el1" : "=r" (Sctlr));
  Sctlr |= (1ULL << 23);
  Sctlr &= ~(1ULL << 57);
  __asm__ volatile (
    "msr sctlr_el1, %0\n\t"
    "isb\n\t"
    ".inst 0xd500409f\n\t"
    "isb"
    :
    : "r" (Sctlr)
    : "memory"
    );
}

STATIC EFI_EXIT_BOOT_SERVICES  mO1OrigExitBootServices = NULL;
STATIC BOOLEAN                 mO1PgPatched            = FALSE;
STATIC UINT8                   mO1MemMapBuf[65536];

#define O1_EBS_XOR_KEY          0x5A5A5A5AU
#define O1_EBS_RULE_COUNT       15U
#define O1_EBS_25H2_MASK        0x01FFU
#define O1_EBS_26300_MASK       ((1U << 0) | (1U << 5) | (0x3FU << 9))
#define O1_EBS_IS_COMPLETE(m)   ((((m) & O1_EBS_25H2_MASK) == O1_EBS_25H2_MASK) || \
                                 (((m) & O1_EBS_26300_MASK) == O1_EBS_26300_MASK))

typedef struct {
  UINT32  BitMask;
  UINT32  Len;
  UINT32  SigXor[15];
  UINT32  ReplXor[15];
} O1_EBS_PATCH_RULE;

STATIC CONST O1_EBS_PATCH_RULE  mO1EbsRules[O1_EBS_RULE_COUNT] = {
  /* [0] RVA 0xB76078: PatchGuard root init bypass (cbnz w9, +8 -> b +0x18) */
  {
    (1U << 0), 15,
    {
      0x2A08012AU ^ O1_EBS_XOR_KEY, 0x7100015FU ^ O1_EBS_XOR_KEY, 0x52800228U ^ O1_EBS_XOR_KEY,
      0x5A9F0108U ^ O1_EBS_XOR_KEY, 0x0B0A0109U ^ O1_EBS_XOR_KEY, 0x138A0548U ^ O1_EBS_XOR_KEY,
      0x35000049U ^ O1_EBS_XOR_KEY, 0xD43E0080U ^ O1_EBS_XOR_KEY, 0x1AC90D08U ^ O1_EBS_XOR_KEY,
      0x910043B1U ^ O1_EBS_XOR_KEY, 0x889FFE28U ^ O1_EBS_XOR_KEY, 0x14000001U ^ O1_EBS_XOR_KEY,
      0xA8C27BFDU ^ O1_EBS_XOR_KEY, 0xD50323FFU ^ O1_EBS_XOR_KEY, 0xD65F03C0U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0, 0, 0, 0,
      0x14000006U ^ O1_EBS_XOR_KEY,
      0, 0, 0, 0, 0, 0, 0, 0
    }
  },
  /* [1] RVA 0xA91BB4: KiSystemStartup — clear TCR_EL1.A1 (bit 22) on BSP & all APs */
  {
    (1U << 1), 9,
    {
      0xA9007BFDU ^ O1_EBS_XOR_KEY, 0x910003FDU ^ O1_EBS_XOR_KEY, 0xAA0003F4U ^ O1_EBS_XOR_KEY,
      0x90001BC8U ^ O1_EBS_XOR_KEY, 0xF9059114U ^ O1_EBS_XOR_KEY, 0xD2800008U ^ O1_EBS_XOR_KEY,
      0xF90003E8U ^ O1_EBS_XOR_KEY, 0x910023E8U ^ O1_EBS_XOR_KEY, 0xF900011FU ^ O1_EBS_XOR_KEY
    },
    {
      0xA9007FFFU ^ O1_EBS_XOR_KEY, 0, 0, 0, 0,
      0xD5382048U ^ O1_EBS_XOR_KEY, 0x9269F908U ^ O1_EBS_XOR_KEY,
      0xD5182048U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY
    }
  },
  /* [2] RVA 0x2793DC: KxSwapProcess entry — break-before-make ASID=0 via TTBR0_EL1 */
  {
    (1U << 2), 5,
    {
      0x340000A8U ^ O1_EBS_XOR_KEY, 0xF9401668U ^ O1_EBS_XOR_KEY, 0x91200108U ^ O1_EBS_XOR_KEY,
      0xD5182028U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY
    },
    {
      0, 0,
      0xD503201FU ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY,
      0
    }
  },
  /* [3] RVA 0x279498: KxSwapProcess exit — write TTBR1 (ASID=0) first, then TTBR0 (newAsid) */
  {
    (1U << 3), 9,
    {
      0xF940166AU ^ O1_EBS_XOR_KEY, 0xB9403269U ^ O1_EBS_XOR_KEY, 0xAA09C148U ^ O1_EBS_XOR_KEY,
      0xD5182008U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY, 0x91200148U ^ O1_EBS_XOR_KEY,
      0xAA09C108U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY
    },
    {
      0, 0,
      0x91200148U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY,
      0,
      0xAA09C148U ^ O1_EBS_XOR_KEY, 0xD503201FU ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY,
      0
    }
  },
  /* [4] RVA 0x61E2EC: KclAsidInitialize — keep TTBR1 ASID=0, active ASID in TTBR0 */
  {
    (1U << 4), 11,
    {
      0x91200108U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY,
      0xF940014AU ^ O1_EBS_XOR_KEY, 0xB9400129U ^ O1_EBS_XOR_KEY, 0xAA09C148U ^ O1_EBS_XOR_KEY,
      0xD5182008U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY, 0x91200148U ^ O1_EBS_XOR_KEY,
      0xAA09C108U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY
    },
    {
      0xD503201FU ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY,
      0, 0, 0,
      0x91200148U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY,
      0,
      0xAA09C148U ^ O1_EBS_XOR_KEY, 0xD503201FU ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY
    }
  },
  /* [5] RVA 0x5085C4: KiRestoreArchitecturalState — write TTBR1 (ASID=0) before TTBR0 (ASID) */
  {
    (1U << 5), 6,
    {
      0xF9406008U ^ O1_EBS_XOR_KEY, 0xD5182048U ^ O1_EBS_XOR_KEY, 0xF9406408U ^ O1_EBS_XOR_KEY,
      0xD5182008U ^ O1_EBS_XOR_KEY, 0xF9406808U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0,
      0xF9406808U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY,
      0xF9406408U ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY
    }
  },
  /* [6] RVA 0x27107C: TLB shootdown ASID read #1 — mrs x8, ttbr0_el1 */
  {
    (1U << 6), 5,
    {
      0x52A00408U ^ O1_EBS_XOR_KEY, 0xB8E83128U ^ O1_EBS_XOR_KEY, 0xD5382028U ^ O1_EBS_XOR_KEY,
      0xD370FD01U ^ O1_EBS_XOR_KEY, 0xAA1603E0U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0xD5382008U ^ O1_EBS_XOR_KEY, 0, 0
    }
  },
  /* [7] RVA 0x29C7E4: TLB shootdown ASID read #2 — mrs x8, ttbr0_el1 */
  {
    (1U << 7), 5,
    {
      0x52A00408U ^ O1_EBS_XOR_KEY, 0xB8E83128U ^ O1_EBS_XOR_KEY, 0xD5382028U ^ O1_EBS_XOR_KEY,
      0x92503D09U ^ O1_EBS_XOR_KEY, 0x90005B6AU ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0xD5382008U ^ O1_EBS_XOR_KEY, 0, 0
    }
  },
  /* [8] 25H2 RVA 0x4376C8: TLB shootdown ASID read #3 — mrs x8, ttbr0_el1 */
  {
    (1U << 8), 5,
    {
      0x52A00408U ^ O1_EBS_XOR_KEY, 0xB8E83128U ^ O1_EBS_XOR_KEY, 0xD5382028U ^ O1_EBS_XOR_KEY,
      0x8B354E87U ^ O1_EBS_XOR_KEY, 0xD370FD04U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0xD5382008U ^ O1_EBS_XOR_KEY, 0, 0
    }
  },
  /* --- Windows 11 Build 26300 (26H1) additional signatures (shares [0] PG & [5] KiRestoreArchitecturalState) --- */
  /* [9] Build 26300 RVA 0xAA2BA4: KiSystemStartup — clear TCR_EL1.A1 (bit 22) on BSP & all APs */
  {
    (1U << 9), 9,
    {
      0xA9007BFDU ^ O1_EBS_XOR_KEY, 0x910003FDU ^ O1_EBS_XOR_KEY, 0xAA0003F4U ^ O1_EBS_XOR_KEY,
      0xF0001B28U ^ O1_EBS_XOR_KEY, 0xF9059514U ^ O1_EBS_XOR_KEY, 0xD2800008U ^ O1_EBS_XOR_KEY,
      0xF90003E8U ^ O1_EBS_XOR_KEY, 0x910023E8U ^ O1_EBS_XOR_KEY, 0xF900011FU ^ O1_EBS_XOR_KEY
    },
    {
      0xA9007FFFU ^ O1_EBS_XOR_KEY, 0, 0, 0, 0,
      0xD5382048U ^ O1_EBS_XOR_KEY, 0x9269F908U ^ O1_EBS_XOR_KEY,
      0xD5182048U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY
    }
  },
  /* [10] Build 26300 (all 9 sites: KxSwapProcess + KclAsidInitialize + 7 inlined): BBM ASID=0 via TTBR0_EL1 */
  {
    (1U << 10), 3,
    {
      0x91200108U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY
    },
    {
      0xD503201FU ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY, 0
    }
  },
  /* [11] Build 26300 (all 9 sites): write TTBR1 (ASID=0) before TTBR0 (newAsid) */
  {
    (1U << 11), 7,
    {
      0xAA09C148U ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY, 0xD5033FDFU ^ O1_EBS_XOR_KEY,
      0x91200148U ^ O1_EBS_XOR_KEY, 0xAA09C108U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY,
      0xD5033FDFU ^ O1_EBS_XOR_KEY
    },
    {
      0x91200148U ^ O1_EBS_XOR_KEY, 0xD5182028U ^ O1_EBS_XOR_KEY, 0,
      0xAA09C148U ^ O1_EBS_XOR_KEY, 0xD503201FU ^ O1_EBS_XOR_KEY, 0xD5182008U ^ O1_EBS_XOR_KEY,
      0
    }
  },
  /* [12] Build 26300 RVA 0x26EB70: TLB shootdown ASID read #1 — mrs x8, ttbr0_el1 */
  {
    (1U << 12), 5,
    {
      0xD503369FU ^ O1_EBS_XOR_KEY, 0x710006DFU ^ O1_EBS_XOR_KEY, 0x540009A1U ^ O1_EBS_XOR_KEY,
      0xD5382028U ^ O1_EBS_XOR_KEY, 0xD370FD01U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0, 0xD5382008U ^ O1_EBS_XOR_KEY, 0
    }
  },
  /* [13] Build 26300 RVA 0x29C3F4: TLB shootdown ASID read #2 — mrs x8, ttbr0_el1 */
  {
    (1U << 13), 5,
    {
      0x7100001FU ^ O1_EBS_XOR_KEY, 0x7A411800U ^ O1_EBS_XOR_KEY, 0x54000221U ^ O1_EBS_XOR_KEY,
      0xD5382028U ^ O1_EBS_XOR_KEY, 0xD370FD00U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0, 0xD5382008U ^ O1_EBS_XOR_KEY, 0
    }
  },
  /* [14] Build 26300 RVA 0x4351D4: TLB shootdown ASID read #3 — mrs x8, ttbr0_el1 */
  {
    (1U << 14), 5,
    {
      0x8B354E83U ^ O1_EBS_XOR_KEY, 0x710006FFU ^ O1_EBS_XOR_KEY, 0x54001321U ^ O1_EBS_XOR_KEY,
      0xD5382028U ^ O1_EBS_XOR_KEY, 0xD370FD01U ^ O1_EBS_XOR_KEY
    },
    {
      0, 0, 0, 0xD5382008U ^ O1_EBS_XOR_KEY, 0
    }
  }
};

STATIC
VOID
O1DrawFbMarker (
  IN UINT32  Color
  )
{
  volatile UINT32  *Fb;
  UINT32           Pitch;
  UINT32           Width;
  UINT32           Height;
  UINT32           X;
  UINT32           Y;

  if ((mO1Gop == NULL) || (mO1Gop->Mode == NULL) || (mO1Gop->Mode->Info == NULL)) {
    return;
  }
  if (mO1Gop->Mode->FrameBufferBase == 0) {
    return;
  }
  Fb     = (volatile UINT32 *)(UINTN)mO1Gop->Mode->FrameBufferBase;
  Pitch  = mO1Gop->Mode->Info->PixelsPerScanLine;
  Width  = mO1Gop->Mode->Info->HorizontalResolution;
  Height = mO1Gop->Mode->Info->VerticalResolution;
  if ((Pitch < 96) || (Width < 96) || (Height < 140)) {
    return;
  }
  for (Y = 96; Y < 120; Y++) {
    for (X = 48; X < 72; X++) {
      Fb[(UINTN)Y * Pitch + X] = Color;
    }
  }
}

STATIC
UINT32
O1ScanAndPatchKernelRange (
  IN UINT64  Start,
  IN UINT64  End
  )
{
  UINT32           FirstWords[O1_EBS_RULE_COUNT];
  volatile UINT32  *Ptr;
  volatile UINT32  *EndPtr;
  UINT32           HitMask;
  BOOLEAN          AnyModified;
  UINTN            RuleIdx;
  UINTN            WordIdx;

  if ((End <= Start) || ((End - Start) < 12ULL)) {
    return 0;
  }
  for (RuleIdx = 0; RuleIdx < O1_EBS_RULE_COUNT; RuleIdx++) {
    FirstWords[RuleIdx] = mO1EbsRules[RuleIdx].SigXor[0] ^ O1_EBS_XOR_KEY;
  }

  Start       = (Start + 3ULL) & ~3ULL;
  End         = End & ~3ULL;
  Ptr         = (volatile UINT32 *)(UINTN)Start;
  EndPtr      = (volatile UINT32 *)(UINTN)End;
  HitMask     = 0;
  AnyModified = FALSE;

  while ((Ptr + 3) <= EndPtr) {
    UINT32  W0 = Ptr[0];
    for (RuleIdx = 0; RuleIdx < O1_EBS_RULE_COUNT; RuleIdx++) {
      CONST O1_EBS_PATCH_RULE  *Rule;
      BOOLEAN                  Match;

      if (W0 != FirstWords[RuleIdx]) {
        continue;
      }
      Rule = &mO1EbsRules[RuleIdx];
      if ((Ptr + Rule->Len) > EndPtr) {
        continue;
      }
      Match = TRUE;
      for (WordIdx = 1; WordIdx < Rule->Len; WordIdx++) {
        if (Ptr[WordIdx] != (Rule->SigXor[WordIdx] ^ O1_EBS_XOR_KEY)) {
          Match = FALSE;
          break;
        }
      }
      if (Match) {
        for (WordIdx = 0; WordIdx < Rule->Len; WordIdx++) {
          if (Rule->ReplXor[WordIdx] != 0) {
            volatile UINT32  *Target = &Ptr[WordIdx];
            *Target = Rule->ReplXor[WordIdx] ^ O1_EBS_XOR_KEY;
            __asm__ volatile ("dc cvau, %0" : : "r" (Target) : "memory");
          }
        }
        HitMask    |= Rule->BitMask;
        AnyModified = TRUE;
        break;
      }
    }
    Ptr++;
  }

  if (AnyModified) {
    __asm__ volatile (
      "dsb ish\n\t"
      "ic ialluis\n\t"
      "dsb ish\n\t"
      "isb"
      :
      :
      : "memory"
      );
  }
  return HitMask;
}

STATIC
UINT32
O1PatchWindowsKernelAtEbs (
  VOID
  )
{
  UINT64  Bank1End = FixedPcdGet64 (PcdSystemMemoryBase) + FixedPcdGet64 (PcdSystemMemorySize) - 0x2000ULL;
  struct {
    UINT64  Base;
    UINT64  End;
  } kSafeRam[5] = {
    { 0x011400000ULL, 0x020000000ULL }, /* Low RAM 1  (OS2+OS3+OS4 safe) */
    { 0x04A400000ULL, 0x05DC80000ULL }, /* Low RAM 1B (stops before jinghu rsv_mem_wifi_dma@5dc80000) */
    { 0x075810000ULL, 0x0A0000000ULL }, /* Low RAM 2  (OS2+OS3+OS4 safe, after OS2 88MiB XHEE) */
    { 0x0A1100000ULL, 0x0B4000000ULL }, /* Low RAM 3  */
    { 0x104000000ULL, Bank1End       }  /* Bank 1 dynamic upper bound (0x2FFFFE000 on 12 GiB jinghu) */
  };
  UINTN       MapSize;
  UINTN       MapKey;
  UINTN       DescSize;
  UINT32      DescVer;
  EFI_STATUS  Status;
  UINTN       Pass;
  UINT32      HitMask;

  MapSize = sizeof (mO1MemMapBuf);
  Status  = gBS->GetMemoryMap (
                   &MapSize,
                   (EFI_MEMORY_DESCRIPTOR *)mO1MemMapBuf,
                   &MapKey,
                   &DescSize,
                   &DescVer
                   );
  if (EFI_ERROR (Status) || (DescSize == 0)) {
    return 0;
  }

  HitMask = 0;
  for (Pass = 0; (Pass < 2) && !O1_EBS_IS_COMPLETE (HitMask); Pass++) {
    UINTN  Offset;
    for (Offset = 0; Offset + DescSize <= MapSize; Offset += DescSize) {
      EFI_MEMORY_DESCRIPTOR  *Desc = (EFI_MEMORY_DESCRIPTOR *)(mO1MemMapBuf + Offset);
      BOOLEAN                Want;
      UINT64                 DescStart;
      UINT64                 DescEnd;
      UINTN                  R;

      if (Desc->NumberOfPages == 0) {
        continue;
      }
      if (Pass == 0) {
        Want = (Desc->Type == EfiLoaderCode) ||
               (Desc->Type == EfiLoaderData) ||
               (Desc->Type >= 0x80000000U);
      } else {
        Want = (Desc->Type == EfiBootServicesData) ||
               (Desc->Type == EfiBootServicesCode);
      }
      if (!Want) {
        continue;
      }

      DescStart = Desc->PhysicalStart;
      DescEnd   = DescStart + (Desc->NumberOfPages << 12);
      if (DescEnd <= DescStart) {
        continue;
      }

      for (R = 0; R < 5; R++) {
        UINT64  ClipStart = (DescStart > kSafeRam[R].Base) ? DescStart : kSafeRam[R].Base;
        UINT64  ClipEnd   = (DescEnd   < kSafeRam[R].End)  ? DescEnd   : kSafeRam[R].End;
        if (ClipEnd > ClipStart) {
          HitMask |= O1ScanAndPatchKernelRange (ClipStart, ClipEnd);
        }
      }
    }
  }
  return HitMask;
}

STATIC BOOLEAN  mO1UsbTornDown = FALSE;

STATIC
VOID
O1UsbTeardownForAndroid (
  VOID
  )
{
  UINT32  Reg;
  UINT32  OtgEnBit;

  if (mO1UsbTornDown || !mO1XhciReady) {
    return;
  }
  mO1UsbTornDown = TRUE;

  OtgEnBit = FixedPcdGet32 (PcdO1UsbOtgEnGpio7Bit);
  if (OtgEnBit < 32U) {
    O1GpioSetOutput (O1_GPIO7_BASE, OtgEnBit, FALSE);
  }
  O1GpioSetOutput (O1_GPIO6_BASE, O1_GPIO_210_BIT, FALSE);
  if (mO1TcpcPresent) {
    UINT8  RestoreRole = mO1TcpcSavedRole;
    if ((RestoreRole == 0x15U) || (RestoreRole == 0x05U) || (RestoreRole == 0x0FU)) {
      RestoreRole = 0x4AU; /* DRP + Rd/Rd default */
    }
    (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_COMMAND, O1_TCPC_CMD_DIS_SRC_VB);
    (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_ROLE_CTRL, RestoreRole);
    if ((RestoreRole & 0x40U) != 0U) {
      (VOID)O1I2c6WriteReg8 (O1_SC660X_TCPC_ADDR, O1_TCPC_COMMAND, O1_TCPC_CMD_LOOK4CONN);
    }
  }

  O1UsbControllerReset (TRUE);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_VBUS_CC_SEL);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_VBUS_CC_SEL, Reg & ~3U);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS, Reg & ~O1_USBS_BYPASS_U2ONLY);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE, Reg & ~O1_USBS_STAR_DECOUPLE_U3);

  O1MmioWrite32 (O1_USB_HSS1_BASE, O1_HSS1_RST0_W1C, O1_HSS1_RST0_USB_ALL);
  MicroSecondDelay (5000);
}

STATIC
VOID
O1DisableWdtForWindows (
  VOID
  )
{
  UINT32  Clk0;
  UINT32  Rst0;

  Clk0 = O1MmioRead32 (O1_PERI_CRG_BASE, 0x0008U);
  Rst0 = O1MmioRead32 (O1_PERI_CRG_BASE, 0x0108U);
  if (((Clk0 & 0x03000000U) == 0x03000000U) &&
      ((Rst0 & 0x02800000U) == 0x02800000U))
  {
    /* Extend DW_APB_WDT0 to max timeout & clear RMOD before asserting CRG reset/clock-gate */
    O1MmioWrite32 (0x0EC00C000ULL, 0x04U, 0xFFU);
    O1MmioWrite32 (0x0EC00C000ULL, 0x00U, O1MmioRead32 (0x0EC00C000ULL, 0x00U) & ~2U);
    O1MmioWrite32 (0x0EC00C000ULL, 0x0CU, 0x76U);
    MemoryFence ();
    O1MmioWrite32 (O1_PERI_CRG_BASE, 0x0104U, 0x02800000U); /* rst_clr */
    O1MmioWrite32 (O1_PERI_CRG_BASE, 0x0004U, 0x03000000U); /* clk_clr */
    MemoryFence ();
  }
}

STATIC
EFI_STATUS
EFIAPI
O1ExitBootServicesHook (
  IN EFI_HANDLE  ImageHandle,
  IN UINTN       MapKey
  )
{
  O1ClearPanAndSpan ();
  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Direct Android Linux boot — skip Windows ntoskrnl patching & reset UEFI USB host */
    EFI_STATUS  EbsStatus = mO1OrigExitBootServices (ImageHandle, MapKey);
    if (!EFI_ERROR (EbsStatus)) {
      O1UsbTeardownForAndroid ();
      *(volatile UINT64 *)(UINTN)0x100480010ULL = 0ULL;
    }
    return EbsStatus;
  }
  if (FixedPcdGetBool (PcdO1DisableWdtForWindows)) {
    O1DisableWdtForWindows ();
  }
  if (!mO1PgPatched) {
    UINT32  HitMask = O1PatchWindowsKernelAtEbs ();
    if (O1_EBS_IS_COMPLETE (HitMask)) {
      mO1PgPatched = TRUE;
      O1DrawFbMarker (0xFF00FFFFU); /* Bright cyan 24x24 square = All SMP+PG patches hit (25H2 or 26300) */
    } else if (HitMask != 0) {
      mO1PgPatched = TRUE;
      O1DrawFbMarker (0xFF00FF00U); /* Bright green = Partial hit */
    } else {
      O1DrawFbMarker (0xFFFFFF00U); /* Bright yellow = No signature found */
    }
  }
  return mO1OrigExitBootServices (ImageHandle, MapKey);
}

STATIC
VOID
EFIAPI
O1InstallEbsHook (
  VOID
  )
{
  if ((gBS == NULL) || (gBS->ExitBootServices == O1ExitBootServicesHook)) {
    return;
  }
  mO1OrigExitBootServices = gBS->ExitBootServices;
  gBS->ExitBootServices   = O1ExitBootServicesHook;
  gBS->Hdr.CRC32          = 0;
  gBS->CalculateCrc32 (gBS, gBS->Hdr.HeaderSize, &gBS->Hdr.CRC32);
}

STATIC
VOID
EFIAPI
O1OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  O1ClearPanAndSpan ();
}

STATIC EFI_EVENT  mO1ReadyToBootEvent;
STATIC BOOLEAN    mO1WinPrepDone = FALSE;

STATIC
VOID
EFIAPI
O1OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  (VOID)Event;
  (VOID)Context;
  if (mO1WinPrepDone) {
    return;
  }
  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL) {
    return;
  }
  mO1WinPrepDone = TRUE;

  O1GfxInit ();
  mO1Stage = 1;
  O1GfxStage ();
  O1LogInit ();
  O1LogStage ("[O1USB] v54g ReadyToBoot enter");
  if (!mO1XhciReady) {
    mO1XhciReady = O1UsbHostInit ();
  }
  O1LogPrint ("[O1USB] XHCI ready=%u\n", mO1XhciReady);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] v54g XHCI=%u -> XrInstallAcpiTables\n", mO1XhciReady));
  XrAcpiSelectXhci (mO1XhciReady);
  Status = XrInstallAcpiTables ();
  O1LogPrint ("[O1USB] ACPI install=%r\n", Status);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] XrInstallAcpiTables: %r\n", Status));
}

STATIC
VOID
O1UsbRegisterXhci (
  VOID
  )
{
  EFI_STATUS  Status;

  Status = RegisterNonDiscoverableMmioDevice (
             0,
             NonDiscoverableDeviceTypeXhci,
             NonDiscoverableDeviceDmaTypeNonCoherent,
             NULL,
             &mO1UsbDeviceHandle,
             1,
             (UINTN)0xE1AC0000ULL,
             (UINTN)0x10000ULL
             );
  O1LogPrint ("[O1USB] XHCI register=%r\n", Status);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] XHCI non-discoverable register: %r\n", Status));
}

EFI_STATUS
EFIAPI
O1AcpiDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  O1ClearPanAndSpan ();
  gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, O1OnExitBootServices, NULL, &mO1EbsNotifyEvent);
  gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, O1OnExitBootServices, NULL, &mO1EbsCallbackEvent);
  O1InstallEbsHook ();

  O1GfxInit ();
  mO1Stage = 1;
  O1GfxStage ();
  O1LogInit ();
  O1LogStage ("[O1USB] v54g DXE enter");
  if (FixedPcdGetBool (PcdO1EnableUefiUsbBoot)) {
    mO1XhciReady = O1UsbHostInit ();
    if (mO1XhciReady) {
      O1UsbRegisterXhci ();
    }
  }
  Status = EfiCreateEventReadyToBootEx (TPL_CALLBACK, O1OnReadyToBoot, NULL, &mO1ReadyToBootEvent);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] Deferred USB/ACPI to ReadyToBoot: %r\n", Status));
  return EFI_SUCCESS;
}
