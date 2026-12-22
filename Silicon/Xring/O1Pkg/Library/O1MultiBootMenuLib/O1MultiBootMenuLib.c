// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * O1MultiBootMenuLib.c — XRING O1 Multi-Boot Graphical Selector (Clean Production Build)
 *
 * Displays a centered, high-DPI scaled multi-OS menu on every boot:
 *   [1] WINDOWS 11 ARM64 (ESP)     - default, auto-boots after 5s countdown
 *   [2] ANDROID HYPEROS (SLOT _X)  - direct read-only boot via O1AndroidBoot.efi (PcdO1AndroidSlotSuffix)
 *   [3] POWER OFF                  - clean shutdown
 *
 * Debug/PStore items (ANDROID DEBUG WDT-PSTORE / VIEW PSTORE LOG) removed for production use.
 * Supports jinghu 3200x2136 (landscape & portrait auto-adaptive scaling).
 * Keys: Vol+/Vol- or W/S or Up/Down or USB keyboard to select; Power/Enter/Space or 1..3 to confirm.
 */

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BootGraphics.h>
#include <Library/BootGraphicsLib.h>
#include <Library/DebugLib.h>
#include <Library/DeviceBootManagerLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsBootOptionsLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextIn.h>

extern EFI_GUID gO1AndroidBootFileGuid;

#define MENU_ITEM_COUNT        3U
#define MENU_AUTO_SECONDS      5U
#define MENU_POLL_US           50000U   /* 50 ms */
#define MENU_TICKS_PER_SEC     20U
#define O1_WDT_CRR_ADDR        0x0EC00C00CULL
#define O1_WDT_FEED_VAL        0x76U
#define O1_ANDROID_MODE_ADDR   0x100480018ULL

STATIC
VOID
FeedWatchdog (
  VOID
  )
{
  MmioWrite32 ((UINTN)O1_WDT_CRR_ADDR, O1_WDT_FEED_VAL);
}

STATIC
BOOLEAN
PollAnyKeyStroke (
  OUT EFI_INPUT_KEY  *Key
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles = NULL;
  UINTN       Count    = 0;
  UINTN       Idx;

  if ((gST->ConIn != NULL) && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, Key))) {
    return TRUE;
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextInProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return FALSE;
  }

  for (Idx = 0; Idx < Count; Idx++) {
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *TextIn = NULL;
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[Idx], &gEfiSimpleTextInProtocolGuid, (VOID **)&TextIn)) &&
        (TextIn != NULL) && (TextIn != gST->ConIn))
    {
      if (!EFI_ERROR (TextIn->ReadKeyStroke (TextIn, Key))) {
        FreePool (Handles);
        return TRUE;
      }
    }
  }

  FreePool (Handles);
  return FALSE;
}

typedef struct {
  CHAR8  Ch;
  UINT8  Rows[8];
} O1_GLYPH8;

