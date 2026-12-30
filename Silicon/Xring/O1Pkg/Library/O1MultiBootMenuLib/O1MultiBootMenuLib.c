// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * O1MultiBootMenuLib.c — Xiaomi XRING O1 v4 Pure-Black OLED Multi-Boot Selector
 *
 * Layout (landscape 3200x2136 for jinghu/violin, native portrait 1440x3200 for dijun):
 *   - Top Hero    : XRING O1 chip emblem (left) + Device name & live hardware info (right)
 *   - Primary Row : OS cards (jinghu: Windows 11 / HyperOS / Linux / macOS;
 *                   violin & dijun: Windows 11 / HyperOS)
 *   - Action Row  : Dual pill capsules (Android Recovery | Power Off)
 *   - Bottom Bar  : Auto-boot countdown + glowing electric-blue progress bar + key hints
 *
 * Supports:
 *   - Dynamic RAM size readout via O1DynamicRam.h
 *   - Live active slot detection (Slot A / Slot B) with board PCD fallback
 *   - Unattended driver auto-test one-shot flags (\EFI\O1AutoTest\)
 *   - Watchdog feeding (0x0EC00C00C) and O1_SKIP_WIN_EBS_MAGIC (Android & macOS)
 *   - Zero floating-point / zero SIMD (pure integer anti-aliased rendering)
 */

#ifndef O1_MENU_HOST_TEST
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
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleTextIn.h>
#include <O1DynamicRam.h>
#else
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int8_t    INT8;
typedef int32_t   INT32;
typedef int64_t   INT64;
typedef size_t    UINTN;
typedef char      CHAR8;
typedef uint8_t   BOOLEAN;
#define TRUE      1
#define FALSE     0
#define STATIC    static
#define CONST     const
#define IN
#define OUT
#define OPTIONAL
#define VOID      void
typedef struct {
  UINT8  Blue;
  UINT8  Green;
  UINT8  Red;
  UINT8  Reserved;
} EFI_GRAPHICS_OUTPUT_BLT_PIXEL;
#define AllocatePool(sz)  malloc(sz)
#define FreePool(p)       free(p)
#define ZeroMem(p, sz)    memset((p), 0, (sz))
#define AsciiStrLen(s)    strlen(s)
#endif

#include "O1MultiBootMenuAssets.h"

#ifndef O1_MENU_HOST_TEST
extern EFI_GUID gO1AndroidBootFileGuid;
extern EFI_GUID gO1LinuxBootFileGuid;
extern EFI_GUID gUniXNUAppFileGuid;
#endif

#define MENU_AUTO_SECONDS      5U
#define MENU_POLL_US           50000U   /* 50 ms */
#define MENU_TICKS_PER_SEC     20U
#define MENU_TOTAL_TICKS       (MENU_AUTO_SECONDS * MENU_TICKS_PER_SEC)
#define O1_WDT_CRR_ADDR        0x0EC00C00CULL
#define O1_WDT_FEED_VAL        0x76U
#define O1_SKIP_WIN_EBS_ADDR   0x100480010ULL
#define O1_SKIP_WIN_MACOS_MAG  0x4F314D41434F5331ULL /* "O1MACOS1" */
#define O1_ANDROID_MODE_ADDR   0x100480018ULL
#define O1_ANDROID_MODE_REC    0x4F315245434F5652ULL /* "O1RECOVR" */

typedef enum {
  O1_ACT_WIN11 = 0,
  O1_ACT_HYPEROS,
  O1_ACT_LINUX,
  O1_ACT_MACOS,
  O1_ACT_RECOVERY,
  O1_ACT_POWEROFF
} O1_MENU_ACTION;

typedef struct {
  O1_MENU_ACTION        Action;
  CONST CHAR8           *Label;
  CONST O1_PAL_SPRITE   *Sprite;
} O1_OS_ITEM;

typedef struct {
  CONST CHAR8  *DeviceName;
  CONST CHAR8  *Codename;
  CONST CHAR8  *Sku;
  UINT32       RamGb;
  CHAR8        SlotChar;      /* 'A' or 'B' */
  BOOLEAN      ShowLinux;
  BOOLEAN      ShowMacOs;
} O1_MENU_CONFIG;

typedef struct {
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Buf;
  UINT32                         Width;
  UINT32                         Height;
} O1_FB;

/* =========================================================================
 * Pure-Integer Anti-Aliased Graphics Primitives
 * ========================================================================= */

STATIC
UINT32
ISqrt32 (
  IN UINT32  Val
  )
{
  UINT32  Res = 0U;
  UINT32  Bit = 1U << 30;

  while (Bit > Val) {
    Bit >>= 2;
  }
  while (Bit != 0U) {
    if (Val >= Res + Bit) {
      Val -= Res + Bit;
      Res  = (Res >> 1) + Bit;
    } else {
      Res >>= 1;
    }
    Bit >>= 2;
  }
  return Res;
}

STATIC
inline
VOID
BlendPixel (
  IN O1_FB   *Fb,
  IN INT32   X,
  IN INT32   Y,
  IN UINT8   R,
  IN UINT8   G,
  IN UINT8   B,
  IN UINT8   A
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Dst;
  UINT32                         Inv;

  if ((A == 0U) || (X < 0) || (Y < 0) || ((UINT32)X >= Fb->Width) || ((UINT32)Y >= Fb->Height)) {
    return;
  }
  Dst = &Fb->Buf[(UINTN)(UINT32)Y * (UINTN)Fb->Width + (UINTN)(UINT32)X];
  if (A == 255U) {
    Dst->Red      = R;
    Dst->Green    = G;
    Dst->Blue     = B;
    Dst->Reserved = 0U;
    return;
  }
  Inv        = 255U - (UINT32)A;
  Dst->Red   = (UINT8)(((UINT32)Dst->Red * Inv + (UINT32)R * (UINT32)A + 127U) / 255U);
  Dst->Green = (UINT8)(((UINT32)Dst->Green * Inv + (UINT32)G * (UINT32)A + 127U) / 255U);
  Dst->Blue  = (UINT8)(((UINT32)Dst->Blue * Inv + (UINT32)B * (UINT32)A + 127U) / 255U);
}

STATIC
inline
VOID
AddGlowPixel (
  IN O1_FB   *Fb,
  IN INT32   X,
  IN INT32   Y,
  IN UINT8   R,
  IN UINT8   G,
  IN UINT8   B,
  IN UINT8   A
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Dst;
  UINT32                         Nr;
  UINT32                         Ng;
  UINT32                         Nb;

  if ((A == 0U) || (X < 0) || (Y < 0) || ((UINT32)X >= Fb->Width) || ((UINT32)Y >= Fb->Height)) {
    return;
  }
  Dst = &Fb->Buf[(UINTN)(UINT32)Y * (UINTN)Fb->Width + (UINTN)(UINT32)X];
  Nr  = (UINT32)Dst->Red   + (((UINT32)R * (UINT32)A) >> 8);
  Ng  = (UINT32)Dst->Green + (((UINT32)G * (UINT32)A) >> 8);
  Nb  = (UINT32)Dst->Blue  + (((UINT32)B * (UINT32)A) >> 8);
  Dst->Red   = (Nr > 255U) ? 255U : (UINT8)Nr;
  Dst->Green = (Ng > 255U) ? 255U : (UINT8)Ng;
  Dst->Blue  = (Nb > 255U) ? 255U : (UINT8)Nb;
}

/*
 * Signed distance (in 1/16th pixel units) from point (Px, Py) to rounded box
 * [Rx, Rx + Rw) x [Ry, Ry + Rh) with corner radius Rad.
 *   <= 0  : inside box
 *   >  0  : outside box
 */
STATIC
inline
INT32
RoundedBoxSdf16 (
  IN INT32  Px,
  IN INT32  Py,
  IN INT32  Rx,
  IN INT32  Ry,
  IN INT32  Rw,
  IN INT32  Rh,
  IN INT32  Rad
  )
{
  INT32  Cx;
  INT32  Cy;
  INT32  HalfW;
  INT32  HalfH;
  INT32  Qx;
  INT32  Qy;
  INT32  Ax;
  INT32  Ay;

  if (Rad * 2 > Rw) {
    Rad = Rw / 2;
  }
  if (Rad * 2 > Rh) {
    Rad = Rh / 2;
  }

  /* Work in 2x coordinates to avoid half-pixel bias */
  Cx    = Rx * 2 + Rw;
  Cy    = Ry * 2 + Rh;
  HalfW = Rw - Rad * 2;
  HalfH = Rh - Rad * 2;

  Ax = (Px * 2 + 1) - Cx;
  if (Ax < 0) {
    Ax = -Ax;
  }
  Ay = (Py * 2 + 1) - Cy;
  if (Ay < 0) {
    Ay = -Ay;
  }

  Qx = Ax - HalfW;
  Qy = Ay - HalfH;

  if ((Qx > 0) && (Qy > 0)) {
    /* Scale by 8 -> 1/16th px since Ax/Ay are already 2x px */
    UINT32  Dx   = (UINT32)Qx * 8U;
    UINT32  Dy   = (UINT32)Qy * 8U;
    UINT32  Dist = ISqrt32 (Dx * Dx + Dy * Dy);
    return (INT32)Dist - (Rad * 16);
  }
  return ((Qx > Qy) ? Qx : Qy) * 8 - (Rad * 16);
}

STATIC
VOID
DrawRoundedPanel (
  IN O1_FB    *Fb,
  IN INT32    X,
  IN INT32    Y,
  IN INT32    W,
  IN INT32    H,
  IN INT32    Rad,
  IN INT32    BorderPx,
  IN INT32    GlowPx,
  IN UINT8    TopR,
  IN UINT8    TopG,
  IN UINT8    TopB,
  IN UINT8    BotR,
  IN UINT8    BotG,
  IN UINT8    BotB,
  IN UINT8    BrdR,
  IN UINT8    BrdG,
  IN UINT8    BrdB,
  IN BOOLEAN  HasGlow
  )
{
  INT32  Pad = HasGlow ? (GlowPx + 2) : 2;
  INT32  Y0  = Y - Pad;
  INT32  Y1  = Y + H + Pad;
  INT32  X0  = X - Pad;
  INT32  X1  = X + W + Pad;
  INT32  Px;
  INT32  Py;
  INT32  Brd16  = BorderPx * 16;
  INT32  Glow16 = GlowPx * 16;

  if (X0 < 0) { X0 = 0; }
  if (Y0 < 0) { Y0 = 0; }
  if (X1 > (INT32)Fb->Width)  { X1 = (INT32)Fb->Width; }
  if (Y1 > (INT32)Fb->Height) { Y1 = (INT32)Fb->Height; }

  for (Py = Y0; Py < Y1; Py++) {
    INT32  Ty = Py - Y;
    UINT8  Fr;
    UINT8  Fg;
    UINT8  FbCol;

    if (Ty < 0) { Ty = 0; }
    if (Ty > H) { Ty = H; }
    Fr    = (UINT8)((INT32)TopR + (((INT32)BotR - (INT32)TopR) * Ty) / (H > 0 ? H : 1));
    Fg    = (UINT8)((INT32)TopG + (((INT32)BotG - (INT32)TopG) * Ty) / (H > 0 ? H : 1));
    FbCol = (UINT8)((INT32)TopB + (((INT32)BotB - (INT32)TopB) * Ty) / (H > 0 ? H : 1));

    for (Px = X0; Px < X1; Px++) {
      INT32  D = RoundedBoxSdf16 (Px, Py, X, Y, W, H, Rad);

      if (D <= -Brd16 - 8) {
        /* Strictly inside fill */
        BlendPixel (Fb, Px, Py, Fr, Fg, FbCol, 255U);
      } else if (D <= 8) {
        /* Border + inner/outer AA transition */
        UINT32  OuterCov = (D <= -8) ? 255U : (UINT32)((8 - D) * 255 / 16);
        if (D < -Brd16 + 8) {
          /* Blend fill -> border */
          UINT32  BrdCov = (UINT32)((D - (-Brd16 - 8)) * 255 / 16);
          UINT8   Mr     = (UINT8)(((UINT32)Fr * (255U - BrdCov) + (UINT32)BrdR * BrdCov) / 255U);
          UINT8   Mg     = (UINT8)(((UINT32)Fg * (255U - BrdCov) + (UINT32)BrdG * BrdCov) / 255U);
          UINT8   Mb     = (UINT8)(((UINT32)FbCol * (255U - BrdCov) + (UINT32)BrdB * BrdCov) / 255U);
          BlendPixel (Fb, Px, Py, Mr, Mg, Mb, (UINT8)OuterCov);
        } else {
          BlendPixel (Fb, Px, Py, BrdR, BrdG, BrdB, (UINT8)OuterCov);
        }
      } else if (HasGlow && (D < Glow16)) {
        /* Smooth quadratic electric-blue outer halo */
        UINT32  Rem = (UINT32)(Glow16 - D);
        UINT32  G16 = (Rem * 255U) / (UINT32)Glow16;
        UINT32  Int = (G16 * G16 * 150U) / (255U * 255U);
        if (Int > 0U) {
          AddGlowPixel (Fb, Px, Py, 32U, 128U, 255U, (UINT8)Int);
        }
      }
    }
  }
}

