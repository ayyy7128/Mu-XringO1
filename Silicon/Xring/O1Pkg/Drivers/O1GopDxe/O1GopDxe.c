#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/FrameBufferBltLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>

#define DPU_SCENE0_CTL_OFF      0x00300U
#define DPU_SCENE0_START_OFF    0x00310U
#define DPU_SCENE0_DBG0_OFF     0x00334U
#define DPU_CMDLIST_RCH_EN_OFF  0x003E4U
#define DPU_CMDLIST_MIX_EN_OFF  0x003E8U
#define DPU_CTL_RCH_RDY_OFF     0x003F4U
#define DPU_INTR_OFF            0x00700U
#define DPU_MIXER0_DST_WH_OFF   0x18004U
#define DPU_MIXER0_L0_X_OFF     0x18020U
#define DPU_MIXER0_L0_Y_OFF     0x18024U
#define DPU_MIXER0_L0_CTL_OFF   0x18038U
#define DPU_RCH_MODE_OFF        0x00U
#define DPU_RCH_LBASE_LO_OFF    0x34U
#define DPU_RCH_LBASE_HI_OFF    0x38U
#define DPU_RCH_LSTRIDE0_OFF    0x4CU
#define DPU_RCH_LCROP_X_OFF     0x54U
#define DPU_RCH_LCROP_Y_OFF     0x58U
#define DPU_RCH_PIXEL_FMT_OFF   0x84U
#define DPU_RCH_LEFT_TBU_OFF    0x100U
#define DPU_RCH_RIGHT_TBU_OFF   0x180U

#define DPU_SCENE_IDLE_VAL      0x1FFFFFC1U

#define DPU_LOGO_MEM_MIN        0x24200000ULL
#define DPU_LOGO_MEM_MAX        0x34200000ULL

#define FRAME_EOF               BIT1
#define FRAME_CFG               BIT5
#define FRAME_UNDERFLOW         BIT8
#define FRAME_MASK              (FRAME_EOF | FRAME_CFG | FRAME_UNDERFLOW)

STATIC CONST UINT32  mRchOffsets[10] = {
  0x01000U, 0x02000U, 0x0B000U, 0x0C000U, 0x0D000U,
  0x0E000U, 0x10000U, 0x11000U, 0x12000U, 0x13000U
};

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} O1_GOP_DEVICE_PATH;
#pragma pack()

STATIC O1_GOP_DEVICE_PATH  mGopDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { (UINT8)sizeof (VENDOR_DEVICE_PATH), 0 } },
    EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  mModeInfo;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE     mGopMode;
STATIC FRAME_BUFFER_CONFIGURE                *mFbConfig;
STATIC EFI_HANDLE                            mGopHandle;
STATIC BOOLEAN                               mCommandMode;
STATIC EFI_EVENT                             mRefreshEvent;
STATIC EFI_EVENT                             mGopExitEvent;
STATIC BOOLEAN                               mDirty;
STATIC BOOLEAN                               mBusy;
STATIC UINT32                                mConsecutiveFailures;
STATIC BOOLEAN                               mOrigRchSaved;
STATIC BOOLEAN                               mOrigMixSaved;
STATIC UINTN                                 mOrigRchBase;
STATIC UINT32                                mOrigStride0;
STATIC UINT32                                mOrigCropX;
STATIC UINT32                                mOrigCropY;
STATIC UINT32                                mOrigMixX;
STATIC UINT32                                mOrigMixY;