/* Clean 8x8 uppercase + digits + punctuation bitmap font (MSB = left pixel) */
STATIC CONST O1_GLYPH8  mFont8[] = {
  { ' ', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
  { '!', { 0x18, 0x18, 0x18, 0x18, 0x18, 0x00, 0x18, 0x00 } },
  { '(', { 0x0C, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00 } },
  { ')', { 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00 } },
  { '+', { 0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00 } },
  { ',', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x30 } },
  { '-', { 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00 } },
  { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00 } },
  { '/', { 0x06, 0x0C, 0x18, 0x30, 0x60, 0x40, 0x00, 0x00 } },
  { ':', { 0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00 } },
  { '>', { 0x60, 0x30, 0x18, 0x0C, 0x18, 0x30, 0x60, 0x00 } },
  { '[', { 0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0x00 } },
  { ']', { 0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0x00 } },
  { '_', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E, 0x00 } },
  { '0', { 0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x3C, 0x00 } },
  { '1', { 0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00 } },
  { '2', { 0x3C, 0x66, 0x06, 0x1C, 0x30, 0x60, 0x7E, 0x00 } },
  { '3', { 0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00 } },
  { '4', { 0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0x00 } },
  { '5', { 0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0x00 } },
  { '6', { 0x3C, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x3C, 0x00 } },
  { '7', { 0x7E, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00 } },
  { '8', { 0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0x00 } },
  { '9', { 0x3C, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0x00 } },
  { 'A', { 0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x00 } },
  { 'B', { 0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0x00 } },
  { 'C', { 0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0x00 } },
  { 'D', { 0x78, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0x78, 0x00 } },
  { 'E', { 0x7E, 0x60, 0x60, 0x78, 0x60, 0x60, 0x7E, 0x00 } },
  { 'F', { 0x7E, 0x60, 0x60, 0x78, 0x60, 0x60, 0x60, 0x00 } },
  { 'G', { 0x3C, 0x66, 0x60, 0x6E, 0x66, 0x66, 0x3E, 0x00 } },
  { 'H', { 0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00 } },
  { 'I', { 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00 } },
  { 'J', { 0x1E, 0x0C, 0x0C, 0x0C, 0x6C, 0x6C, 0x38, 0x00 } },
  { 'K', { 0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x00 } },
  { 'L', { 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x00 } },
  { 'M', { 0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x00 } },
  { 'N', { 0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x00 } },
  { 'O', { 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00 } },
  { 'P', { 0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0x00 } },
  { 'Q', { 0x3C, 0x66, 0x66, 0x66, 0x6A, 0x6C, 0x36, 0x00 } },
  { 'R', { 0x7C, 0x66, 0x66, 0x7C, 0x6C, 0x66, 0x66, 0x00 } },
  { 'S', { 0x3C, 0x66, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0x00 } },
  { 'T', { 0x7E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00 } },
  { 'U', { 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00 } },
  { 'V', { 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x00 } },
  { 'W', { 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00 } },
  { 'X', { 0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x00 } },
  { 'Y', { 0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x00 } },
  { 'Z', { 0x7E, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7E, 0x00 } },
};

STATIC
CONST UINT8 *
LookupGlyph (
  IN CHAR8  Ch
  )
{
  UINTN  Idx;

  if ((Ch >= 'a') && (Ch <= 'z')) {
    Ch = (CHAR8)(Ch - 'a' + 'A');
  }
  for (Idx = 0; Idx < ARRAY_SIZE (mFont8); Idx++) {
    if (mFont8[Idx].Ch == Ch) {
      return mFont8[Idx].Rows;
    }
  }
  return mFont8[0].Rows;
}

STATIC
EFI_GRAPHICS_OUTPUT_BLT_PIXEL
MakeRgb (
  IN UINT8  R,
  IN UINT8  G,
  IN UINT8  B
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Px;
  Px.Blue     = B;
  Px.Green    = G;
  Px.Red      = R;
  Px.Reserved = 0;
  return Px;
}

STATIC
VOID
FillRect (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop,
  IN UINTN                          X,
  IN UINTN                          Y,
  IN UINTN                          W,
  IN UINTN                          H,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  if ((Gop == NULL) || (W == 0) || (H == 0)) {
    return;
  }
  Gop->Blt (Gop, &Color, EfiBltVideoFill, 0, 0, X, Y, W, H, 0);
}

STATIC
VOID
DrawTextScaled (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop,
  IN UINTN                          X,
  IN UINTN                          Y,
  IN UINTN                          Scale,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fg,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bg,
  IN CONST CHAR8                    *Text
  )
{
  UINTN                          Len;
  UINTN                          CharW;
  UINTN                          CharH;
  UINTN                          BmpW;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  UINTN                          Ci;

  if ((Gop == NULL) || (Text == NULL) || (Scale == 0)) {
    return;
  }
  Len = AsciiStrLen (Text);
  if (Len == 0) {
    return;
  }

  CharW = 8U * Scale;
  CharH = 8U * Scale;
  BmpW  = Len * CharW;
  Buf   = AllocatePool (BmpW * CharH * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Buf == NULL) {
    return;
  }

  for (Ci = 0; Ci < Len; Ci++) {
    CONST UINT8  *Rows = LookupGlyph (Text[Ci]);
    UINTN        Row;
    for (Row = 0; Row < 8U; Row++) {
      UINT8  Bits = Rows[Row];
      UINTN  Col;
      for (Col = 0; Col < 8U; Col++) {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Px = ((Bits & (0x80U >> Col)) != 0) ? Fg : Bg;
        UINTN                          Sy;
        for (Sy = 0; Sy < Scale; Sy++) {
          UINTN  Py = Row * Scale + Sy;
          UINTN  Sx;
          for (Sx = 0; Sx < Scale; Sx++) {
            UINTN  PxX = Ci * CharW + Col * Scale + Sx;
            Buf[Py * BmpW + PxX] = Px;
          }
        }
      }
    }
  }

  Gop->Blt (
         Gop,
         Buf,
         EfiBltBufferToVideo,
         0,
         0,
         X,
         Y,
         BmpW,
         CharH,
         BmpW * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
         );
  FreePool (Buf);
}