STATIC
VOID
DrawFilledCircle (
  IN O1_FB  *Fb,
  IN INT32  Cx,
  IN INT32  Cy,
  IN INT32  Rad,
  IN UINT8  R,
  IN UINT8  G,
  IN UINT8  B
  )
{
  INT32  X0 = Cx - Rad - 2;
  INT32  X1 = Cx + Rad + 2;
  INT32  Y0 = Cy - Rad - 2;
  INT32  Y1 = Cy + Rad + 2;
  INT32  Px;
  INT32  Py;
  INT32  Rad16 = Rad * 16;

  if (X0 < 0) { X0 = 0; }
  if (Y0 < 0) { Y0 = 0; }
  if (X1 > (INT32)Fb->Width)  { X1 = (INT32)Fb->Width; }
  if (Y1 > (INT32)Fb->Height) { Y1 = (INT32)Fb->Height; }

  for (Py = Y0; Py < Y1; Py++) {
    INT32  Dy = (Py - Cy) * 16;
    for (Px = X0; Px < X1; Px++) {
      INT32   Dx   = (Px - Cx) * 16;
      UINT32  Dist = ISqrt32 ((UINT32)(Dx * Dx + Dy * Dy));
      INT32   Sdf  = (INT32)Dist - Rad16;
      if (Sdf <= -8) {
        BlendPixel (Fb, Px, Py, R, G, B, 255U);
      } else if (Sdf < 8) {
        UINT32  Cov = (UINT32)((8 - Sdf) * 255 / 16);
        BlendPixel (Fb, Px, Py, R, G, B, (UINT8)Cov);
      }
    }
  }
}

STATIC
VOID
DrawPalSpriteScaled (
  IN O1_FB                *Fb,
  IN CONST O1_PAL_SPRITE  *Spr,
  IN INT32                DstX,
  IN INT32                DstY,
  IN INT32                DstW,
  IN INT32                DstH
  )
{
  UINT32  *Raw;
  UINT32  Total;
  UINT32  OutIdx;
  UINT32  RleIdx;
  INT32   Dy;
  INT32   Dx;
  UINT32  Sw;
  UINT32  Sh;

  if ((Spr == NULL) || (DstW <= 0) || (DstH <= 0)) {
    return;
  }

  Sw    = Spr->Width;
  Sh    = Spr->Height;
  Total = Sw * Sh;
  Raw   = AllocatePool ((UINTN)Total * sizeof (UINT32));
  if (Raw == NULL) {
    return;
  }

  OutIdx = 0U;
  for (RleIdx = 0U; (RleIdx + 1U < Spr->RleLen) && (OutIdx < Total); RleIdx += 2U) {
    UINT8   Cnt = Spr->Rle[RleIdx];
    UINT8   Idx = Spr->Rle[RleIdx + 1U];
    UINT32  Col = (Idx < Spr->PalCount) ? Spr->Palette[Idx] : 0U;
    while ((Cnt > 0U) && (OutIdx < Total)) {
      Raw[OutIdx++] = Col;
      Cnt--;
    }
  }
  while (OutIdx < Total) {
    Raw[OutIdx++] = 0U;
  }

  /* Bilinear upscaling/downscaling in 8.8 fixed-point */
  for (Dy = 0; Dy < DstH; Dy++) {
    INT32   Py = DstY + Dy;
    UINT32  SyQ8;
    UINT32  Sy0;
    UINT32  Sy1;
    UINT32  Fy;
    UINT32  Ify;

    if ((Py < 0) || ((UINT32)Py >= Fb->Height)) {
      continue;
    }
    SyQ8 = (DstH > 1) ? (((UINT32)Dy * ((Sh - 1U) << 8)) / (UINT32)(DstH - 1)) : 0U;
    Sy0  = SyQ8 >> 8;
    Sy1  = (Sy0 + 1U < Sh) ? (Sy0 + 1U) : Sy0;
    Fy   = SyQ8 & 0xFFU;
    Ify  = 256U - Fy;

    for (Dx = 0; Dx < DstW; Dx++) {
      INT32   Px = DstX + Dx;
      UINT32  SxQ8;
      UINT32  Sx0;
      UINT32  Sx1;
      UINT32  Fx;
      UINT32  Ifx;
      UINT32  P00;
      UINT32  P10;
      UINT32  P01;
      UINT32  P11;
      UINT32  W00;
      UINT32  W10;
      UINT32  W01;
      UINT32  W11;
      UINT32  A;
      UINT32  R;
      UINT32  G;
      UINT32  B;

      if ((Px < 0) || ((UINT32)Px >= Fb->Width)) {
        continue;
      }
      SxQ8 = (DstW > 1) ? (((UINT32)Dx * ((Sw - 1U) << 8)) / (UINT32)(DstW - 1)) : 0U;
      Sx0  = SxQ8 >> 8;
      Sx1  = (Sx0 + 1U < Sw) ? (Sx0 + 1U) : Sx0;
      Fx   = SxQ8 & 0xFFU;
      Ifx  = 256U - Fx;

      P00 = Raw[Sy0 * Sw + Sx0];
      P10 = Raw[Sy0 * Sw + Sx1];
      P01 = Raw[Sy1 * Sw + Sx0];
      P11 = Raw[Sy1 * Sw + Sx1];

      if (((P00 | P10 | P01 | P11) & 0xFF000000U) == 0U) {
        continue;
      }

      W00 = (Ifx * Ify) >> 8;
      W10 = (Fx  * Ify) >> 8;
      W01 = (Ifx * Fy)  >> 8;
      W11 = (Fx  * Fy)  >> 8;

      A = ((((P00 >> 24) & 0xFFU) * W00) +
           (((P10 >> 24) & 0xFFU) * W10) +
           (((P01 >> 24) & 0xFFU) * W01) +
           (((P11 >> 24) & 0xFFU) * W11)) >> 8;
      if (A == 0U) {
        continue;
      }
      R = ((((P00 >> 16) & 0xFFU) * W00) +
           (((P10 >> 16) & 0xFFU) * W10) +
           (((P01 >> 16) & 0xFFU) * W01) +
           (((P11 >> 16) & 0xFFU) * W11)) >> 8;
      G = ((((P00 >> 8)  & 0xFFU) * W00) +
           (((P10 >> 8)  & 0xFFU) * W10) +
           (((P01 >> 8)  & 0xFFU) * W01) +
           (((P11 >> 8)  & 0xFFU) * W11)) >> 8;
      B = (((P00         & 0xFFU) * W00) +
           ((P10         & 0xFFU) * W10) +
           ((P01         & 0xFFU) * W01) +
           ((P11         & 0xFFU) * W11)) >> 8;

      BlendPixel (Fb, Px, Py, (UINT8)R, (UINT8)G, (UINT8)B, (UINT8)A);
    }
  }

  FreePool (Raw);
}

STATIC
inline
UINT8
SampleAlpha4 (
  IN CONST UINT8  *Data,
  IN UINT32       RowStrideBytes,
  IN UINT32       X,
  IN UINT32       Y
  )
{
  UINT8  Byte = Data[Y * RowStrideBytes + (X >> 1)];
  UINT8  Nib  = ((X & 1U) == 0U) ? (UINT8)(Byte >> 4) : (UINT8)(Byte & 0x0FU);
  return (UINT8)(Nib * 17U);
}

STATIC
VOID
DrawAlphaIconScaled (
  IN O1_FB                *Fb,
  IN CONST O1_ALPHA_ICON  *Icon,
  IN INT32                DstX,
  IN INT32                DstY,
  IN INT32                DstW,
  IN INT32                DstH,
  IN UINT8                R,
  IN UINT8                G,
  IN UINT8                B
  )
{
  UINT32  Sw;
  UINT32  Sh;
  UINT32  Stride;
  INT32   Dy;
  INT32   Dx;

  if ((Icon == NULL) || (DstW <= 0) || (DstH <= 0)) {
    return;
  }
  Sw     = Icon->Width;
  Sh     = Icon->Height;
  Stride = (Sw + 1U) >> 1;

  for (Dy = 0; Dy < DstH; Dy++) {
    INT32   Py   = DstY + Dy;
    UINT32  SyQ8 = (DstH > 1) ? (((UINT32)Dy * ((Sh - 1U) << 8)) / (UINT32)(DstH - 1)) : 0U;
    UINT32  Sy0  = SyQ8 >> 8;
    UINT32  Sy1  = (Sy0 + 1U < Sh) ? (Sy0 + 1U) : Sy0;
    UINT32  Fy   = SyQ8 & 0xFFU;
    UINT32  Ify  = 256U - Fy;

    if ((Py < 0) || ((UINT32)Py >= Fb->Height)) {
      continue;
    }
    for (Dx = 0; Dx < DstW; Dx++) {
      INT32   Px   = DstX + Dx;
      UINT32  SxQ8 = (DstW > 1) ? (((UINT32)Dx * ((Sw - 1U) << 8)) / (UINT32)(DstW - 1)) : 0U;
      UINT32  Sx0  = SxQ8 >> 8;
      UINT32  Sx1  = (Sx0 + 1U < Sw) ? (Sx0 + 1U) : Sx0;
      UINT32  Fx   = SxQ8 & 0xFFU;
      UINT32  Ifx  = 256U - Fx;
      UINT32  A00  = SampleAlpha4 (Icon->Alpha4, Stride, Sx0, Sy0);
      UINT32  A10  = SampleAlpha4 (Icon->Alpha4, Stride, Sx1, Sy0);
      UINT32  A01  = SampleAlpha4 (Icon->Alpha4, Stride, Sx0, Sy1);
      UINT32  A11  = SampleAlpha4 (Icon->Alpha4, Stride, Sx1, Sy1);
      UINT32  A    = ((A00 * Ifx * Ify) + (A10 * Fx * Ify) + (A01 * Ifx * Fy) + (A11 * Fx * Fy)) >> 16;

      if (A > 0U) {
        BlendPixel (Fb, Px, Py, R, G, B, (UINT8)A);
      }
    }
  }
}

STATIC
UINT32
FontGlyphIndex (
  IN UINT8  Ch
  )
{
  if ((Ch >= 32U) && (Ch <= 126U)) {
    return (UINT32)(Ch - 32U);
  }
  if ((Ch >= 1U) && (Ch <= 3U)) {
    return 95U + (UINT32)(Ch - 1U);
  }
  return 0U;
}

STATIC
INT32
MeasureTextQ8 (
  IN CONST O1_AA_FONT  *Font,
  IN UINT32            ScaleQ8,
  IN CONST CHAR8       *Text
  )
{
  UINT32  Sum = 0U;

  if ((Font == NULL) || (Text == NULL)) {
    return 0;
  }
  while (*Text != '\0') {
    UINT32  Idx = FontGlyphIndex ((UINT8)*Text++);
    if (Idx < Font->GlyphCount) {
      Sum += Font->Glyphs[Idx].Advance;
    }
  }
  return (INT32)((Sum * ScaleQ8 + 128U) >> 8);
}