STATIC
VOID
O1DpuPresent (
  VOID
  )
{
  UINTN   DpuBase;
  UINTN   SceneBase;
  UINTN   IntrBase;
  UINT32  SavedMask;
  UINT32  Status;
  UINTN   Poll;
  BOOLEAN Ok;

  if (!mCommandMode || mBusy || (mConsecutiveFailures >= 4)) {
    return;
  }

  mBusy     = TRUE;
  DpuBase   = (UINTN)FixedPcdGet64 (PcdO1DpuBase);
  SceneBase = DpuBase + DPU_SCENE0_CTL_OFF;
  IntrBase  = DpuBase + DPU_INTR_OFF;

  ArmDataSynchronizationBarrier ();
  SavedMask = MmioRead32 (IntrBase);
  MmioWrite32 (IntrBase + 0x24, FRAME_MASK);
  MmioWrite32 (IntrBase, SavedMask | FRAME_MASK);
  MmioWrite32 (SceneBase + 4, MmioRead32 (SceneBase + 4) | BIT0);
  MmioWrite32 (SceneBase + 8, MmioRead32 (SceneBase + 8) | BIT0);
  ArmDataSynchronizationBarrier ();

  Ok     = FALSE;
  Status = 0;
  for (Poll = 0; Poll < 50; Poll++) {
    Status |= MmioRead32 (IntrBase + 0x24);
    if ((Status & FRAME_UNDERFLOW) != 0) {
      break;
    }
    if ((Status & (FRAME_CFG | FRAME_EOF)) == (FRAME_CFG | FRAME_EOF)) {
      Ok = TRUE;
      break;
    }
    if ((Poll == 20) && (Status == 0) &&
        (MmioRead32 (DpuBase + DPU_SCENE0_DBG0_OFF) == DPU_SCENE_IDLE_VAL))
    {
      MmioWrite32 (DpuBase + DPU_SCENE0_START_OFF, 1U);
      ArmDataSynchronizationBarrier ();
    }
    MicroSecondDelay (1000);
  }

  MmioWrite32 (IntrBase + 0x24, FRAME_MASK);
  MmioWrite32 (IntrBase, SavedMask);
  if (Ok) {
    mConsecutiveFailures = 0;
    mDirty               = FALSE;
  } else {
    mConsecutiveFailures++;
  }
  mBusy = FALSE;
}

STATIC
VOID
EFIAPI
O1GopRefresh (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  O1DpuPresent ();
}

STATIC
VOID
EFIAPI
O1GopOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mRefreshEvent != NULL) {
    gBS->SetTimer (mRefreshEvent, TimerCancel, 0);
  }
  mCommandMode = FALSE;
  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL && mOrigRchSaved) {
    UINTN  DpuBase = (UINTN)FixedPcdGet64 (PcdO1DpuBase);
    MmioWrite32 (mOrigRchBase + DPU_RCH_LSTRIDE0_OFF, mOrigStride0);
    MmioWrite32 (mOrigRchBase + DPU_RCH_LCROP_X_OFF, mOrigCropX);
    MmioWrite32 (mOrigRchBase + DPU_RCH_LCROP_Y_OFF, mOrigCropY);
    if (mOrigMixSaved) {
      MmioWrite32 (DpuBase + DPU_MIXER0_L0_X_OFF, mOrigMixX);
      MmioWrite32 (DpuBase + DPU_MIXER0_L0_Y_OFF, mOrigMixY);
    }
    ArmDataSynchronizationBarrier ();
  }
}