STATIC
UINTN
MenuSlotLetterUpper (
  IN CONST CHAR8  *Suffix
  )
{
  if ((Suffix != NULL) && (Suffix[0] != '\0') && (Suffix[1] >= 'a') && (Suffix[1] <= 'z')) {
    return (UINTN)(Suffix[1] - 'a' + 'A');
  }
  return ((Suffix != NULL) && (Suffix[0] != '\0')) ? (UINTN)Suffix[1] : (UINTN)'A';
}

STATIC
VOID
DrawMenuScreen (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN UINTN                         Selected,
  IN BOOLEAN                       AutoActive,
  IN UINTN                         RemainSec,
  IN CONST CHAR8                   *StatusLine OPTIONAL
  )
{
  CONST CHAR8                    *Items[MENU_ITEM_COUNT];
  CONST CHAR8                    *SlotSuffix;
  CONST CHAR8                    *Title;
  CHAR8                          AndroidItem[48];
  UINTN                          W;
  UINTN                          H;
  UINTN                          MinDim;
  UINTN                          CardW;
  UINTN                          CardH;
  UINTN                          CardX;
  UINTN                          CardY;
  UINTN                          Scale;
  UINTN                          SubScale;
  UINTN                          ItemH;
  UINTN                          ItemGap;
  UINTN                          HeaderOff;
  UINTN                          ItemsTop;
  UINTN                          FootOff;
  UINTN                          Idx;
  CHAR8                          Line[96];
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColBg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColCard;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColBorder;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColTitle;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColSub;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColSelBg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColSelFg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColNormBg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColNormFg;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  ColAccent;

  /* Auto-detect landscape (3200x2136) or portrait (2136x3200 / 1440x3200) */
  W      = Gop->Mode->Info->HorizontalResolution;
  H      = Gop->Mode->Info->VerticalResolution;
  MinDim = (W < H) ? W : H;

  SlotSuffix = (CONST CHAR8 *)FixedPcdGetPtr (PcdO1AndroidSlotSuffix);
  Title      = (CONST CHAR8 *)FixedPcdGetPtr (PcdO1MenuTitle);
  Items[0]   = "1. WINDOWS 11 ARM64 (ESP)";
  AsciiSPrint (AndroidItem, sizeof (AndroidItem), "2. ANDROID HYPEROS (SLOT _%c)", MenuSlotLetterUpper (SlotSuffix));
  Items[1]   = AndroidItem;
  Items[2]   = "3. POWER OFF";

  /* Fit whole menu within card width: longest item ~30 chars => 30*8*Scale + 140 <= CardW (88% W) */
  Scale = 2U;
  if ((MinDim >= 1600U) && ((W * 88U) / 100U >= 1600U)) {
    Scale = 4U;
  } else if ((MinDim >= 1000U) && ((W * 88U) / 100U >= 1200U)) {
    Scale = 3U;
  }
  SubScale = (Scale > 2U) ? (Scale - 1U) : Scale;

  CardW   = (W * 88U) / 100U;
  CardH   = (H * 78U) / 100U;
  if (CardH > 1500U) {
    CardH = 1500U;
  }
  CardX   = (W - CardW) / 2U;
  CardY   = (H - CardH) / 2U;

  HeaderOff = CardH / 10U;
  ItemsTop  = CardH / 4U;
  FootOff   = CardH - CardH / 8U;
  ItemH     = (CardH * 18U) / 100U;
  if (ItemH < 8U * Scale + 24U) {
    ItemH = 8U * Scale + 24U;
  }
  ItemGap   = (CardH * 4U) / 100U;

  ColBg     = MakeRgb (12, 16, 24);
  ColCard   = MakeRgb (22, 30, 44);
  ColBorder = MakeRgb (56, 139, 253);
  ColTitle  = MakeRgb (240, 246, 252);
  ColSub    = MakeRgb (150, 170, 195);
  ColSelBg  = MakeRgb (35, 118, 235);
  ColSelFg  = MakeRgb (255, 255, 255);
  ColNormBg = MakeRgb (30, 40, 58);
  ColNormFg = MakeRgb (215, 226, 240);
  ColAccent = MakeRgb (90, 215, 255);

  /* Panel backdrop & border */
  FillRect (Gop, (CardX >= 4U) ? (CardX - 4U) : 0U, (CardY >= 4U) ? (CardY - 4U) : 0U,
            CardW + 8U, CardH + 8U, ColBorder);
  FillRect (Gop, CardX, CardY, CardW, CardH, ColCard);

  /* Header */
  DrawTextScaled (Gop, CardX + 48U, CardY + HeaderOff / 2U, Scale, ColTitle, ColCard,
                  Title);
  DrawTextScaled (Gop, CardX + 48U, CardY + HeaderOff / 2U + 8U * Scale + 20U, SubScale,
                  ColSub, ColCard, "VOL+/VOL- SELECT   POWER CONFIRM");
  FillRect (Gop, CardX + 40U, CardY + HeaderOff, CardW - 80U, 4U, ColBg);

  /* Menu items (3 clean production items) */
  for (Idx = 0; Idx < MENU_ITEM_COUNT; Idx++) {
    UINTN                          ItemY = CardY + ItemsTop + Idx * (ItemH + ItemGap);
    BOOLEAN                        IsSel = (Idx == Selected);
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bg    = IsSel ? ColSelBg : ColNormBg;
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fg    = IsSel ? ColSelFg : ColNormFg;

    FillRect (Gop, CardX + 40U, ItemY, CardW - 80U, ItemH, Bg);
    if (IsSel) {
      FillRect (Gop, CardX + 40U, ItemY, 14U, ItemH, ColAccent);
    }
    AsciiSPrint (Line, sizeof (Line), "%a %a", IsSel ? ">" : " ", Items[Idx]);
    DrawTextScaled (Gop, CardX + 76U, ItemY + (ItemH - 8U * Scale) / 2U, Scale, Fg, Bg, Line);
  }

  /* Footer / countdown */
  FillRect (Gop, CardX + 40U, CardY + FootOff - 60U, CardW - 80U, 4U, ColBg);
  if (StatusLine != NULL) {
    DrawTextScaled (Gop, CardX + 48U, CardY + FootOff - 20U, SubScale,
                    ColAccent, ColCard, StatusLine);
  } else if (AutoActive) {
    AsciiSPrint (Line, sizeof (Line), "AUTO BOOT WINDOWS 11 IN %uS...", (UINT32)RemainSec);
    DrawTextScaled (Gop, CardX + 48U, CardY + FootOff - 20U, SubScale,
                    ColAccent, ColCard, Line);
  } else {
    DrawTextScaled (Gop, CardX + 48U, CardY + FootOff - 20U, SubScale,
                    ColSub, ColCard, "COUNTDOWN PAUSED - PRESS POWER TO BOOT");
  }
}