/*
 * Draws proportional anti-aliased text where Y is the TOP of the line box
 * (baseline = Y + Font->Ascent * ScaleQ8 / 256).
 */
STATIC
VOID
DrawTextQ8 (
  IN O1_FB             *Fb,
  IN CONST O1_AA_FONT  *Font,
  IN INT32             X,
  IN INT32             Y,
  IN UINT32            ScaleQ8,
  IN UINT8             R,
  IN UINT8             G,
  IN UINT8             B,
  IN CONST CHAR8       *Text
  )
{
  INT32  PenX;
  INT32  BaseY;

  if ((Font == NULL) || (Text == NULL) || (ScaleQ8 == 0U)) {
    return;
  }

  PenX  = X << 8;
  BaseY = Y + (INT32)(((UINT32)Font->Ascent * ScaleQ8 + 128U) >> 8);

  while (*Text != '\0') {
    UINT32               Idx = FontGlyphIndex ((UINT8)*Text++);
    CONST O1_FONT_GLYPH  *Gl;
    INT32                DstW;
    INT32                DstH;
    INT32                DstX;
    INT32                DstY;
    UINT32               Stride;
    CONST UINT8          *GData;
    INT32                Dy;
    INT32                Dx;

    if (Idx >= Font->GlyphCount) {
      continue;
    }
    Gl = &Font->Glyphs[Idx];
    if ((Gl->Width > 0U) && (Gl->Height > 0U)) {
      DstW   = (INT32)(((UINT32)Gl->Width  * ScaleQ8 + 128U) >> 8);
      DstH   = (INT32)(((UINT32)Gl->Height * ScaleQ8 + 128U) >> 8);
      DstX   = (PenX + (INT32)Gl->BearingX * (INT32)ScaleQ8 + 128) >> 8;
      DstY   = BaseY + (((INT32)Gl->BearingY * (INT32)ScaleQ8) >> 8);
      Stride = ((UINT32)Gl->Width + 1U) >> 1;
      GData  = Font->Data + Gl->DataOffset;

      if (DstW < 1) { DstW = 1; }
      if (DstH < 1) { DstH = 1; }

      for (Dy = 0; Dy < DstH; Dy++) {
        INT32   Py   = DstY + Dy;
        UINT32  SyQ8 = (DstH > 1) ? (((UINT32)Dy * (((UINT32)Gl->Height - 1U) << 8)) / (UINT32)(DstH - 1)) : 0U;
        UINT32  Sy0  = SyQ8 >> 8;
        UINT32  Sy1  = (Sy0 + 1U < Gl->Height) ? (Sy0 + 1U) : Sy0;
        UINT32  Fy   = SyQ8 & 0xFFU;
        UINT32  Ify  = 256U - Fy;

        if ((Py < 0) || ((UINT32)Py >= Fb->Height)) {
          continue;
        }
        for (Dx = 0; Dx < DstW; Dx++) {
          INT32   Px   = DstX + Dx;
          UINT32  SxQ8 = (DstW > 1) ? (((UINT32)Dx * (((UINT32)Gl->Width - 1U) << 8)) / (UINT32)(DstW - 1)) : 0U;
          UINT32  Sx0  = SxQ8 >> 8;
          UINT32  Sx1  = (Sx0 + 1U < Gl->Width) ? (Sx0 + 1U) : Sx0;
          UINT32  Fx   = SxQ8 & 0xFFU;
          UINT32  Ifx  = 256U - Fx;
          UINT32  A00  = SampleAlpha4 (GData, Stride, Sx0, Sy0);
          UINT32  A10  = SampleAlpha4 (GData, Stride, Sx1, Sy0);
          UINT32  A01  = SampleAlpha4 (GData, Stride, Sx0, Sy1);
          UINT32  A11  = SampleAlpha4 (GData, Stride, Sx1, Sy1);
          UINT32  A    = ((A00 * Ifx * Ify) + (A10 * Fx * Ify) + (A01 * Ifx * Fy) + (A11 * Fx * Fy)) >> 16;

          if (A > 0U) {
            BlendPixel (Fb, Px, Py, R, G, B, (UINT8)A);
          }
        }
      }
    }
    PenX += (INT32)((UINT32)Gl->Advance * ScaleQ8);
  }
}

STATIC
VOID
DrawProgressBar (
  IN O1_FB   *Fb,
  IN INT32   X,
  IN INT32   Y,
  IN INT32   W,
  IN INT32   H,
  IN UINT32  FillPermille   /* 0..1000 */
  )
{
  INT32  Rad   = (H > 2) ? (H / 2) : 1;
  INT32  FillW = (INT32)(((UINT64)W * (UINT64)FillPermille) / 1000ULL);
  INT32  Glow  = (H * 3) / 2;
  INT32  Py;
  INT32  Px;
  INT32  Glow16;

  if (Glow < 8) {
    Glow = 8;
  }
  Glow16 = Glow * 16;

  /* Background track */
  DrawRoundedPanel (
    Fb,
    X,
    Y,
    W,
    H,
    Rad,
    1,
    0,
    24U, 30U, 42U,
    20U, 25U, 36U,
    36U, 46U, 64U,
    FALSE
    );

  if (FillW < H) {
    if (FillPermille == 0U) {
      return;
    }
    FillW = H;
  }
  if (FillW > W) {
    FillW = W;
  }

  /* Glowing electric-blue filled segment */
  for (Py = Y - Glow; Py < Y + H + Glow; Py++) {
    if ((Py < 0) || ((UINT32)Py >= Fb->Height)) {
      continue;
    }
    for (Px = X - Glow; Px < X + FillW + Glow; Px++) {
      INT32  D;
      if ((Px < 0) || ((UINT32)Px >= Fb->Width)) {
        continue;
      }
      D = RoundedBoxSdf16 (Px, Py, X, Y, FillW, H, Rad);
      if (D <= 8) {
        UINT32  Cov = (D <= -8) ? 255U : (UINT32)((8 - D) * 255 / 16);
        /* Bright cyan-blue highlight near leading edge, rich electric blue left */
        INT32   Tx  = Px - X;
        UINT32  T   = (FillW > 0 && Tx > 0) ? (UINT32)((Tx * 255) / FillW) : 0U;
        UINT8   R   = (UINT8)(36U + (T * 52U) / 255U);
        UINT8   G   = (UINT8)(132U + (T * 78U) / 255U);
        UINT8   B   = 255U;
        BlendPixel (Fb, Px, Py, R, G, B, (UINT8)Cov);
      } else if (D < Glow16) {
        UINT32  Rem = (UINT32)(Glow16 - D);
        UINT32  G16 = (Rem * 255U) / (UINT32)Glow16;
        UINT32  Int = (G16 * G16 * 145U) / (255U * 255U);
        if (Int > 0U) {
          AddGlowPixel (Fb, Px, Py, 28U, 130U, 255U, (UINT8)Int);
        }
      }
    }
  }
}

/* =========================================================================
 * Complete v4 OLED Frame Renderer (Shared by UEFI & Host Preview Harness)
 * ========================================================================= */

STATIC
UINTN
BuildOsItemList (
  IN  CONST O1_MENU_CONFIG  *Cfg,
  OUT O1_OS_ITEM            Items[4]
  )
{
  UINTN  Cnt = 0U;

  Items[Cnt].Action = O1_ACT_WIN11;
  Items[Cnt].Label  = "Windows 11";
  Items[Cnt].Sprite = &mSpriteWin11;
  Cnt++;

  Items[Cnt].Action = O1_ACT_HYPEROS;
  Items[Cnt].Label  = "HyperOS";
  Items[Cnt].Sprite = &mSpriteHyperOs;
  Cnt++;

  if (Cfg->ShowLinux) {
    Items[Cnt].Action = O1_ACT_LINUX;
    Items[Cnt].Label  = "Linux";
    Items[Cnt].Sprite = &mSpriteLinux;
    Cnt++;
  }

  if (Cfg->ShowMacOs) {
    Items[Cnt].Action = O1_ACT_MACOS;
    Items[Cnt].Label  = "macOS";
    Items[Cnt].Sprite = &mSpriteMacOs;
    Cnt++;
  }

  return Cnt;
}