STATIC
EFI_STATUS
EFIAPI
O1GopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  if ((This == NULL) || (SizeOfInfo == NULL) || (Info == NULL) || (ModeNumber >= This->Mode->MaxMode)) {
    return EFI_INVALID_PARAMETER;
  }

  *SizeOfInfo = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  *Info       = AllocateCopyPool (*SizeOfInfo, &mModeInfo);
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
O1GopSetMode (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN UINT32                        ModeNumber
  )
{
  if ((This == NULL) || (ModeNumber >= This->Mode->MaxMode)) {
    return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
O1GopBlt (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *BltBuffer OPTIONAL,
  IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN UINTN                              SourceX,
  IN UINTN                              SourceY,
  IN UINTN                              DestinationX,
  IN UINTN                              DestinationY,
  IN UINTN                              Width,
  IN UINTN                              Height,
  IN UINTN                              Delta OPTIONAL
  )
{
  RETURN_STATUS  Status;
  EFI_TPL        Tpl;

  Tpl    = gBS->RaiseTPL (TPL_NOTIFY);
  Status = FrameBufferBlt (mFbConfig, BltBuffer, BltOperation, SourceX, SourceY, DestinationX, DestinationY, Width, Height, Delta);
  gBS->RestoreTPL (Tpl);
  ArmDataSynchronizationBarrier ();
  if (!RETURN_ERROR (Status) && (BltOperation != EfiBltVideoToBltBuffer)) {
    mDirty = TRUE;
  }
  return (EFI_STATUS)Status;
}

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  mGop = {
  O1GopQueryMode,
  O1GopSetMode,
  O1GopBlt,
  &mGopMode
};

STATIC
VOID
DiscoverLiveDpuFramebuffer (
  OUT EFI_PHYSICAL_ADDRESS  *FbBase,
  OUT UINT32                *Width,
  OUT UINT32                *Height,
  OUT UINT32                *PixelsPerScanLine,
  OUT UINT32                *HwFormat
  )
{
  UINTN   DpuBase;
  UINT32  SceneRchEn;
  UINT32  MixerWh;
  UINT32  Idx;

  *FbBase            = FixedPcdGet64 (PcdO1DefaultFbBase);
  *Width             = FixedPcdGet32 (PcdFrameBufferWidth);
  *Height            = FixedPcdGet32 (PcdFrameBufferHeight);
  *PixelsPerScanLine = *Width;
  *HwFormat          = 8;

  DpuBase      = (UINTN)FixedPcdGet64 (PcdO1DpuBase);
  SceneRchEn   = MmioRead32 (DpuBase + DPU_SCENE0_CTL_OFF);
  MixerWh      = MmioRead32 (DpuBase + DPU_MIXER0_DST_WH_OFF);
  mCommandMode = ((SceneRchEn & BIT18) != 0);

  DEBUG ((DEBUG_ERROR, "[O1Gop] Scene0=0x%08x Mixer0=0x%08x CmdMode=%u\n", SceneRchEn, MixerWh, mCommandMode ? 1 : 0));

  if (((MixerWh & 0xFFFFU) >= 640U) && (((MixerWh >> 16) & 0xFFFFU) >= 480U)) {
    *Width             = MixerWh & 0xFFFFU;
    *Height            = (MixerWh >> 16) & 0xFFFFU;
    *PixelsPerScanLine = *Width;
  }

  for (Idx = 0; Idx < 10; Idx++) {
    UINTN   RchBase;
    UINT32  Mode;
    UINT32  Lo;
    UINT32  Hi;
    UINT64  Addr;
    UINT32  StrideBytes;
    UINT32  Fmt;

    if ((SceneRchEn & (1U << Idx)) == 0) {
      continue;
    }

    RchBase     = DpuBase + mRchOffsets[Idx];
    Mode        = MmioRead32 (RchBase + DPU_RCH_MODE_OFF);
    Lo          = MmioRead32 (RchBase + DPU_RCH_LBASE_LO_OFF);
    Hi          = MmioRead32 (RchBase + DPU_RCH_LBASE_HI_OFF) & 0xFFFU;
    Addr        = ((UINT64)Hi << 32) | (UINT64)Lo;
    StrideBytes = MmioRead32 (RchBase + DPU_RCH_LSTRIDE0_OFF) & 0xFFFFU;
    Fmt         = MmioRead32 (RchBase + DPU_RCH_PIXEL_FMT_OFF) & 0x3FU;

    DEBUG ((
      DEBUG_ERROR,
      "[O1Gop] Active RCH%u: Mode=0x%x Base=0x%lx Stride=%uB Fmt=%u (%ux%u)\n",
      Idx,
      Mode,
      Addr,
      StrideBytes,
      Fmt,
      *Width,
      *Height
      ));

    if (((Mode & 1U) == 0) && (Addr >= DPU_LOGO_MEM_MIN) && (Addr < DPU_LOGO_MEM_MAX) &&
        (StrideBytes >= (640U * 4U)) && ((StrideBytes % 4U) == 0))
    {
      if (StrideBytes < (*Width * 4U)) {
        UINT32  FullStrideBytes;
        UINT64  FullSize;
        UINT32  CropX;
        UINT32  CropY;

        FullStrideBytes = (*Width) * 4U;
        FullSize        = (UINT64)FullStrideBytes * (UINT64)(*Height);
        if ((MmioRead32 (DpuBase + DPU_CMDLIST_RCH_EN_OFF) == 0U) &&
            (MmioRead32 (DpuBase + DPU_CMDLIST_MIX_EN_OFF) == 0U) &&
            ((MmioRead32 (RchBase + DPU_RCH_LEFT_TBU_OFF) & 1U) == 0U) &&
            ((MmioRead32 (RchBase + DPU_RCH_RIGHT_TBU_OFF) & 1U) == 0U) &&
            ((FullStrideBytes & 63U) == 0U) &&
            (Addr <= (DPU_LOGO_MEM_MAX - FullSize)))
        {
          CropX = ((*Width - 1U) << 16);
          CropY = ((*Height - 1U) << 16);

          ZeroMem ((VOID *)(UINTN)Addr, (UINTN)FullSize);
          WriteBackDataCacheRange ((VOID *)(UINTN)Addr, (UINTN)FullSize);
          ArmDataSynchronizationBarrier ();

          mOrigRchBase  = RchBase;
          mOrigStride0  = MmioRead32 (RchBase + DPU_RCH_LSTRIDE0_OFF);
          mOrigCropX    = MmioRead32 (RchBase + DPU_RCH_LCROP_X_OFF);
          mOrigCropY    = MmioRead32 (RchBase + DPU_RCH_LCROP_Y_OFF);
          mOrigRchSaved = TRUE;
          MmioWrite32 (RchBase + DPU_RCH_LSTRIDE0_OFF, FullStrideBytes);
          MmioWrite32 (RchBase + DPU_RCH_LCROP_X_OFF, CropX);
          MmioWrite32 (RchBase + DPU_RCH_LCROP_Y_OFF, CropY);
          if ((MmioRead32 (DpuBase + DPU_MIXER0_L0_CTL_OFF) & 0xFFU) == ((Idx << 4) | 1U)) {
            mOrigMixX     = MmioRead32 (DpuBase + DPU_MIXER0_L0_X_OFF);
            mOrigMixY     = MmioRead32 (DpuBase + DPU_MIXER0_L0_Y_OFF);
            mOrigMixSaved = TRUE;
            MmioWrite32 (DpuBase + DPU_MIXER0_L0_X_OFF, CropX);
            MmioWrite32 (DpuBase + DPU_MIXER0_L0_Y_OFF, CropY);
          }
          MmioWrite32 (DpuBase + DPU_CTL_RCH_RDY_OFF, (1U << Idx) | (1U << (10U + Idx)) | BIT20);
          ArmDataSynchronizationBarrier ();
          O1DpuPresent ();

          StrideBytes = FullStrideBytes;
          DEBUG ((
            DEBUG_ERROR,
            "[O1Gop] Expanded RCH%u linear scanout to %ux%u Stride=%uB\n",
            Idx,
            *Width,
            *Height,
            StrideBytes
            ));
        } else {
          *Width = StrideBytes / 4U;
        }
      }

      *FbBase            = Addr;
      *PixelsPerScanLine = StrideBytes / 4U;
      *HwFormat          = Fmt;
      break;
    }
  }
}

EFI_STATUS
EFIAPI
O1GopDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  FbBase;
  UINT32                Width;
  UINT32                Height;
  UINT32                Pitch;
  UINT32                HwFmt;
  UINTN                 FbSize;
  UINTN                 ConfigSize;

  DiscoverLiveDpuFramebuffer (&FbBase, &Width, &Height, &Pitch, &HwFmt);
  FbSize = (UINTN)Pitch * (UINTN)Height * 4U;

  mModeInfo.Version              = 0;
  mModeInfo.HorizontalResolution = Width;
  mModeInfo.VerticalResolution   = Height;
  mModeInfo.PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;
  mModeInfo.PixelsPerScanLine    = Pitch;
  ZeroMem (&mModeInfo.PixelInformation, sizeof (mModeInfo.PixelInformation));

  mGopMode.MaxMode         = 1;
  mGopMode.Mode            = 0;
  mGopMode.Info            = &mModeInfo;
  mGopMode.SizeOfInfo      = sizeof (mModeInfo);
  mGopMode.FrameBufferBase = FbBase;
  mGopMode.FrameBufferSize = FbSize;

  ConfigSize = 0;
  Status     = FrameBufferBltConfigure ((VOID *)(UINTN)FbBase, &mModeInfo, NULL, &ConfigSize);
  if (Status != RETURN_BUFFER_TOO_SMALL) {
    return (EFI_STATUS)Status;
  }

  mFbConfig = AllocatePool (ConfigSize);
  if (mFbConfig == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = FrameBufferBltConfigure ((VOID *)(UINTN)FbBase, &mModeInfo, mFbConfig, &ConfigSize);
  if (EFI_ERROR (Status)) {
    FreePool (mFbConfig);
    return (EFI_STATUS)Status;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mGopHandle,
                  &gEfiGraphicsOutputProtocolGuid,
                  &mGop,
                  &gEfiDevicePathProtocolGuid,
                  &mGopDevicePath,
                  NULL
                  );
  if (!EFI_ERROR (Status) && mCommandMode) {
    EFI_STATUS  TimerStatus;
    TimerStatus = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, O1GopRefresh, NULL, &mRefreshEvent);
    if (!EFI_ERROR (TimerStatus)) {
      gBS->SetTimer (mRefreshEvent, TimerPeriodic, 333333);
    }
    gBS->CreateEventEx (
           EVT_NOTIFY_SIGNAL,
           TPL_NOTIFY,
           O1GopOnExitBootServices,
           NULL,
           &gEfiEventExitBootServicesGuid,
           &mGopExitEvent
           );
  }

  DEBUG ((
    DEBUG_ERROR,
    "[O1Gop] Installed GOP: Base=0x%lx Size=0x%lx %ux%u Pitch=%u HwFmt=%u Status=%r\n",
    (UINT64)FbBase,
    (UINT64)FbSize,
    Width,
    Height,
    Pitch,
    HwFmt,
    Status
    ));

  return Status;
}