STATIC
EFI_STATUS
LaunchFvApplication (
  IN EFI_GUID  *AppFileGuid
  )
{
  EFI_STATUS                         Status;
  EFI_HANDLE                         *FvHandles = NULL;
  UINTN                              FvCount    = 0;
  UINTN                              Idx;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;

  EfiInitializeFwVolDevicepathNode (&FileNode, AppFileGuid);

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiFirmwareVolume2ProtocolGuid, NULL, &FvCount, &FvHandles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Idx = 0; Idx < FvCount; Idx++) {
    EFI_FIRMWARE_VOLUME2_PROTOCOL  *Fv2 = NULL;
    VOID                           *SecBuf = NULL;
    UINTN                          SecSz   = 0;
    UINT32                         AuthSt  = 0;
    EFI_DEVICE_PATH_PROTOCOL       *FvDp;
    EFI_DEVICE_PATH_PROTOCOL       *AppDp;
    EFI_HANDLE                     ImgHandle = NULL;

    Status = gBS->HandleProtocol (FvHandles[Idx], &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv2);
    if (EFI_ERROR (Status) || (Fv2 == NULL)) {
      continue;
    }
    Status = Fv2->ReadSection (Fv2, AppFileGuid, EFI_SECTION_PE32, 0, &SecBuf, &SecSz, &AuthSt);
    if (EFI_ERROR (Status)) {
      continue;
    }
    if (SecBuf != NULL) {
      FreePool (SecBuf);
    }

    FvDp = DevicePathFromHandle (FvHandles[Idx]);
    if (FvDp == NULL) {
      continue;
    }
    AppDp = AppendDevicePathNode (FvDp, (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
    if (AppDp == NULL) {
      continue;
    }
    Status = gBS->LoadImage (TRUE, gImageHandle, AppDp, NULL, 0, &ImgHandle);
    FreePool (AppDp);
    if (EFI_ERROR (Status)) {
      FreePool (FvHandles);
      return Status;
    }
    Status = gBS->StartImage (ImgHandle, NULL, NULL);
    FreePool (FvHandles);
    return Status;
  }

  FreePool (FvHandles);
  return EFI_NOT_FOUND;
}

STATIC
VOID
RunO1MultiBootMenu (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop = NULL;
  EFI_INPUT_KEY                 Key;
  UINTN                         Selected     = 0U;
  BOOLEAN                       AutoActive   = TRUE;
  UINTN                         RemainTicks  = MENU_AUTO_SECONDS * MENU_TICKS_PER_SEC;
  UINTN                         LastShownSec = MENU_AUTO_SECONDS;
  BOOLEAN                       NeedRedraw   = TRUE;
  BOOLEAN                       ClearedBg    = FALSE;
  CHAR8                         LoadingLine[48];

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL)) {
    return;
  }

  /* Ensure USB storage & ConIn devices are bound when UEFI USB boot is enabled */
  if (FixedPcdGetBool (PcdO1EnableUefiUsbBoot)) {
    EfiBootManagerConnectAll ();
  }
  /* Ensure ConIn devices (PMIC keys + USB keyboard) are bound even when PcdConInConnectOnDemand=TRUE */
  (VOID)EfiBootManagerConnectConsoleVariable (ConIn);
  FeedWatchdog ();

  /* Drain any stale key press before showing the selector */
  while (PollAnyKeyStroke (&Key)) {
  }

  while (TRUE) {
    FeedWatchdog ();
    if (!ClearedBg) {
      FillRect (
        Gop,
        0,
        0,
        Gop->Mode->Info->HorizontalResolution,
        Gop->Mode->Info->VerticalResolution,
        MakeRgb (12, 16, 24)
        );
      ClearedBg = TRUE;
    }

    if (NeedRedraw) {
      UINTN  Sec = (RemainTicks + MENU_TICKS_PER_SEC - 1U) / MENU_TICKS_PER_SEC;
      if (Sec == 0) {
        Sec = 1;
      }
      DrawMenuScreen (Gop, Selected, AutoActive, Sec, NULL);
      LastShownSec = Sec;
      NeedRedraw   = FALSE;
    }

    if (PollAnyKeyStroke (&Key)) {
      if ((Key.ScanCode == SCAN_UP) || (Key.UnicodeChar == L'k') || (Key.UnicodeChar == L'w')) {
        AutoActive = FALSE;
        Selected   = (Selected == 0) ? (MENU_ITEM_COUNT - 1U) : (Selected - 1U);
        NeedRedraw = TRUE;
        continue;
      }
      if ((Key.ScanCode == SCAN_DOWN) || (Key.UnicodeChar == L'j') || (Key.UnicodeChar == L's')) {
        AutoActive = FALSE;
        Selected   = (Selected + 1U) % MENU_ITEM_COUNT;
        NeedRedraw = TRUE;
        continue;
      }
      if ((Key.UnicodeChar >= L'1') && (Key.UnicodeChar <= L'3')) {
        Selected   = (UINTN)(Key.UnicodeChar - L'1');
        AutoActive = FALSE;
        Key.UnicodeChar = CHAR_CARRIAGE_RETURN;
      }
      if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) || (Key.UnicodeChar == CHAR_LINEFEED) || (Key.UnicodeChar == L' ')) {
        if (Selected == 0) {
          DrawMenuScreen (Gop, Selected, FALSE, 0, "BOOTING WINDOWS 11 ARM64...");
          gBS->Stall (200000);
          FillRect (Gop, 0, 0, Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution, MakeRgb (0, 0, 0));
          (VOID)DisplayBootGraphic (BG_SYSTEM_LOGO);
          return;
        } else if (Selected == 1) {
          AsciiSPrint (
            LoadingLine,
            sizeof (LoadingLine),
            "LOADING ANDROID SLOT _%c...",
            MenuSlotLetterUpper ((CONST CHAR8 *)FixedPcdGetPtr (PcdO1AndroidSlotSuffix))
            );
          DrawMenuScreen (Gop, Selected, FALSE, 0, LoadingLine);
          gBS->Stall (150000);
          *(volatile UINT64 *)(UINTN)O1_ANDROID_MODE_ADDR = 0ULL;
          (VOID)LaunchFvApplication (&gO1AndroidBootFileGuid);
          /* Only reached if Android boot returned an error */
          AutoActive = FALSE;
          ClearedBg  = FALSE;
          NeedRedraw = TRUE;
          continue;
        } else if (Selected == 2) {
          DrawMenuScreen (Gop, Selected, FALSE, 0, "SHUTTING DOWN...");
          gBS->Stall (300000);
          gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
          CpuDeadLoop ();
        }
      }
    }

    gBS->Stall (MENU_POLL_US);
    if (AutoActive) {
      if (RemainTicks > 0) {
        RemainTicks--;
        UINTN  Sec = (RemainTicks + MENU_TICKS_PER_SEC - 1U) / MENU_TICKS_PER_SEC;
        if (Sec != LastShownSec && Sec > 0) {
          NeedRedraw = TRUE;
        }
      } else {
        /* Countdown expired -> default boot Windows 11 */
        DrawMenuScreen (Gop, 0, FALSE, 0, "BOOTING WINDOWS 11 ARM64...");
        gBS->Stall (150000);
        FillRect (Gop, 0, 0, Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution, MakeRgb (0, 0, 0));
        (VOID)DisplayBootGraphic (BG_SYSTEM_LOGO);
        return;
      }
    }
  }
}

EFI_HANDLE
EFIAPI
DeviceBootManagerBeforeConsole (
  OUT EFI_DEVICE_PATH_PROTOCOL  **DevicePath,
  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles
  )
{
  return NULL;
}

EFI_DEVICE_PATH_PROTOCOL **
EFIAPI
DeviceBootManagerAfterConsole (
  VOID
  )
{
  RunO1MultiBootMenu ();
  return NULL;
}

EFI_DEVICE_PATH_PROTOCOL **
EFIAPI
DeviceBootManagerOnDemandConInConnect (
  VOID
  )
{
  return NULL;
}

VOID
EFIAPI
DeviceBootManagerProcessBootCompletion (
  OUT EFI_BOOT_MANAGER_LOAD_OPTION  *BootOption
  )
{
}

EFI_STATUS
EFIAPI
DeviceBootManagerPriorityBoot (
  IN OUT EFI_BOOT_MANAGER_LOAD_OPTION  *BootOption
  )
{
  return EFI_SUCCESS;
}

VOID
EFIAPI
DeviceBootManagerUnableToBoot (
  VOID
  )
{
}

VOID
EFIAPI
DeviceBootManagerBdsEntry (
  VOID
  )
{
}