STATIC
VOID
O1MenuRenderToBuffer (
  IN O1_FB                  *Fb,
  IN CONST O1_MENU_CONFIG   *Cfg,
  IN UINTN                  Selected,
  IN UINTN                  DefaultIdx,
  IN BOOLEAN                AutoActive,
  IN UINT32                 RemainSec,
  IN UINT32                 ProgressPermille,
  IN CONST CHAR8            *StatusLine OPTIONAL
  )
{
  O1_OS_ITEM  OsItems[4];
  UINTN       OsCount;
  UINTN       Idx;
  INT32       W;
  INT32       H;
  BOOLEAN     IsPortrait;
  UINT32      U;          /* Layout unit in Q8 (256 = 1.0x reference) */

  /* Hero geometry */
  INT32       ChipW;
  INT32       ChipH;
  INT32       HeroGap;
  UINT32      TitleQ8;
  UINT32      Meta1Q8;
  UINT32      Meta2Q8;
  UINT32      BadgeQ8;
  UINT32      BadgeUiQ8;
  INT32       BadgeGap;
  INT32       BadgePadX;
  INT32       BadgePadY;
  INT32       BadgeW1;
  INT32       BadgeW2;
  INT32       BadgeW;
  INT32       BadgeH;
  CHAR8       Info1[96];
  CHAR8       Info2[128];
  INT32       TextColW;
  INT32       WTitle;
  INT32       WInfo1;
  INT32       WInfo1Line;
  INT32       WInfo2;
  INT32       HeroTotalW;
  INT32       HeroX;
  INT32       HeroY;
  INT32       TextX;
  INT32       TextBlockH;
  INT32       TextY;

  /* OS cards geometry */
  INT32       CardSz;
  INT32       CardGap;
  INT32       CardRad;
  INT32       CardBrd;
  INT32       CardGlow;
  INT32       CardsTotalW;
  INT32       CardsX;
  INT32       CardsY;
  UINT32      CardLabelQ8;

  /* Utility dual pills geometry */
  INT32       PillH;
  INT32       PillGap;
  INT32       Pill1W;
  INT32       Pill2W;
  INT32       PillsTotalW;
  INT32       PillsX;
  INT32       PillsY;
  INT32       PillIconSz;
  UINT32      PillTextQ8;

  /* Countdown area geometry */
  INT32       StatusY;
  INT32       BarW;
  INT32       BarH;
  INT32       BarX;
  INT32       BarY;
  INT32       HintY;
  UINT32      StatusQ8;
  UINT32      HintQ8;
  CHAR8       FootBuf[128];
  CONST CHAR8 *FootStr;

  if ((Fb == NULL) || (Fb->Buf == NULL) || (Cfg == NULL)) {
    return;
  }

  W          = (INT32)Fb->Width;
  H          = (INT32)Fb->Height;
  IsPortrait = (H > W) ? TRUE : FALSE;
  OsCount    = BuildOsItemList (Cfg, OsItems);

  /* Pure OLED Pitch-Black #000000 canvas */
  ZeroMem (Fb->Buf, (UINTN)Fb->Width * (UINTN)Fb->Height * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));

  if (!IsPortrait) {
    /* Landscape reference: 1448 x 1086 */
    UINT32  Uw = ((UINT32)W * 256U) / 1448U;
    UINT32  Uh = ((UINT32)H * 256U) / 1086U;
    U = (Uw < Uh) ? Uw : Uh;
  } else {
    /* Portrait reference: 940 x 1672 (also fits 1440 x 3200 cleanly) */
    UINT32  Uw = ((UINT32)W * 256U) / 940U;
    UINT32  Uh = ((UINT32)H * 256U) / 1672U;
    U = (Uw < Uh) ? Uw : Uh;
  }
  if (U < 128U) {
    U = 128U;
  }

  /* ---- 1. Format device metadata strings ---- */
  if (!IsPortrait) {
#ifndef O1_MENU_HOST_TEST
    AsciiSPrint (
      Info1,
      sizeof (Info1),
      "%a " O1_CH_MIDDOT " %a",
      Cfg->Codename,
      Cfg->Sku
      );
    AsciiSPrint (
      Info2,
      sizeof (Info2),
      "XRING O1 " O1_CH_MIDDOT " %u GB RAM " O1_CH_MIDDOT " %u" O1_CH_TIMES "%u " O1_CH_MIDDOT " Slot %c " O1_CH_MIDDOT " UEFI",
      Cfg->RamGb,
      (UINT32)W,
      (UINT32)H,
      Cfg->SlotChar
      );
#else
    snprintf (Info1, sizeof (Info1), "%s " O1_CH_MIDDOT " %s", Cfg->Codename, Cfg->Sku);
    snprintf (Info2, sizeof (Info2), "XRING O1 " O1_CH_MIDDOT " %u GB RAM " O1_CH_MIDDOT " %u" O1_CH_TIMES "%u " O1_CH_MIDDOT " Slot %c " O1_CH_MIDDOT " UEFI",
              Cfg->RamGb, (UINT32)W, (UINT32)H, Cfg->SlotChar);
#endif
  } else {
#ifndef O1_MENU_HOST_TEST
    AsciiSPrint (
      Info1,
      sizeof (Info1),
      "%a " O1_CH_MIDDOT " %a " O1_CH_MIDDOT " Slot %c",
      Cfg->Codename,
      Cfg->Sku,
      Cfg->SlotChar
      );
    AsciiSPrint (
      Info2,
      sizeof (Info2),
      "XRING O1 " O1_CH_MIDDOT " %u GB RAM " O1_CH_MIDDOT " %u" O1_CH_TIMES "%u " O1_CH_MIDDOT " UEFI",
      Cfg->RamGb,
      (UINT32)W,
      (UINT32)H
      );
#else
    snprintf (Info1, sizeof (Info1), "%s " O1_CH_MIDDOT " %s " O1_CH_MIDDOT " Slot %c", Cfg->Codename, Cfg->Sku, Cfg->SlotChar);
    snprintf (Info2, sizeof (Info2), "XRING O1 " O1_CH_MIDDOT " %u GB RAM " O1_CH_MIDDOT " %u" O1_CH_TIMES "%u " O1_CH_MIDDOT " UEFI",
              Cfg->RamGb, (UINT32)W, (UINT32)H);
#endif
  }

  /* ---- 2. Top Hero: Left XRING O1 chip + Right Device Name & Metadata ---- */
  if (!IsPortrait) {
    ChipW     = (INT32)((268U * U) >> 8);
    ChipH     = (INT32)((290U * U) >> 8);
    HeroGap   = (INT32)((56U * U) >> 8);
    TitleQ8   = (U * 102U) / 100U;
    Meta1Q8   = (U * 96U)  / 100U;
    Meta2Q8   = (U * 98U)  / 100U;
    BadgeGap  = (INT32)((18U * U) >> 8);
    BadgePadX = (INT32)((15U * U) >> 8);
    BadgePadY = (INT32)((5U  * U) >> 8);
    HeroY     = (H * 7) / 100;
  } else {
    ChipW     = (INT32)((238U * U) >> 8);
    ChipH     = (INT32)((258U * U) >> 8);
    HeroGap   = (INT32)((36U * U) >> 8);
    TitleQ8   = (U * 82U)  / 100U;
    Meta1Q8   = (U * 76U)  / 100U;
    Meta2Q8   = (U * 82U)  / 100U;
    BadgeGap  = (INT32)((12U * U) >> 8);
    BadgePadX = (INT32)((12U * U) >> 8);
    BadgePadY = (INT32)((4U  * U) >> 8);
    HeroY     = (H * 14) / 100;
  }

  BadgeQ8    = (Meta1Q8 * 92U) / 100U;
  BadgeUiQ8  = (BadgeQ8 * (UINT32)mFontMeta.Ascent) / (UINT32)mFontUi.Ascent;
  BadgeW1    = MeasureTextQ8 (&mFontMeta, BadgeQ8,   "by ");
  BadgeW2    = MeasureTextQ8 (&mFontUi,   BadgeUiQ8, "@ayyy");
  BadgeW     = BadgePadX * 2 + BadgeW1 + BadgeW2;
  BadgeH     = (INT32)(((UINT32)mFontMeta.LineHeight * BadgeQ8) >> 8) + BadgePadY * 2;

  WTitle     = MeasureTextQ8 (&mFontTitle, TitleQ8, Cfg->DeviceName);
  WInfo1     = MeasureTextQ8 (&mFontUi, Meta1Q8, Info1);
  WInfo1Line = WInfo1 + BadgeGap + BadgeW;
  WInfo2     = MeasureTextQ8 (&mFontMeta, Meta2Q8, Info2);
  TextColW   = WTitle;
  if (WInfo1Line > TextColW) { TextColW = WInfo1Line; }
  if (WInfo2 > TextColW) { TextColW = WInfo2; }

  HeroTotalW = ChipW + HeroGap + TextColW;
  /* Prevent overflow on very narrow screens */
  if (HeroTotalW > (W * 92) / 100) {
    INT32  Shrink = ((W * 92) / 100) * 256 / HeroTotalW;
    TitleQ8    = (TitleQ8 * (UINT32)Shrink) >> 8;
    Meta1Q8    = (Meta1Q8 * (UINT32)Shrink) >> 8;
    Meta2Q8    = (Meta2Q8 * (UINT32)Shrink) >> 8;
    BadgeQ8    = (Meta1Q8 * 92U) / 100U;
    BadgeUiQ8  = (BadgeQ8 * (UINT32)mFontMeta.Ascent) / (UINT32)mFontUi.Ascent;
    BadgeGap   = (BadgeGap  * Shrink) >> 8;
    BadgePadX  = (BadgePadX * Shrink) >> 8;
    BadgePadY  = (BadgePadY * Shrink) >> 8;
    ChipW      = (ChipW   * Shrink) >> 8;
    ChipH      = (ChipH   * Shrink) >> 8;
    HeroGap    = (HeroGap * Shrink) >> 8;
    BadgeW1    = MeasureTextQ8 (&mFontMeta, BadgeQ8,   "by ");
    BadgeW2    = MeasureTextQ8 (&mFontUi,   BadgeUiQ8, "@ayyy");
    BadgeW     = BadgePadX * 2 + BadgeW1 + BadgeW2;
    BadgeH     = (INT32)(((UINT32)mFontMeta.LineHeight * BadgeQ8) >> 8) + BadgePadY * 2;
    WTitle     = MeasureTextQ8 (&mFontTitle, TitleQ8, Cfg->DeviceName);
    WInfo1     = MeasureTextQ8 (&mFontUi, Meta1Q8, Info1);
    WInfo1Line = WInfo1 + BadgeGap + BadgeW;
    WInfo2     = MeasureTextQ8 (&mFontMeta, Meta2Q8, Info2);
    TextColW   = WTitle;
    if (WInfo1Line > TextColW) { TextColW = WInfo1Line; }
    if (WInfo2 > TextColW) { TextColW = WInfo2; }
    HeroTotalW = ChipW + HeroGap + TextColW;
  }

  HeroX = (W - HeroTotalW) / 2;
  TextX = HeroX + ChipW + HeroGap;

  DrawPalSpriteScaled (Fb, &mSpriteChip, HeroX, HeroY, ChipW, ChipH);

  {
    INT32  LineTitleH = (INT32)(((UINT32)mFontTitle.LineHeight * TitleQ8) >> 8);
    INT32  LineInfo1H = (INT32)(((UINT32)mFontUi.LineHeight * Meta1Q8) >> 8);
    INT32  LineInfo2H = (INT32)(((UINT32)mFontMeta.LineHeight * Meta2Q8) >> 8);
    INT32  Gap1       = (INT32)((10U * U) >> 8);
    INT32  Gap2       = (INT32)((8U  * U) >> 8);
    INT32  Info1Y;
    INT32  BadgeX;
    INT32  BadgeY;
    INT32  BadgeTxtH;
    INT32  BadgeTxtY;
    INT32  BadgeBrd;

    TextBlockH = LineTitleH + Gap1 + LineInfo1H + Gap2 + LineInfo2H;
    TextY      = HeroY + (ChipH - TextBlockH) / 2;
    Info1Y     = TextY + LineTitleH + Gap1;

    DrawTextQ8 (Fb, &mFontTitle, TextX, TextY, TitleQ8, 248U, 250U, 255U, Cfg->DeviceName);
    DrawTextQ8 (Fb, &mFontUi,    TextX, Info1Y, Meta1Q8, 178U, 188U, 204U, Info1);

    /* Dual-tone author capsule badge beside device codename */
    BadgeX    = TextX + WInfo1 + BadgeGap;
    BadgeY    = Info1Y + (LineInfo1H - BadgeH) / 2;
    BadgeTxtH = (INT32)(((UINT32)mFontMeta.LineHeight * BadgeQ8) >> 8);
    BadgeTxtY = BadgeY + (BadgeH - BadgeTxtH) / 2 - (INT32)((2U * U) >> 8);
    BadgeBrd  = (INT32)((2U * U) >> 8);
    if (BadgeBrd < 2) { BadgeBrd = 2; }

    DrawRoundedPanel (
      Fb,
      BadgeX,
      BadgeY,
      BadgeW,
      BadgeH,
      BadgeH / 2,
      BadgeBrd,
      0,
      16U, 28U, 50U,   /* Deep blue-slate top */
      10U, 17U, 32U,   /* Deep blue-slate bottom */
      46U, 102U, 178U, /* Crisp electric-blue rim */
      FALSE
      );
    DrawTextQ8 (Fb, &mFontMeta, BadgeX + BadgePadX,           BadgeTxtY, BadgeQ8,   148U, 166U, 192U, "by ");
    DrawTextQ8 (Fb, &mFontUi,   BadgeX + BadgePadX + BadgeW1, BadgeTxtY, BadgeUiQ8, 108U, 184U, 255U, "@ayyy");

    DrawTextQ8 (Fb, &mFontMeta,  TextX, Info1Y + LineInfo1H + Gap2, Meta2Q8, 126U, 140U, 160U, Info2);
  }

  /* ---- 3. Primary OS Cards Row ---- */
  if (!IsPortrait) {
    CardSz      = (INT32)((216U * U) >> 8);
    CardGap     = (OsCount <= 2U) ? (INT32)((110U * U) >> 8) : (INT32)((62U * U) >> 8);
    CardRad     = (INT32)((32U  * U) >> 8);
    CardBrd     = (INT32)((4U   * U) >> 8);
    CardGlow    = (INT32)((24U  * U) >> 8);
    CardsY      = (H * 38) / 100;
    CardLabelQ8 = (U * 96U) / 100U;
  } else {
    CardSz      = (OsCount <= 2U) ? (INT32)((278U * U) >> 8) : (INT32)((236U * U) >> 8);
    CardGap     = (OsCount <= 2U) ? (INT32)((72U  * U) >> 8) : (INT32)((40U  * U) >> 8);
    CardRad     = (INT32)((38U  * U) >> 8);
    CardBrd     = (INT32)((4U   * U) >> 8);
    CardGlow    = (INT32)((24U  * U) >> 8);
    CardsY      = (H * 41) / 100;
    CardLabelQ8 = (U * 92U) / 100U;
  }
  if (CardBrd < 2) { CardBrd = 2; }
  if (CardGlow < 10) { CardGlow = 10; }

  CardsTotalW = (INT32)OsCount * CardSz + ((OsCount > 1U) ? ((INT32)(OsCount - 1U) * CardGap) : 0);
  CardsX      = (W - CardsTotalW) / 2;

  for (Idx = 0U; Idx < OsCount; Idx++) {
    INT32    Cx      = CardsX + (INT32)Idx * (CardSz + CardGap);
    BOOLEAN  IsSel   = (Selected == Idx);
    INT32    IconSz  = (CardSz * 62) / 100;
    INT32    IconX   = Cx + (CardSz - IconSz) / 2;
    INT32    IconY   = CardsY + (CardSz - IconSz) / 2;
    INT32    LblW    = MeasureTextQ8 (&mFontUi, CardLabelQ8, OsItems[Idx].Label);
    INT32    LblX    = Cx + (CardSz - LblW) / 2;
    INT32    LblY    = CardsY + CardSz + (INT32)((22U * U) >> 8);

    if (IsSel) {
      DrawRoundedPanel (
        Fb, Cx, CardsY, CardSz, CardSz, CardRad, CardBrd, CardGlow,
        20U, 36U, 64U,    /* Top fill */
        10U, 17U, 30U,    /* Bottom fill */
        62U, 152U, 255U,  /* Bright electric-blue border */
        TRUE
        );
    } else {
      DrawRoundedPanel (
        Fb, Cx, CardsY, CardSz, CardSz, CardRad, (CardBrd > 2) ? (CardBrd / 2) : 2, 0,
        22U, 26U, 34U,    /* Subtle dark slate top */
        10U, 12U, 17U,    /* Deep OLED charcoal bottom */
        46U, 54U, 68U,    /* Subtle crisp border */
        FALSE
        );
    }

    DrawPalSpriteScaled (Fb, OsItems[Idx].Sprite, IconX, IconY, IconSz, IconSz);

    /* Subtle "DEF" micro-pill badge in top-right corner of the default OS card */
    if (Idx == DefaultIdx) {
      CONST CHAR8  *DefTxt  = "DEF";
      UINT32       DefQ8    = (U * 52U) / 100U;
      INT32        DefTxtW  = MeasureTextQ8 (&mFontUi, DefQ8, DefTxt);
      INT32        DefTxtH  = (INT32)(((UINT32)mFontUi.LineHeight * DefQ8) >> 8);
      INT32        DefPadX  = (INT32)((8U * U) >> 8);
      INT32        DefPadY  = (INT32)((3U * U) >> 8);
      INT32        DefW     = DefTxtW + DefPadX * 2;
      INT32        DefH     = DefTxtH + DefPadY * 2;
      INT32        DefInset = (CardSz * 7) / 100;
      INT32        DefX     = Cx + CardSz - DefW - DefInset;
      INT32        DefY     = CardsY + DefInset;
      INT32        DefBrd   = (INT32)((2U * U) >> 8);
      if (DefBrd < 1) { DefBrd = 1; }

      DrawRoundedPanel (
        Fb, DefX, DefY, DefW, DefH, DefH / 2, DefBrd, 0,
        24U, 66U, 132U,
        16U, 44U, 92U,
        78U, 166U, 255U,
        FALSE
        );
      DrawTextQ8 (
        Fb,
        &mFontUi,
        DefX + DefPadX,
        DefY + (DefH - DefTxtH) / 2,
        DefQ8,
        228U, 242U, 255U,
        DefTxt
        );
    }

    DrawTextQ8 (
      Fb,
      &mFontUi,
      LblX,
      LblY,
      CardLabelQ8,
      IsSel ? 255U : 185U,
      IsSel ? 255U : 194U,
      IsSel ? 255U : 208U,
      OsItems[Idx].Label
      );

    /* Crisp white circle with dark right-arrow badge directly below selected OS label */
    if (IsSel) {
      INT32   BadgeR   = (INT32)((18U * U) >> 8);
      INT32   BadgeCx  = Cx + CardSz / 2;
      INT32   BadgeCy  = LblY + (INT32)(((UINT32)mFontUi.LineHeight * CardLabelQ8) >> 8) + BadgeR + (INT32)((8U * U) >> 8);
      UINT32  ArrQ8    = (U * 88U) / 100U;
      INT32   ArrW     = MeasureTextQ8 (&mFontMeta, ArrQ8, O1_CH_ARROW);
      INT32   ArrH     = (INT32)(((UINT32)mFontMeta.LineHeight * ArrQ8) >> 8);

      if (BadgeR < 10) { BadgeR = 10; }
      DrawFilledCircle (Fb, BadgeCx, BadgeCy, BadgeR, 246U, 248U, 255U);
      DrawTextQ8 (Fb, &mFontMeta, BadgeCx - ArrW / 2, BadgeCy - ArrH / 2 - (INT32)((2U * U) >> 8), ArrQ8, 8U, 12U, 20U, O1_CH_ARROW);
    }
  }

  /* ---- 4. Utility Dual Pill Capsules: [Android Recovery]  [Power Off] ---- */
  if (!IsPortrait) {
    PillH      = (INT32)((86U * U) >> 8);
    PillGap    = (INT32)((36U * U) >> 8);
    PillIconSz = (INT32)((34U * U) >> 8);
    PillTextQ8 = (U * 90U) / 100U;
    PillsY     = (H * 70) / 100;
  } else {
    PillH      = (INT32)((88U * U) >> 8);
    PillGap    = (INT32)((28U * U) >> 8);
    PillIconSz = (INT32)((34U * U) >> 8);
    PillTextQ8 = (U * 82U) / 100U;
    PillsY     = (H * 65) / 100;
  }

  {
    CONST CHAR8  *RecTxt  = "Android Recovery";
    CONST CHAR8  *PwrTxt  = "Power Off";
    INT32        IconPad  = (INT32)((14U * U) >> 8);
    INT32        SidePad  = (INT32)((42U * U) >> 8);
    INT32        RecTxtW  = MeasureTextQ8 (&mFontUi, PillTextQ8, RecTxt);
    INT32        PwrTxtW  = MeasureTextQ8 (&mFontUi, PillTextQ8, PwrTxt);
    INT32        TextH    = (INT32)(((UINT32)mFontUi.LineHeight * PillTextQ8) >> 8);
    BOOLEAN      SelRec   = (Selected == OsCount);
    BOOLEAN      SelPwr   = (Selected == OsCount + 1U);
    INT32        PillRad  = PillH / 2;
    INT32        PillBrd  = (CardBrd > 2) ? (CardBrd * 3 / 4) : 2;
    INT32        PillGlow = (INT32)((18U * U) >> 8);
    INT32        InnerW1;
    INT32        InnerW2;
    INT32        X1;
    INT32        X2;

    Pill1W = SidePad * 2 + PillIconSz + IconPad + RecTxtW;
    Pill2W = SidePad * 2 + PillIconSz + IconPad + PwrTxtW;
    if (Pill2W < (Pill1W * 76) / 100) {
      Pill2W = (Pill1W * 76) / 100;
    }

    PillsTotalW = Pill1W + PillGap + Pill2W;
    if (PillsTotalW > (W * 90) / 100) {
      SidePad     = (INT32)((24U * U) >> 8);
      Pill1W      = SidePad * 2 + PillIconSz + IconPad + RecTxtW;
      Pill2W      = SidePad * 2 + PillIconSz + IconPad + PwrTxtW;
      PillsTotalW = Pill1W + PillGap + Pill2W;
    }

    PillsX = (W - PillsTotalW) / 2;

    /* Left Capsule: Android Recovery */
    DrawRoundedPanel (
      Fb, PillsX, PillsY, Pill1W, PillH, PillRad,
      SelRec ? CardBrd : PillBrd,
      SelRec ? PillGlow : 0,
      SelRec ? 22U : 19U, SelRec ? 38U : 23U, SelRec ? 66U : 31U,
      SelRec ? 12U : 14U, SelRec ? 22U : 17U, SelRec ? 38U : 24U,
      SelRec ? 62U : 52U, SelRec ? 152U : 60U, SelRec ? 255U : 76U,
      SelRec
      );
    InnerW1 = PillIconSz + IconPad + RecTxtW;
    X1      = PillsX + (Pill1W - InnerW1) / 2;
    DrawAlphaIconScaled (
      Fb, &mIconWrench, X1, PillsY + (PillH - PillIconSz) / 2, PillIconSz, PillIconSz,
      SelRec ? 238U : 184U, SelRec ? 246U : 196U, SelRec ? 255U : 214U
      );
    DrawTextQ8 (
      Fb, &mFontUi, X1 + PillIconSz + IconPad, PillsY + (PillH - TextH) / 2, PillTextQ8,
      SelRec ? 255U : 214U, SelRec ? 255U : 222U, SelRec ? 255U : 236U,
      RecTxt
      );

    /* Right Capsule: Power Off */
    DrawRoundedPanel (
      Fb, PillsX + Pill1W + PillGap, PillsY, Pill2W, PillH, PillRad,
      SelPwr ? CardBrd : PillBrd,
      SelPwr ? PillGlow : 0,
      SelPwr ? 22U : 19U, SelPwr ? 38U : 23U, SelPwr ? 66U : 31U,
      SelPwr ? 12U : 14U, SelPwr ? 22U : 17U, SelPwr ? 38U : 24U,
      SelPwr ? 62U : 52U, SelPwr ? 152U : 60U, SelPwr ? 255U : 76U,
      SelPwr
      );
    InnerW2 = PillIconSz + IconPad + PwrTxtW;
    X2      = PillsX + Pill1W + PillGap + (Pill2W - InnerW2) / 2;
    DrawAlphaIconScaled (
      Fb, &mIconPower, X2, PillsY + (PillH - PillIconSz) / 2, PillIconSz, PillIconSz,
      SelPwr ? 238U : 184U, SelPwr ? 246U : 196U, SelPwr ? 255U : 214U
      );
    DrawTextQ8 (
      Fb, &mFontUi, X2 + PillIconSz + IconPad, PillsY + (PillH - TextH) / 2, PillTextQ8,
      SelPwr ? 255U : 214U, SelPwr ? 255U : 222U, SelPwr ? 255U : 236U,
      PwrTxt
      );
  }

  /* ---- 5. Bottom Auto-Boot Countdown + Progress Bar + Key Hints ---- */
  if (!IsPortrait) {
    StatusQ8 = (U * 98U) / 100U;
    HintQ8   = (U * 96U) / 100U;
    BarW     = (INT32)((880U * U) >> 8);
    BarH     = (INT32)((13U  * U) >> 8);
    StatusY  = (H * 83) / 100;
  } else {
    StatusQ8 = (U * 92U) / 100U;
    HintQ8   = (U * 92U) / 100U;
    BarW     = (INT32)((760U * U) >> 8);
    BarH     = (INT32)((14U  * U) >> 8);
    StatusY  = (H * 80) / 100;
  }
  if (BarH < 6) { BarH = 6; }
  if (BarW > (W * 86) / 100) { BarW = (W * 86) / 100; }

  if (StatusLine != NULL) {
    FootStr = StatusLine;
  } else if (AutoActive) {
    CONST CHAR8  *DefLabel = (DefaultIdx < OsCount) ? OsItems[DefaultIdx].Label : "Windows 11";
#ifndef O1_MENU_HOST_TEST
    AsciiSPrint (FootBuf, sizeof (FootBuf), "Auto-booting %a in %us", DefLabel, RemainSec);
#else
    snprintf (FootBuf, sizeof (FootBuf), "Auto-booting %s in %us", DefLabel, RemainSec);
#endif
    FootStr = FootBuf;
  } else {
    FootStr = "Countdown paused " O1_CH_MIDDOT " Press Power to boot";
  }

  {
    INT32        FootW = MeasureTextQ8 (&mFontUi, StatusQ8, FootStr);
    INT32        FootH = (INT32)(((UINT32)mFontUi.LineHeight * StatusQ8) >> 8);
    CONST CHAR8  *Hint = "Vol+/- Select " O1_CH_MIDDOT " Power Confirm " O1_CH_MIDDOT " Vol+&Vol- Default";
    INT32        HintW = MeasureTextQ8 (&mFontMeta, HintQ8, Hint);
    if (HintW > (W * 92) / 100) {
      HintQ8 = (HintQ8 * (UINT32)((W * 92) / 100)) / (UINT32)HintW;
      HintW  = MeasureTextQ8 (&mFontMeta, HintQ8, Hint);
    }

    DrawTextQ8 (
      Fb, &mFontUi, (W - FootW) / 2, StatusY, StatusQ8,
      (StatusLine != NULL) ? 110U : 226U,
      (StatusLine != NULL) ? 196U : 234U,
      (StatusLine != NULL) ? 255U : 246U,
      FootStr
      );

    BarX = (W - BarW) / 2;
    BarY = StatusY + FootH + (INT32)((18U * U) >> 8);
    DrawProgressBar (Fb, BarX, BarY, BarW, BarH, AutoActive ? ProgressPermille : 0U);

    HintY = BarY + BarH + (INT32)((22U * U) >> 8);
    DrawTextQ8 (Fb, &mFontMeta, (W - HintW) / 2, HintY, HintQ8, 120U, 130U, 146U, Hint);
  }
}

#ifndef O1_MENU_HOST_TEST

/* =========================================================================
 * UEFI Runtime Glue, Input Handling, Auto-Test State Machine, & OS Launch
 * ========================================================================= */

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

STATIC
CHAR8
FindCurrentSlotInText (
  IN CONST CHAR8  *Text,
  IN UINTN        Len
  )
{
  STATIC CONST CHAR8  Key[]  = "slot_suffix";
  UINTN               KeyLen = sizeof (Key) - 1U;
  UINTN               Pos;

  if ((Text == NULL) || (Len < KeyLen + 2U)) {
    return '\0';
  }
  for (Pos = 0U; Pos + KeyLen + 2U <= Len; Pos++) {
    if (CompareMem (Text + Pos, Key, KeyLen) == 0) {
      UINTN  Scan;
      for (Scan = Pos + KeyLen; (Scan + 1U < Len) && (Scan < Pos + KeyLen + 16U); Scan++) {
        if ((Text[Scan] == '\n') || (Text[Scan] == '\r') || (Text[Scan] == '\0')) {
          break;
        }
        if ((Text[Scan] == '_') && ((Text[Scan + 1U] == 'a') || (Text[Scan + 1U] == 'A'))) {
          return 'A';
        }
        if ((Text[Scan] == '_') && ((Text[Scan + 1U] == 'b') || (Text[Scan + 1U] == 'B'))) {
          return 'B';
        }
      }
    }
  }
  return '\0';
}

STATIC
UINT64
ReadBeAddrProp (
  IN CONST UINT8  *Prop,
  IN UINT32       Len
  )
{
  if (Len == 8U) {
    return O1ReadBe64 (Prop);
  }
  if (Len == 4U) {
    return (UINT64)O1ReadBe32 (Prop);
  }
  return 0ULL;
}

STATIC
UINT32
ReadLe32U8 (
  IN CONST UINT8  *P
  )
{
  return ((UINT32)P[0]) |
         ((UINT32)P[1] << 8) |
         ((UINT32)P[2] << 16) |
         ((UINT32)P[3] << 24);
}

STATIC
CHAR8
DetectSlotFromLiveFdt (
  IN CONST UINT8  *Fdt
  )
{
  UINT32       TotalSize;
  UINT32       OffStruct;
  UINT32       OffStrings;
  UINT32       SizeStruct;
  UINT32       SizeStrings;
  UINT32       Pos;
  UINT32       EndPos;
  INT32        Depth       = 0;
  BOOLEAN      InChosen    = FALSE;
  UINT64       RdStart     = 0ULL;
  UINT64       RdEnd       = 0ULL;
  CONST CHAR8  *Bootargs   = NULL;
  UINT32       BootargsLen = 0U;

  if ((Fdt == NULL) || (O1ReadBe32 (Fdt) != 0xD00DFEEDU)) {
    return '\0';
  }
  TotalSize   = O1ReadBe32 (Fdt + 4U);
  OffStruct   = O1ReadBe32 (Fdt + 8U);
  OffStrings  = O1ReadBe32 (Fdt + 12U);
  SizeStrings = O1ReadBe32 (Fdt + 32U);
  SizeStruct  = O1ReadBe32 (Fdt + 36U);

  if ((TotalSize < 40U) || (TotalSize > 0x00400000U) ||
      (OffStruct >= TotalSize) || (OffStrings >= TotalSize) ||
      (SizeStruct > TotalSize - OffStruct) || (SizeStrings > TotalSize - OffStrings))
  {
    return '\0';
  }

  Pos    = OffStruct;
  EndPos = OffStruct + SizeStruct;

  while (Pos + 4U <= EndPos) {
    UINT32  Tok = O1ReadBe32 (Fdt + Pos);
    Pos += 4U;

    if (Tok == 0x00000004U) { /* FDT_NOP */
      continue;
    } else if (Tok == 0x00000009U) { /* FDT_END */
      break;
    } else if (Tok == 0x00000001U) { /* FDT_BEGIN_NODE */
      CONST CHAR8  *Name = (CONST CHAR8 *)(Fdt + Pos);
      UINT32       NLen  = 0U;
      while ((Pos + NLen < EndPos) && (Name[NLen] != '\0')) {
        NLen++;
      }
      if (Pos + NLen >= EndPos) {
        break;
      }
      Pos = (Pos + NLen + 1U + 3U) & ~3U;
      if ((Depth == 1) && O1StrEq (Name, "chosen")) {
        InChosen = TRUE;
      }
      Depth++;
    } else if (Tok == 0x00000002U) { /* FDT_END_NODE */
      if (Depth == 2) {
        InChosen = FALSE;
      }
      if (Depth > 0) {
        Depth--;
      }
    } else if (Tok == 0x00000003U) { /* FDT_PROP */
      UINT32       PropLen;
      UINT32       NameOff;
      UINT32       ValPos;
      CONST CHAR8  *PropName;

      if (Pos + 8U > EndPos) {
        break;
      }
      PropLen = O1ReadBe32 (Fdt + Pos);
      NameOff = O1ReadBe32 (Fdt + Pos + 4U);
      Pos    += 8U;
      ValPos  = Pos;
      if ((PropLen > EndPos - Pos) || (NameOff >= SizeStrings)) {
        break;
      }
      Pos = (Pos + PropLen + 3U) & ~3U;

      if ((Depth == 2) && InChosen) {
        PropName = (CONST CHAR8 *)(Fdt + OffStrings + NameOff);
        if (O1StrEq (PropName, "linux,initrd-start")) {
          RdStart = ReadBeAddrProp (Fdt + ValPos, PropLen);
        } else if (O1StrEq (PropName, "linux,initrd-end")) {
          RdEnd = ReadBeAddrProp (Fdt + ValPos, PropLen);
        } else if (O1StrEq (PropName, "bootargs")) {
          Bootargs    = (CONST CHAR8 *)(Fdt + ValPos);
          BootargsLen = PropLen;
        }
      }
    } else {
      break;
    }
  }

  /* Priority 1: Live ABL #BOOTCONFIG\n trailer inside mapped Boot Initrd window (0x0A000000..0x0C000000) */
  if ((RdStart >= 0x00A000000ULL) && (RdEnd <= 0x00C000000ULL) &&
      (RdEnd > RdStart) && ((RdEnd - RdStart) >= 20ULL))
  {
    CONST UINT8  *Tail = (CONST UINT8 *)(UINTN)(RdEnd - 20ULL);
    if (CompareMem (Tail + 8U, "#BOOTCONFIG\n", 12U) == 0) {
      UINT32  BcSize = ReadLe32U8 (Tail + 0U);
      UINT32  BcCsum = ReadLe32U8 (Tail + 4U);
      if ((BcSize > 0U) && (BcSize <= 65536U) && ((UINT64)BcSize <= (RdEnd - RdStart - 20ULL))) {
        CONST UINT8  *BcData = (CONST UINT8 *)(UINTN)(RdEnd - 20ULL - (UINT64)BcSize);
        UINT32       Calc    = 0U;
        UINT32       I;
        for (I = 0U; I < BcSize; I++) {
          Calc += (UINT32)BcData[I];
        }
        if (Calc == BcCsum) {
          CHAR8  Slot = FindCurrentSlotInText ((CONST CHAR8 *)BcData, BcSize);
          if (Slot != '\0') {
            return Slot;
          }
        }
      }
    }
  }

  /* Priority 2: FDT /chosen/bootargs */
  if ((Bootargs != NULL) && (BootargsLen > 0U)) {
    CHAR8  Slot = FindCurrentSlotInText (Bootargs, BootargsLen);
    if (Slot != '\0') {
      return Slot;
    }
  }

  return '\0';
}

STATIC
CHAR8
DetectDisplaySlotChar (
  VOID
  )
{
  volatile UINT64  *FdtHandoff = (volatile UINT64 *)(UINTN)O1_FDT_HANDOFF_BASE_ADDR;
  CONST CHAR8      *DefSlot;

  /* 1. Read real active boot slot from live ABL FDT / #BOOTCONFIG handed off by BootShim */
  if (FdtHandoff[0] == O1_FDT_HANDOFF_MAGIC_VAL) {
    UINT64  FdtPa = FdtHandoff[1];
    if ((FdtPa >= 0x000100000ULL) && (FdtPa < 0x100000000ULL) && ((FdtPa & 0x7ULL) == 0ULL)) {
      CHAR8  LiveSlot = DetectSlotFromLiveFdt ((CONST UINT8 *)(UINTN)FdtPa);
      if ((LiveSlot == 'A') || (LiveSlot == 'B')) {
        return LiveSlot;
      }
    }
  }

  /* 2. Static board PCD fallback only if live FDT / bootconfig does not expose slot_suffix */
  DefSlot = (CONST CHAR8 *)FixedPcdGetPtr (PcdO1AndroidSlotSuffix);
  if ((DefSlot != NULL) && ((DefSlot[0] == 'b') || (DefSlot[0] == 'B') ||
                            ((DefSlot[0] == '_') && ((DefSlot[1] == 'b') || (DefSlot[1] == 'B')))))
  {
    return 'B';
  }
  return 'A';
}

STATIC
VOID
FillMenuConfig (
  OUT O1_MENU_CONFIG  *Cfg
  )
{
  UINT64  DefaultTotalRam = FixedPcdGet64 (PcdSystemMemorySize) + 0x100000000ULL;
  UINT64  TotalRam        = O1GetDetectedTotalRamBytes (DefaultTotalRam);
  UINT32  RamGb           = (UINT32)((TotalRam + 0x20000000ULL) >> 30);

  if ((RamGb < 4U) || (RamGb > 64U)) {
    RamGb = (UINT32)((DefaultTotalRam + 0x20000000ULL) >> 30);
  }

  Cfg->DeviceName = (CONST CHAR8 *)FixedPcdGetPtr (PcdO1MenuDeviceName);
  Cfg->Codename   = (CONST CHAR8 *)FixedPcdGetPtr (PcdSmbiosSystemRetailModel);
  Cfg->Sku        = (CONST CHAR8 *)FixedPcdGetPtr (PcdSmbiosSystemRetailSku);
  Cfg->RamGb      = RamGb;
  Cfg->SlotChar   = DetectDisplaySlotChar ();
  Cfg->ShowLinux  = FixedPcdGetBool (PcdO1MenuShowLinux);
  Cfg->ShowMacOs  = FixedPcdGetBool (PcdO1MenuShowMacOs);
}

STATIC
VOID
BlitFullFrame (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN CONST O1_FB                   *Fb
  )
{
  if ((Gop == NULL) || (Fb == NULL) || (Fb->Buf == NULL)) {
    return;
  }
  Gop->Blt (
         Gop,
         Fb->Buf,
         EfiBltBufferToVideo,
         0,
         0,
         0,
         0,
         Fb->Width,
         Fb->Height,
         (UINTN)Fb->Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
         );
}

STATIC
VOID
FillBlackScreen (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black;

  if (Gop == NULL) {
    return;
  }
  Black.Blue     = 0U;
  Black.Green    = 0U;
  Black.Red      = 0U;
  Black.Reserved = 0U;
  Gop->Blt (
         Gop,
         &Black,
         EfiBltVideoFill,
         0,
         0,
         0,
         0,
         Gop->Mode->Info->HorizontalResolution,
         Gop->Mode->Info->VerticalResolution,
         0
         );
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

/*
 * Unattended Driver Auto-Test One-Shot Boot State Machine (ESP \EFI\O1AutoTest\):
 *   0 = Normal interactive multi-boot menu (default when no flag exists)
 *   1 = win_once.flag found -> atomically arm return_android.flag, delete win_once.flag, boot Windows 11
 *   2 = return_android.flag found -> delete return_android.flag, auto-boot Android HyperOS (test done or BSOD recovery)
 */
STATIC
UINTN
O1ConsumeAutoTestFlag (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *FsHandles = NULL;
  UINTN                            FsCount    = 0;
  UINTN                            Idx;
  UINTN                            Action     = 0U;

  EfiBootManagerConnectAll ();
  FeedWatchdog ();

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &FsHandles);
  if (EFI_ERROR (Status) || (FsHandles == NULL) || (FsCount == 0)) {
    return 0U;
  }

  for (Idx = 0; Idx < FsCount; Idx++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs  = NULL;
    EFI_FILE_PROTOCOL                *Root = NULL;
    EFI_FILE_PROTOCOL                *File = NULL;

    Status = gBS->HandleProtocol (FsHandles[Idx], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
    if (EFI_ERROR (Status) || (Sfs == NULL)) {
      continue;
    }
    Status = Sfs->OpenVolume (Sfs, &Root);
    if (EFI_ERROR (Status) || (Root == NULL)) {
      continue;
    }

    /* Priority 1: \EFI\O1AutoTest\win_once.flag -> arm return_android.flag FIRST, then delete win_once.flag */
    Status = Root->Open (
                     Root,
                     &File,
                     L"\\EFI\\O1AutoTest\\win_once.flag",
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                     0
                     );
    if (!EFI_ERROR (Status) && (File != NULL)) {
      EFI_FILE_PROTOCOL  *ArmFile = NULL;
      EFI_STATUS         ArmSt;
      CHAR8              ArmMsg[] = "ARMED\r\n";
      UINTN              ArmSz    = sizeof (ArmMsg) - 1;

      ArmSt = Root->Open (
                      Root,
                      &ArmFile,
                      L"\\EFI\\O1AutoTest\\return_android.flag",
                      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                      0
                      );
      if (!EFI_ERROR (ArmSt) && (ArmFile != NULL)) {
        (VOID)ArmFile->Write (ArmFile, &ArmSz, ArmMsg);
        (VOID)ArmFile->Flush (ArmFile);
        (VOID)ArmFile->Close (ArmFile);
      }
      (VOID)File->Delete (File);
      (VOID)Root->Flush (Root);
      (VOID)Root->Close (Root);
      Action = 1U;
      break;
    }

    /* Priority 2: \EFI\O1AutoTest\return_android.flag -> consume & boot Android HyperOS */
    Status = Root->Open (
                     Root,
                     &File,
                     L"\\EFI\\O1AutoTest\\return_android.flag",
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                     0
                     );
    if (!EFI_ERROR (Status) && (File != NULL)) {
      (VOID)File->Delete (File);
      (VOID)Root->Flush (Root);
      (VOID)Root->Close (Root);
      Action = 2U;
      break;
    }

    (VOID)Root->Close (Root);
  }

  FreePool (FsHandles);
  return Action;
}

STATIC
CONST CHAR8 *
O1ActionToDefaultToken (
  IN O1_MENU_ACTION  Action
  )
{
  switch (Action) {
    case O1_ACT_HYPEROS: return "hyperos";
    case O1_ACT_LINUX:   return "linux";
    case O1_ACT_MACOS:   return "macos";
    case O1_ACT_WIN11:
    default:             return "win11";
  }
}

STATIC
BOOLEAN
O1AsciiTokenEqI (
  IN CONST CHAR8  *A,
  IN UINTN        ALen,
  IN CONST CHAR8  *B
  )
{
  UINTN  I;

  for (I = 0U; I < ALen; I++) {
    CHAR8  Ca = A[I];
    CHAR8  Cb = B[I];
    if (Cb == '\0') {
      return FALSE;
    }
    if ((Ca >= 'A') && (Ca <= 'Z')) {
      Ca = (CHAR8)(Ca - 'A' + 'a');
    }
    if (Ca != Cb) {
      return FALSE;
    }
  }
  return (B[ALen] == '\0') ? TRUE : FALSE;
}

STATIC
BOOLEAN
O1ParseDefaultToken (
  IN  CONST CHAR8     *Buf,
  IN  UINTN           Len,
  OUT O1_MENU_ACTION  *OutAction
  )
{
  UINTN  Start = 0U;
  UINTN  End   = Len;

  while ((Start < End) && ((Buf[Start] == ' ') || (Buf[Start] == '\t') || (Buf[Start] == '\r') || (Buf[Start] == '\n'))) {
    Start++;
  }
  while ((End > Start) && ((Buf[End - 1U] == ' ') || (Buf[End - 1U] == '\t') || (Buf[End - 1U] == '\r') || (Buf[End - 1U] == '\n') || (Buf[End - 1U] == '\0'))) {
    End--;
  }
  if (End <= Start) {
    return FALSE;
  }

  if (O1AsciiTokenEqI (Buf + Start, End - Start, "win11") ||
      O1AsciiTokenEqI (Buf + Start, End - Start, "windows"))
  {
    *OutAction = O1_ACT_WIN11;
    return TRUE;
  }
  if (O1AsciiTokenEqI (Buf + Start, End - Start, "hyperos") ||
      O1AsciiTokenEqI (Buf + Start, End - Start, "android"))
  {
    *OutAction = O1_ACT_HYPEROS;
    return TRUE;
  }
  if (O1AsciiTokenEqI (Buf + Start, End - Start, "linux")) {
    *OutAction = O1_ACT_LINUX;
    return TRUE;
  }
  if (O1AsciiTokenEqI (Buf + Start, End - Start, "macos") ||
      O1AsciiTokenEqI (Buf + Start, End - Start, "darwin"))
  {
    *OutAction = O1_ACT_MACOS;
    return TRUE;
  }
  return FALSE;
}

STATIC
BOOLEAN
O1RootHasPath (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CHAR16             *Path
  )
{
  EFI_FILE_PROTOCOL  *F = NULL;
  EFI_STATUS         St;

  St = Root->Open (Root, &F, Path, EFI_FILE_MODE_READ, 0);
  if (!EFI_ERROR (St) && (F != NULL)) {
    (VOID)F->Close (F);
    return TRUE;
  }
  return FALSE;
}

STATIC
EFI_FILE_PROTOCOL *
O1OpenPreferredEspRoot (
  VOID
  )
{
  EFI_STATUS         Status;
  EFI_HANDLE         *FsHandles = NULL;
  UINTN              FsCount    = 0;
  UINTN              Idx;
  UINTN              Pass;
  EFI_FILE_PROTOCOL  *BestRoot  = NULL;
  UINTN              BestScore  = 0U;

  for (Pass = 0U; Pass < 2U; Pass++) {
    FsHandles = NULL;
    FsCount   = 0U;
    Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &FsHandles);
    if (!EFI_ERROR (Status) && (FsHandles != NULL) && (FsCount > 0U)) {
      break;
    }
    if (FsHandles != NULL) {
      FreePool (FsHandles);
      FsHandles = NULL;
    }
    if (Pass == 0U) {
      EfiBootManagerConnectAll ();
      FeedWatchdog ();
    }
  }
  if ((FsHandles == NULL) || (FsCount == 0U)) {
    return NULL;
  }

  for (Idx = 0; Idx < FsCount; Idx++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs  = NULL;
    EFI_FILE_PROTOCOL                *Root = NULL;
    UINTN                            Score = 0U;

    Status = gBS->HandleProtocol (FsHandles[Idx], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
    if (EFI_ERROR (Status) || (Sfs == NULL)) {
      continue;
    }
    Status = Sfs->OpenVolume (Sfs, &Root);
    if (EFI_ERROR (Status) || (Root == NULL)) {
      continue;
    }

    if (O1RootHasPath (Root, L"\\EFI\\O1Boot\\default.txt")) {
      Score = 100U;
    } else if (O1RootHasPath (Root, L"\\EFI\\Android\\boot.img") || O1RootHasPath (Root, L"\\EFI\\Microsoft")) {
      Score = 80U;
    } else if (O1RootHasPath (Root, L"\\EFI\\BOOT") || O1RootHasPath (Root, L"\\EFI")) {
      Score = 50U;
    } else if (FsCount == 1U) {
      Score = 10U;
    }

    if (Score > BestScore) {
      if (BestRoot != NULL) {
        (VOID)BestRoot->Close (BestRoot);
      }
      BestRoot  = Root;
      BestScore = Score;
      if (BestScore >= 100U) {
        break;
      }
    } else {
      (VOID)Root->Close (Root);
    }
  }

  FreePool (FsHandles);
  return BestRoot;
}

STATIC
UINTN
O1LoadDefaultOsFromEsp (
  IN CONST O1_OS_ITEM  *OsItems,
  IN UINTN             OsCount
  )
{
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  CHAR8              Buf[64];
  UINTN              BufSz = sizeof (Buf) - 1U;
  O1_MENU_ACTION     Act;
  UINTN              Idx;

  Root = O1OpenPreferredEspRoot ();
  if (Root == NULL) {
    return 0U;
  }

  if (!EFI_ERROR (Root->Open (Root, &File, L"\\EFI\\O1Boot\\default.txt", EFI_FILE_MODE_READ, 0)) && (File != NULL)) {
    ZeroMem (Buf, sizeof (Buf));
    if (!EFI_ERROR (File->Read (File, &BufSz, Buf)) && (BufSz > 0U)) {
      if (O1ParseDefaultToken (Buf, BufSz, &Act)) {
        for (Idx = 0U; Idx < OsCount; Idx++) {
          if (OsItems[Idx].Action == Act) {
            (VOID)File->Close (File);
            (VOID)Root->Close (Root);
            return Idx;
          }
        }
      }
    }
    (VOID)File->Close (File);
  }

  (VOID)Root->Close (Root);
  return 0U;
}

STATIC
EFI_STATUS
O1SaveDefaultOsToEsp (
  IN O1_MENU_ACTION  Action
  )
{
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *Dir  = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  EFI_STATUS         Status;
  CONST CHAR8        *Tok;
  CHAR8              OutBuf[32];
  UINTN              OutLen;

  Root = O1OpenPreferredEspRoot ();
  if (Root == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = Root->Open (
                   Root,
                   &Dir,
                   L"\\EFI",
                   EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                   EFI_FILE_DIRECTORY
                   );
  if (EFI_ERROR (Status) || (Dir == NULL)) {
    (VOID)Root->Close (Root);
    return Status;
  }
  (VOID)Dir->Close (Dir);
  Dir = NULL;

  Status = Root->Open (
                   Root,
                   &Dir,
                   L"\\EFI\\O1Boot",
                   EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                   EFI_FILE_DIRECTORY
                   );
  if (EFI_ERROR (Status) || (Dir == NULL)) {
    (VOID)Root->Close (Root);
    return Status;
  }

  /* Delete existing file first so shorter tokens never leave trailing garbage bytes */
  if (!EFI_ERROR (Dir->Open (Dir, &File, L"default.txt", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0)) && (File != NULL)) {
    (VOID)File->Delete (File);
    File = NULL;
  }

  Status = Dir->Open (
                  Dir,
                  &File,
                  L"default.txt",
                  EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                  0
                  );
  if (EFI_ERROR (Status) || (File == NULL)) {
    (VOID)Dir->Close (Dir);
    (VOID)Root->Close (Root);
    return Status;
  }

  Tok    = O1ActionToDefaultToken (Action);
  OutLen = (UINTN)AsciiSPrint (OutBuf, sizeof (OutBuf), "%a\n", Tok);
  Status = File->Write (File, &OutLen, OutBuf);
  (VOID)File->Flush (File);
  (VOID)File->Close (File);
  (VOID)Dir->Flush (Dir);
  (VOID)Dir->Close (Dir);
  (VOID)Root->Flush (Root);
  (VOID)Root->Close (Root);
  return Status;
}

STATIC
O1_MENU_ACTION
ActionForIndex (
  IN CONST O1_OS_ITEM  *OsItems,
  IN UINTN             OsCount,
  IN UINTN             Selected
  )
{
  if (Selected < OsCount) {
    return OsItems[Selected].Action;
  }
  if (Selected == OsCount) {
    return O1_ACT_RECOVERY;
  }
  return O1_ACT_POWEROFF;
}

/*
 * Launches the selected OS/utility action.
 * Returns TRUE when caller should exit menu to continue BDS Windows 11 boot;
 * returns FALSE if an FV application returned (e.g. failed/exited) and menu should stay open.
 */
STATIC
BOOLEAN
O1ExecuteMenuAction (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN O1_FB                         *Fb,
  IN CONST O1_MENU_CONFIG          *Cfg,
  IN UINTN                         Selected,
  IN UINTN                         DefaultIdx,
  IN O1_MENU_ACTION                Act
  )
{
  if (Act == O1_ACT_WIN11) {
    O1MenuRenderToBuffer (Fb, Cfg, Selected, DefaultIdx, FALSE, 0U, 0U, "Booting Windows 11 ARM64...");
    BlitFullFrame (Gop, Fb);
    gBS->Stall (150000);
    FreePool (Fb->Buf);
    FillBlackScreen (Gop);
    (VOID)DisplayBootGraphic (BG_SYSTEM_LOGO);
    return TRUE;
  } else if (Act == O1_ACT_HYPEROS) {
    O1MenuRenderToBuffer (Fb, Cfg, Selected, DefaultIdx, FALSE, 0U, 0U, "Loading Android HyperOS...");
    BlitFullFrame (Gop, Fb);
    gBS->Stall (120000);
    *(volatile UINT64 *)(UINTN)O1_ANDROID_MODE_ADDR = 0ULL;
    (VOID)LaunchFvApplication (&gO1AndroidBootFileGuid);
    return FALSE;
  } else if (Act == O1_ACT_LINUX) {
    O1MenuRenderToBuffer (Fb, Cfg, Selected, DefaultIdx, FALSE, 0U, 0U, "Loading Linux...");
    BlitFullFrame (Gop, Fb);
    gBS->Stall (120000);
    (VOID)LaunchFvApplication (&gO1LinuxBootFileGuid);
    return FALSE;
  } else if (Act == O1_ACT_MACOS) {
    O1MenuRenderToBuffer (Fb, Cfg, Selected, DefaultIdx, FALSE, 0U, 0U, "Loading macOS (UniXNU)...");
    BlitFullFrame (Gop, Fb);
    FeedWatchdog ();
    gBS->Stall (120000);
    *(volatile UINT64 *)(UINTN)O1_SKIP_WIN_EBS_ADDR = O1_SKIP_WIN_MACOS_MAG;
    EfiBootManagerConnectAll ();
    FeedWatchdog ();
    (VOID)LaunchFvApplication (&gUniXNUAppFileGuid);
    *(volatile UINT64 *)(UINTN)O1_SKIP_WIN_EBS_ADDR = 0ULL;
    return FALSE;
  } else if (Act == O1_ACT_RECOVERY) {
    O1MenuRenderToBuffer (Fb, Cfg, Selected, DefaultIdx, FALSE, 0U, 0U, "Loading Android Recovery...");
    BlitFullFrame (Gop, Fb);
    gBS->Stall (120000);
    *(volatile UINT64 *)(UINTN)O1_ANDROID_MODE_ADDR = O1_ANDROID_MODE_REC;
    (VOID)LaunchFvApplication (&gO1AndroidBootFileGuid);
    return FALSE;
  } else if (Act == O1_ACT_POWEROFF) {
    O1MenuRenderToBuffer (Fb, Cfg, Selected, DefaultIdx, FALSE, 0U, 0U, "Shutting down...");
    BlitFullFrame (Gop, Fb);
    gBS->Stall (250000);
    FreePool (Fb->Buf);
    gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
    CpuDeadLoop ();
  }
  return FALSE;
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
  O1_MENU_CONFIG                Cfg;
  O1_OS_ITEM                    OsItems[4];
  O1_FB                         Fb;
  UINTN                         OsCount;
  UINTN                         TotalItems;
  UINTN                         DefaultIdx   = 0U;
  UINTN                         Selected     = 0U;
  BOOLEAN                       AutoActive   = TRUE;
  UINTN                         RemainTicks  = MENU_TOTAL_TICKS;
  UINTN                         LastShownSec = MENU_AUTO_SECONDS;
  BOOLEAN                       NeedRedraw   = TRUE;
  UINTN                         AutoAction;
  CHAR8                         NoticeBuf[96];
  CONST CHAR8                   *NoticePtr   = NULL;

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL)) {
    return;
  }

  FillMenuConfig (&Cfg);
  OsCount    = BuildOsItemList (&Cfg, OsItems);
  TotalItems = OsCount + 2U; /* + Android Recovery + Power Off */

  Fb.Width  = Gop->Mode->Info->HorizontalResolution;
  Fb.Height = Gop->Mode->Info->VerticalResolution;
  Fb.Buf    = AllocatePool ((UINTN)Fb.Width * (UINTN)Fb.Height * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Fb.Buf == NULL) {
    return;
  }

  /* Ensure ConIn devices (PMIC keys + USB keyboard) are bound even when PcdConInConnectOnDemand=TRUE */
  (VOID)EfiBootManagerConnectConsoleVariable (ConIn);
  FeedWatchdog ();

  /* Drain any stale key press before showing the selector */
  while (PollAnyKeyStroke (&Key)) {
  }

  /* Check optional one-shot unattended test flags on ESP (\EFI\O1AutoTest\) and load persisted default OS */
  AutoAction = O1ConsumeAutoTestFlag ();
  DefaultIdx = O1LoadDefaultOsFromEsp (OsItems, OsCount);
  Selected   = DefaultIdx;

  if ((AutoAction == 1U) || (AutoAction == 2U)) {
    BOOLEAN  Canceled = FALSE;
    UINTN    Tick;

    O1MenuRenderToBuffer (
      &Fb,
      &Cfg,
      (AutoAction == 1U) ? 0U : 1U,
      DefaultIdx,
      FALSE,
      0U,
      0U,
      (AutoAction == 1U)
        ? "AutoTest: Booting Windows 11 (press any key to cancel)"
        : "AutoTest: Returning to HyperOS (press any key to cancel)"
      );
    BlitFullFrame (Gop, &Fb);

    for (Tick = 0U; Tick < 20U; Tick++) {
      FeedWatchdog ();
      if (PollAnyKeyStroke (&Key)) {
        Canceled = TRUE;
        break;
      }
      gBS->Stall (MENU_POLL_US);
    }
    if (!Canceled) {
      if (AutoAction == 1U) {
        FreePool (Fb.Buf);
        FillBlackScreen (Gop);
        (VOID)DisplayBootGraphic (BG_SYSTEM_LOGO);
        return;
      } else {
        *(volatile UINT64 *)(UINTN)O1_ANDROID_MODE_ADDR = 0ULL;
        (VOID)LaunchFvApplication (&gO1AndroidBootFileGuid);
        AutoActive = FALSE;
        NeedRedraw = TRUE;
      }
    } else {
      AutoActive = FALSE;
      NeedRedraw = TRUE;
    }
  }

  while (TRUE) {
    FeedWatchdog ();

    if (NeedRedraw) {
      UINT32  Sec = (UINT32)((RemainTicks + MENU_TICKS_PER_SEC - 1U) / MENU_TICKS_PER_SEC);
      UINT32  Pct = (UINT32)((RemainTicks * 1000U) / MENU_TOTAL_TICKS);
      if (Sec == 0U) {
        Sec = 1U;
      }
      O1MenuRenderToBuffer (&Fb, &Cfg, Selected, DefaultIdx, AutoActive, Sec, Pct, NoticePtr);
      BlitFullFrame (Gop, &Fb);
      LastShownSec = Sec;
      NeedRedraw   = FALSE;
    }

    if (PollAnyKeyStroke (&Key)) {
      if ((Key.ScanCode == SCAN_UP) || (Key.ScanCode == SCAN_LEFT) ||
          (Key.UnicodeChar == L'k') || (Key.UnicodeChar == L'w') || (Key.UnicodeChar == L'a'))
      {
        AutoActive = FALSE;
        NoticePtr  = NULL;
        Selected   = (Selected == 0U) ? (TotalItems - 1U) : (Selected - 1U);
        NeedRedraw = TRUE;
        continue;
      }
      if ((Key.ScanCode == SCAN_DOWN) || (Key.ScanCode == SCAN_RIGHT) ||
          (Key.UnicodeChar == L'j') || (Key.UnicodeChar == L's') || (Key.UnicodeChar == L'd'))
      {
        AutoActive = FALSE;
        NoticePtr  = NULL;
        Selected   = (Selected + 1U) % TotalItems;
        NeedRedraw = TRUE;
        continue;
      }
      if ((Key.ScanCode == SCAN_F2) || (Key.UnicodeChar == L'f') || (Key.UnicodeChar == L'F')) {
        AutoActive = FALSE;
        if (Selected < OsCount) {
          EFI_STATUS  SaveSt = O1SaveDefaultOsToEsp (OsItems[Selected].Action);
          if (!EFI_ERROR (SaveSt)) {
            DefaultIdx = Selected;
            AsciiSPrint (NoticeBuf, sizeof (NoticeBuf), "Default OS saved: %a", OsItems[Selected].Label);
          } else if (SaveSt == EFI_WRITE_PROTECTED) {
            AsciiSPrint (NoticeBuf, sizeof (NoticeBuf), "Save default failed: ESP is write-protected");
          } else if (SaveSt == EFI_NOT_FOUND) {
            AsciiSPrint (NoticeBuf, sizeof (NoticeBuf), "Save default failed: ESP volume not found");
          } else {
            AsciiSPrint (NoticeBuf, sizeof (NoticeBuf), "Save default failed (status=0x%Lx)", (UINT64)SaveSt);
          }
          NoticePtr = NoticeBuf;
        } else {
          NoticePtr = "Select an OS card to set as default";
        }
        NeedRedraw = TRUE;
        continue;
      }
      if ((Key.UnicodeChar >= L'1') && (Key.UnicodeChar <= (CHAR16)(L'0' + TotalItems))) {
        Selected        = (UINTN)(Key.UnicodeChar - L'1');
        AutoActive      = FALSE;
        NoticePtr       = NULL;
        Key.UnicodeChar = CHAR_CARRIAGE_RETURN;
      }
      if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) || (Key.UnicodeChar == CHAR_LINEFEED) || (Key.UnicodeChar == L' ')) {
        O1_MENU_ACTION  Act = ActionForIndex (OsItems, OsCount, Selected);
        NoticePtr = NULL;
        if (O1ExecuteMenuAction (Gop, &Fb, &Cfg, Selected, DefaultIdx, Act)) {
          return;
        }
        AutoActive = FALSE;
        NeedRedraw = TRUE;
        continue;
      }
    }

    gBS->Stall (MENU_POLL_US);
    if (AutoActive) {
      if (RemainTicks > 0U) {
        RemainTicks--;
        /* Smooth progress bar update every 5 ticks (250 ms) or whenever second changes */
        UINTN  Sec = (RemainTicks + MENU_TICKS_PER_SEC - 1U) / MENU_TICKS_PER_SEC;
        if ((Sec != LastShownSec && Sec > 0U) || ((RemainTicks % 5U) == 0U)) {
          NeedRedraw = TRUE;
        }
      } else {
        /* Countdown expired -> boot configured default OS */
        UINTN           TargetIdx = (DefaultIdx < OsCount) ? DefaultIdx : 0U;
        O1_MENU_ACTION  DefAct    = OsItems[TargetIdx].Action;
        if (O1ExecuteMenuAction (Gop, &Fb, &Cfg, TargetIdx, DefaultIdx, DefAct)) {
          return;
        }
        AutoActive = FALSE;
        NeedRedraw = TRUE;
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

#endif /* !O1_MENU_HOST_TEST */
