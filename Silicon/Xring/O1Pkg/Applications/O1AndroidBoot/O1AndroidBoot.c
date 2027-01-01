// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * O1AndroidBoot.c — Read-only Android (Slot _a) Direct Boot Application for XRING O1.
 *
 * Boots stock/KernelSU Android from LUN 2 (boot_a + vendor_boot_a + init_boot_a)
 * while staying on Slot _b (Project Silicium), without touching GPT or switching slots.
 */

#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleTextIn.h>

#define O1_SKIP_WIN_EBS_ADDR    0x100480010ULL
#define O1_SKIP_WIN_EBS_MAGIC   0x4F31414E44524F49ULL /* "O1ANDROI" */
#define O1_ANDROID_MODE_ADDR    0x100480018ULL
#define O1_ANDROID_MODE_DBG     0x4F31444247574454ULL /* "O1DBGWDT" */
#define O1_ANDROID_MODE_VIEW    0x4F315053544F5245ULL /* "O1PSTORE" */
#define O1_ANDROID_MODE_REC     0x4F315245434F5652ULL /* "O1RECOVR" */
#define O1_PSTORE_BASE          0x0A0000000ULL
#define O1_PSTORE_LINUX_SIZE    0x000C0000U           /* 0xA0000000..0xA00BFFFF (dmesg+console), leave UEFI 0xA00C0000 intact */
#define O1_PSTORE_CONSOLE_OFF   0x000040000U
#define O1_PSTORE_CONSOLE_SZ    0x000080000U
#define O1_PSTORE_SIG           0x43474244U           /* "DBGC" */
#define O1_WDT_CR_ADDR          0x0EC00C000ULL
#define O1_WDT_TORR_ADDR        0x0EC00C004ULL
#define O1_WDT_CRR_ADDR         0x0EC00C00CULL
#define O1_WDT_FEED_VAL         0x76U

/* Stock ABL physical load addresses (XHEE EL2 Stage-1 only maps kernel RAM < 0x08000000!) */
#define O1_ABL_KERNEL_BASE      0x000200000ULL
#define O1_ABL_KERNEL_LIMIT     0x008000000ULL
#define O1_ABL_FDT_BASE         0x008200000ULL
#define O1_ABL_FDT_LIMIT        0x008400000ULL
#define O1_ABL_INITRD_BASE      0x00A200000ULL
#define O1_ABL_INITRD_LIMIT     0x00C000000ULL

#define BOOT_IMG_PAGE_SIZE      4096U
#define ALIGN_UP_U64(v, a)      (((UINT64)(v) + ((UINT64)(a) - 1ULL)) & ~((UINT64)(a) - 1ULL))
#define ALIGN_UP_U32(v, a)      (((UINT32)(v) + ((UINT32)(a) - 1U)) & ~((UINT32)(a) - 1U))

#define VENDOR_RAMDISK_TYPE_RECOVERY  2U
#define BOOTCONFIG_MAGIC_LEN          12U
#define BOOTCONFIG_TRAILER_LEN        20U

VOID
EFIAPI
O1JumpToLinux (
  IN UINT64  FdtPa,
  IN UINT64  KernelEntry
  );

typedef struct {
  UINT64  FirstLba;
  UINT64  LastLba;
  BOOLEAN Found;
} O1_GPT_PART;

STATIC
UINT32
ReadLe32 (
  IN CONST UINT8  *Ptr
  )
{
  return (UINT32)Ptr[0] |
         ((UINT32)Ptr[1] << 8) |
         ((UINT32)Ptr[2] << 16) |
         ((UINT32)Ptr[3] << 24);
}

STATIC
UINT64
ReadLe64 (
  IN CONST UINT8  *Ptr
  )
{
  return (UINT64)ReadLe32 (Ptr) | ((UINT64)ReadLe32 (Ptr + 4) << 32);
}

STATIC
UINT64
ReadBeAddr (
  IN CONST UINT8  *Ptr,
  IN INT32        Len
  )
{
  if (Len == 8) {
    return ((UINT64)Ptr[0] << 56) | ((UINT64)Ptr[1] << 48) |
           ((UINT64)Ptr[2] << 40) | ((UINT64)Ptr[3] << 32) |
           ((UINT64)Ptr[4] << 24) | ((UINT64)Ptr[5] << 16) |
           ((UINT64)Ptr[6] << 8)  | (UINT64)Ptr[7];
  }
  if (Len == 4) {
    return ((UINT64)Ptr[0] << 24) | ((UINT64)Ptr[1] << 16) |
           ((UINT64)Ptr[2] << 8)  | (UINT64)Ptr[3];
  }
  return 0;
}

STATIC
VOID
WriteLe32 (
  OUT UINT8   *Ptr,
  IN  UINT32  Val
  )
{
  Ptr[0] = (UINT8)(Val & 0xFFU);
  Ptr[1] = (UINT8)((Val >> 8) & 0xFFU);
  Ptr[2] = (UINT8)((Val >> 16) & 0xFFU);
  Ptr[3] = (UINT8)((Val >> 24) & 0xFFU);
}

STATIC
VOID
FeedWatchdog (
  VOID
  )
{
  MmioWrite32 ((UINTN)O1_WDT_CRR_ADDR, O1_WDT_FEED_VAL);
}

STATIC
VOID
PauseBeforeReturn (
  VOID
  )
{
  EFI_INPUT_KEY  Key;
  UINTN          Tick;

  Print (L"\nPress any key (or wait 6s) to return to Boot Menu...\n");
  if (gST->ConIn != NULL) {
    while (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
    }
  }
  for (Tick = 0; Tick < 120; Tick++) {
    FeedWatchdog ();
    if ((gST->ConIn != NULL) && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      break;
    }
    gBS->Stall (50000);
  }
}

STATIC
BOOLEAN
GptNameEquals (
  IN CONST UINT8   *EntryNameUtf16,
  IN CONST CHAR16  *Target
  )
{
  UINTN  Idx;

  for (Idx = 0; Idx < 36; Idx++) {
    UINT16  Ch = (UINT16)EntryNameUtf16[Idx * 2] | ((UINT16)EntryNameUtf16[Idx * 2 + 1] << 8);
    if (Ch != (UINT16)Target[Idx]) {
      return FALSE;
    }
    if (Ch == 0) {
      return TRUE;
    }
  }
  return Target[36] == 0;
}

STATIC
UINT32
ReadBe32 (
  IN CONST UINT8  *Ptr
  )
{
  return ((UINT32)Ptr[0] << 24) |
         ((UINT32)Ptr[1] << 16) |
         ((UINT32)Ptr[2] << 8)  |
         (UINT32)Ptr[3];
}

STATIC
UINT64
ReadBe64 (
  IN CONST UINT8  *Ptr
  )
{
  return ((UINT64)ReadBe32 (Ptr) << 32) | (UINT64)ReadBe32 (Ptr + 4);
}

/* ---------- Minimal self-contained SHA-256 for Slot _a vbmeta chain digest ---------- */
typedef struct {
  UINT32  H[8];
  UINT64  TotalBytes;
  UINT8   Buf[64];
  UINT32  BufLen;
} O1_SHA256_CTX;

#define O1_ROTR32(x, n)  (((UINT32)(x) >> (n)) | ((UINT32)(x) << (32U - (n))))

STATIC
VOID
O1Sha256Transform (
  IN OUT O1_SHA256_CTX  *Ctx,
  IN     CONST UINT8    Block[64]
  )
{
  STATIC CONST UINT32  K[64] = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U, 0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U, 0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU, 0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U, 0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U, 0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U, 0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U, 0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U, 0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U
  };
  UINT32  W[64];
  UINT32  A, B, C, D, E, F, G, H;
  UINT32  I;

  for (I = 0; I < 16U; I++) {
    W[I] = ReadBe32 (Block + I * 4U);
  }
  for (I = 16U; I < 64U; I++) {
    UINT32  S0 = O1_ROTR32 (W[I - 15], 7) ^ O1_ROTR32 (W[I - 15], 18) ^ (W[I - 15] >> 3);
    UINT32  S1 = O1_ROTR32 (W[I - 2], 17) ^ O1_ROTR32 (W[I - 2], 19) ^ (W[I - 2] >> 10);
    W[I] = W[I - 16] + S0 + W[I - 7] + S1;
  }

  A = Ctx->H[0]; B = Ctx->H[1]; C = Ctx->H[2]; D = Ctx->H[3];
  E = Ctx->H[4]; F = Ctx->H[5]; G = Ctx->H[6]; H = Ctx->H[7];

  for (I = 0; I < 64U; I++) {
    UINT32  S1  = O1_ROTR32 (E, 6) ^ O1_ROTR32 (E, 11) ^ O1_ROTR32 (E, 25);
    UINT32  Ch  = (E & F) ^ ((~E) & G);
    UINT32  T1  = H + S1 + Ch + K[I] + W[I];
    UINT32  S0  = O1_ROTR32 (A, 2) ^ O1_ROTR32 (A, 13) ^ O1_ROTR32 (A, 22);
    UINT32  Maj = (A & B) ^ (A & C) ^ (B & C);
    UINT32  T2  = S0 + Maj;
    H = G; G = F; F = E; E = D + T1;
    D = C; C = B; B = A; A = T1 + T2;
  }

  Ctx->H[0] += A; Ctx->H[1] += B; Ctx->H[2] += C; Ctx->H[3] += D;
  Ctx->H[4] += E; Ctx->H[5] += F; Ctx->H[6] += G; Ctx->H[7] += H;
}

STATIC
VOID
O1Sha256Init (
  OUT O1_SHA256_CTX  *Ctx
  )
{
  ZeroMem (Ctx, sizeof (*Ctx));
  Ctx->H[0] = 0x6A09E667U; Ctx->H[1] = 0xBB67AE85U;
  Ctx->H[2] = 0x3C6EF372U; Ctx->H[3] = 0xA54FF53AU;
  Ctx->H[4] = 0x510E527FU; Ctx->H[5] = 0x9B05688CU;
  Ctx->H[6] = 0x1F83D9ABU; Ctx->H[7] = 0x5BE0CD19U;
}

STATIC
VOID
O1Sha256Update (
  IN OUT O1_SHA256_CTX  *Ctx,
  IN     CONST UINT8    *Data,
  IN     UINTN          Len
  )
{
  Ctx->TotalBytes += (UINT64)Len;
  while (Len > 0) {
    UINT32  Take = 64U - Ctx->BufLen;
    if ((UINTN)Take > Len) {
      Take = (UINT32)Len;
    }
    CopyMem (Ctx->Buf + Ctx->BufLen, Data, Take);
    Ctx->BufLen += Take;
    Data        += Take;
    Len         -= Take;
    if (Ctx->BufLen == 64U) {
      O1Sha256Transform (Ctx, Ctx->Buf);
      Ctx->BufLen = 0;
    }
  }
}

STATIC
VOID
O1Sha256Final (
  IN OUT O1_SHA256_CTX  *Ctx,
  OUT    UINT8          Out[32]
  )
{
  UINT64  Bits = Ctx->TotalBytes * 8ULL;
  UINT32  I;

  Ctx->Buf[Ctx->BufLen++] = 0x80U;
  if (Ctx->BufLen > 56U) {
    ZeroMem (Ctx->Buf + Ctx->BufLen, 64U - Ctx->BufLen);
    O1Sha256Transform (Ctx, Ctx->Buf);
    Ctx->BufLen = 0;
  }
  ZeroMem (Ctx->Buf + Ctx->BufLen, 56U - Ctx->BufLen);
  for (I = 0; I < 8U; I++) {
    Ctx->Buf[56U + I] = (UINT8)((Bits >> (56U - I * 8U)) & 0xFFU);
  }
  O1Sha256Transform (Ctx, Ctx->Buf);
  for (I = 0; I < 8U; I++) {
    Out[I * 4U + 0U] = (UINT8)((Ctx->H[I] >> 24) & 0xFFU);
    Out[I * 4U + 1U] = (UINT8)((Ctx->H[I] >> 16) & 0xFFU);
    Out[I * 4U + 2U] = (UINT8)((Ctx->H[I] >> 8)  & 0xFFU);
    Out[I * 4U + 3U] = (UINT8)(Ctx->H[I] & 0xFFU);
  }
}

STATIC
VOID
SetOrReplaceBootconfigKey (
  IN OUT CHAR8        *Buf,
  IN OUT UINTN        *Len,
  IN     UINTN        Cap,
  IN     CONST CHAR8  *Key,
  IN     CONST CHAR8  *Val
  )
{
  UINTN  KeyLen;
  UINTN  ValLen;
  UINTN  Pos;
  UINTN  Need;

  if ((Buf == NULL) || (Len == NULL) || (Key == NULL) || (Val == NULL) || (Cap == 0)) {
    return;
  }
  KeyLen = AsciiStrLen (Key);
  ValLen = AsciiStrLen (Val);

  /* Remove any existing line(s) for Key */
  Pos = 0;
  while (Pos < *Len) {
    UINTN  LineStart = Pos;
    UINTN  LineEnd   = Pos;
    UINTN  S;

    while ((LineEnd < *Len) && (Buf[LineEnd] != '\n')) {
      LineEnd++;
    }
    if ((LineEnd < *Len) && (Buf[LineEnd] == '\n')) {
      LineEnd++;
    }

    S = LineStart;
    while ((S < LineEnd) && ((Buf[S] == ' ') || (Buf[S] == '\t'))) {
      S++;
    }
    if (((LineEnd - S) >= KeyLen) && (CompareMem (Buf + S, Key, KeyLen) == 0)) {
      UINTN  After = S + KeyLen;
      while ((After < LineEnd) && ((Buf[After] == ' ') || (Buf[After] == '\t'))) {
        After++;
      }
      if ((After < LineEnd) && (Buf[After] == '=')) {
        UINTN  Rem = *Len - LineEnd;
        if (Rem > 0) {
          CopyMem (Buf + LineStart, Buf + LineEnd, Rem);
        }
        *Len -= (LineEnd - LineStart);
        ZeroMem (Buf + *Len, LineEnd - LineStart);
        Pos = LineStart;
        continue;
      }
    }
    Pos = LineEnd;
  }

  /* Append '<Key> = "<Val>"\n' */
  Need = KeyLen + 4U + ValLen + 2U + (((*Len > 0) && (Buf[*Len - 1] != '\n')) ? 1U : 0U);
  if (*Len + Need + 8U > Cap) {
    return;
  }
  if ((*Len > 0) && (Buf[*Len - 1] != '\n')) {
    Buf[(*Len)++] = '\n';
  }
  CopyMem (Buf + *Len, Key, KeyLen); *Len += KeyLen;
  CopyMem (Buf + *Len, " = \"", 4);  *Len += 4;
  CopyMem (Buf + *Len, Val, ValLen); *Len += ValLen;
  Buf[(*Len)++] = '"';
  Buf[(*Len)++] = '\n';
  Buf[*Len]     = '\0';
}

STATIC
VOID
RemoveBootconfigKey (
  IN OUT CHAR8        *Buf,
  IN OUT UINTN        *Len,
  IN     CONST CHAR8  *Key
  )
{
  UINTN  KeyLen;
  UINTN  Pos;

  if ((Buf == NULL) || (Len == NULL) || (Key == NULL)) {
    return;
  }
  KeyLen = AsciiStrLen (Key);
  Pos    = 0;
  while (Pos < *Len) {
    UINTN  LineStart = Pos;
    UINTN  LineEnd   = Pos;
    UINTN  S;

    while ((LineEnd < *Len) && (Buf[LineEnd] != '\n')) {
      LineEnd++;
    }
    if ((LineEnd < *Len) && (Buf[LineEnd] == '\n')) {
      LineEnd++;
    }

    S = LineStart;
    while ((S < LineEnd) && ((Buf[S] == ' ') || (Buf[S] == '\t'))) {
      S++;
    }
    if (((LineEnd - S) >= KeyLen) && (CompareMem (Buf + S, Key, KeyLen) == 0)) {
      UINTN  After = S + KeyLen;
      while ((After < LineEnd) && ((Buf[After] == ' ') || (Buf[After] == '\t'))) {
        After++;
      }
      if ((After < LineEnd) && (Buf[After] == '=')) {
        UINTN  Rem = *Len - LineEnd;
        if (Rem > 0) {
          CopyMem (Buf + LineStart, Buf + LineEnd, Rem);
        }
        *Len -= (LineEnd - LineStart);
        ZeroMem (Buf + *Len, LineEnd - LineStart);
        Pos = LineStart;
        continue;
      }
    }
    Pos = LineEnd;
  }
}

STATIC
VOID
RemoveCmdlineTokensWithPrefix (
  IN OUT CHAR8        *Cmdline,
  IN     CONST CHAR8  *Prefix
  )
{
  UINTN  PrefLen;
  CHAR8  *Read;
  CHAR8  *Write;

  if ((Cmdline == NULL) || (Prefix == NULL)) {
    return;
  }
  PrefLen = AsciiStrLen (Prefix);
  Read    = Cmdline;
  Write   = Cmdline;
  while (*Read != '\0') {
    while ((*Read == ' ') || (*Read == '\t')) {
      Read++;
    }
    if (*Read == '\0') {
      break;
    }
    CHAR8  *Start = Read;
    while ((*Read != '\0') && (*Read != ' ') && (*Read != '\t')) {
      Read++;
    }
    UINTN  TokLen = (UINTN)(Read - Start);
    if ((TokLen >= PrefLen) && (CompareMem (Start, Prefix, PrefLen) == 0)) {
      continue;
    }
    if (Write != Cmdline) {
      *Write++ = ' ';
    }
    if (Write != Start) {
      CopyMem (Write, Start, TokLen);
    }
    Write += TokLen;
  }
  *Write = '\0';
}

STATIC
EFI_STATUS
LocateLun2AndPartitions (
  IN  CHAR8                  TargetSlotChar,
  OUT EFI_BLOCK_IO_PROTOCOL  **OutBlockIo,
  OUT O1_GPT_PART            *BootA,
  OUT O1_GPT_PART            *InitBootA,
  OUT O1_GPT_PART            *VendorBootA,
  OUT O1_GPT_PART            *RecoveryA,
  OUT O1_GPT_PART            *VbmetaA,
  OUT O1_GPT_PART            *VbmetaSysA,
  OUT O1_GPT_PART            *VbmetaVndA
  )
{
  EFI_STATUS             Status;
  EFI_HANDLE             *Handles = NULL;
  UINTN                  HandleCount = 0;
  UINTN                  Idx;
  UINT8                  *GptBuf = NULL;

  ZeroMem (BootA, sizeof (*BootA));
  ZeroMem (InitBootA, sizeof (*InitBootA));
  ZeroMem (VendorBootA, sizeof (*VendorBootA));
  ZeroMem (RecoveryA, sizeof (*RecoveryA));
  ZeroMem (VbmetaA, sizeof (*VbmetaA));
  ZeroMem (VbmetaSysA, sizeof (*VbmetaSysA));
  ZeroMem (VbmetaVndA, sizeof (*VbmetaVndA));
  *OutBlockIo = NULL;

  GptBuf = AllocatePool (5U * 4096U);
  if (GptBuf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status)) {
    FreePool (GptBuf);
    return Status;
  }

  for (Idx = 0; Idx < HandleCount; Idx++) {
    EFI_BLOCK_IO_PROTOCOL  *Bio = NULL;
    UINT32                 NumEntries;
    UINT32                 EntrySize;
    UINT64                 EntryLba;
    UINT32                 ReadBlocks;
    UINT32                 EIdx;

    Status = gBS->HandleProtocol (Handles[Idx], &gEfiBlockIoProtocolGuid, (VOID **)&Bio);
    if (EFI_ERROR (Status) || (Bio == NULL) || (Bio->Media == NULL)) {
      continue;
    }
    if (!Bio->Media->MediaPresent || Bio->Media->LogicalPartition || (Bio->Media->BlockSize != 4096U)) {
      continue;
    }
    if (Bio->Media->LastBlock < 32ULL) {
      continue;
    }

    Status = Bio->ReadBlocks (Bio, Bio->Media->MediaId, 1ULL, 4096U, GptBuf);
    if (EFI_ERROR (Status) || (CompareMem (GptBuf, "EFI PART", 8) != 0)) {
      continue;
    }

    EntryLba   = ReadLe64 (GptBuf + 72);
    NumEntries = ReadLe32 (GptBuf + 80);
    EntrySize  = ReadLe32 (GptBuf + 84);
    if ((EntrySize != 128U) || (NumEntries == 0) || (NumEntries > 128U)) {
      continue;
    }

    ReadBlocks = (NumEntries * EntrySize + 4095U) / 4096U;
    if (ReadBlocks > 4U) {
      ReadBlocks = 4U;
    }
    Status = Bio->ReadBlocks (Bio, Bio->Media->MediaId, EntryLba, ReadBlocks * 4096U, GptBuf + 4096U);
    if (EFI_ERROR (Status)) {
      continue;
    }

    ZeroMem (BootA, sizeof (*BootA));
    ZeroMem (InitBootA, sizeof (*InitBootA));
    ZeroMem (VendorBootA, sizeof (*VendorBootA));
    ZeroMem (RecoveryA, sizeof (*RecoveryA));
    ZeroMem (VbmetaA, sizeof (*VbmetaA));
    ZeroMem (VbmetaSysA, sizeof (*VbmetaSysA));
    ZeroMem (VbmetaVndA, sizeof (*VbmetaVndA));

    for (EIdx = 0; EIdx < NumEntries && (EIdx * EntrySize + EntrySize) <= (ReadBlocks * 4096U); EIdx++) {
      CONST UINT8  *Ent = GptBuf + 4096U + (UINTN)EIdx * EntrySize;
      UINT64       FirstLba = ReadLe64 (Ent + 32);
      UINT64       LastLba  = ReadLe64 (Ent + 40);

      if ((FirstLba == 0) || (LastLba < FirstLba)) {
        continue;
      }
      if (TargetSlotChar == 'b') {
        if (GptNameEquals (Ent + 56, L"boot_b")) {
          BootA->FirstLba = FirstLba; BootA->LastLba = LastLba; BootA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"init_boot_b")) {
          InitBootA->FirstLba = FirstLba; InitBootA->LastLba = LastLba; InitBootA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vendor_boot_b")) {
          VendorBootA->FirstLba = FirstLba; VendorBootA->LastLba = LastLba; VendorBootA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"recovery_b")) {
          RecoveryA->FirstLba = FirstLba; RecoveryA->LastLba = LastLba; RecoveryA->Found = TRUE;
        } else if (!RecoveryA->Found && GptNameEquals (Ent + 56, L"recovery")) {
          RecoveryA->FirstLba = FirstLba; RecoveryA->LastLba = LastLba; RecoveryA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vbmeta_b")) {
          VbmetaA->FirstLba = FirstLba; VbmetaA->LastLba = LastLba; VbmetaA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vbmeta_system_b")) {
          VbmetaSysA->FirstLba = FirstLba; VbmetaSysA->LastLba = LastLba; VbmetaSysA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vbmeta_vendor_b")) {
          VbmetaVndA->FirstLba = FirstLba; VbmetaVndA->LastLba = LastLba; VbmetaVndA->Found = TRUE;
        }
      } else {
        if (GptNameEquals (Ent + 56, L"boot_a")) {
          BootA->FirstLba = FirstLba; BootA->LastLba = LastLba; BootA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"init_boot_a")) {
          InitBootA->FirstLba = FirstLba; InitBootA->LastLba = LastLba; InitBootA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vendor_boot_a")) {
          VendorBootA->FirstLba = FirstLba; VendorBootA->LastLba = LastLba; VendorBootA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"recovery_a")) {
          RecoveryA->FirstLba = FirstLba; RecoveryA->LastLba = LastLba; RecoveryA->Found = TRUE;
        } else if (!RecoveryA->Found && GptNameEquals (Ent + 56, L"recovery")) {
          RecoveryA->FirstLba = FirstLba; RecoveryA->LastLba = LastLba; RecoveryA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vbmeta_a")) {
          VbmetaA->FirstLba = FirstLba; VbmetaA->LastLba = LastLba; VbmetaA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vbmeta_system_a")) {
          VbmetaSysA->FirstLba = FirstLba; VbmetaSysA->LastLba = LastLba; VbmetaSysA->Found = TRUE;
        } else if (GptNameEquals (Ent + 56, L"vbmeta_vendor_a")) {
          VbmetaVndA->FirstLba = FirstLba; VbmetaVndA->LastLba = LastLba; VbmetaVndA->Found = TRUE;
        }
      }
    }

    if (BootA->Found && VendorBootA->Found) {
      *OutBlockIo = Bio;
      FreePool (Handles);
      FreePool (GptBuf);
      return EFI_SUCCESS;
    }
  }

  FreePool (Handles);
  FreePool (GptBuf);
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
ReadPartAligned (
  IN  EFI_BLOCK_IO_PROTOCOL  *Bio,
  IN  CONST O1_GPT_PART      *Part,
  IN  UINT64                 ByteOffset,
  IN  UINTN                  ByteCount,
  OUT VOID                   *OutBuf
  )
{
  UINT64  PartBytes;
  UINT64  StartLba;
  UINTN   HeadSkip;
  UINTN   TotalBlocks;
  UINT8   *Bounce;
  UINTN   Done;
  UINT8   *Dst;

  if (ByteCount == 0) {
    return EFI_SUCCESS;
  }
  PartBytes = (Part->LastLba - Part->FirstLba + 1ULL) * 4096ULL;
  if ((ByteOffset > PartBytes) || ((UINT64)ByteCount > PartBytes - ByteOffset)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  /* Fast path: offset, size, and destination buffer are all 4 KiB aligned */
  if (((ByteOffset & 4095ULL) == 0) && ((ByteCount & 4095U) == 0) && (((UINTN)OutBuf & 4095U) == 0)) {
    UINT64  CurLba = Part->FirstLba + (ByteOffset >> 12);
    UINTN   Rem    = ByteCount;
    UINT8   *Ptr   = (UINT8 *)OutBuf;
    while (Rem > 0) {
      UINTN       Chunk = (Rem > (4U * 1024U * 1024U)) ? (4U * 1024U * 1024U) : Rem;
      EFI_STATUS  St;
      FeedWatchdog ();
      St = Bio->ReadBlocks (Bio, Bio->Media->MediaId, CurLba, Chunk, Ptr);
      if (EFI_ERROR (St)) {
        return St;
      }
      CurLba += (Chunk >> 12);
      Ptr    += Chunk;
      Rem    -= Chunk;
    }
    return EFI_SUCCESS;
  }

  Bounce = AllocatePool (64U * 1024U);
  if (Bounce == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  StartLba    = Part->FirstLba + (ByteOffset >> 12);
  HeadSkip    = (UINTN)(ByteOffset & 4095ULL);
  TotalBlocks = (UINTN)(((UINT64)HeadSkip + (UINT64)ByteCount + 4095ULL) >> 12);
  Done        = 0;
  Dst         = (UINT8 *)OutBuf;

  while (TotalBlocks > 0) {
    UINTN       ChunkBlocks = (TotalBlocks > 16U) ? 16U : TotalBlocks;
    UINTN       ChunkBytes  = ChunkBlocks * 4096U;
    EFI_STATUS  Status;
    UINTN       Avail;
    UINTN       CopyLen;

    Status = Bio->ReadBlocks (Bio, Bio->Media->MediaId, StartLba, ChunkBytes, Bounce);
    if (EFI_ERROR (Status)) {
      FreePool (Bounce);
      return Status;
    }
    FeedWatchdog ();
    Avail   = ChunkBytes - HeadSkip;
    CopyLen = (ByteCount - Done < Avail) ? (ByteCount - Done) : Avail;
    CopyMem (Dst + Done, Bounce + HeadSkip, CopyLen);
    Done        += CopyLen;
    HeadSkip     = 0;
    StartLba    += ChunkBlocks;
    TotalBlocks -= ChunkBlocks;
  }

  FreePool (Bounce);
  return EFI_SUCCESS;
}

STATIC
VOID
ViewPstoreRamoops (
  VOID
  )
{
  CONST UINT32   *Hdr;
  UINT32         Sig;
  UINT32         Start;
  UINT32         Size;
  UINT32         ZoneSz;
  UINT64         ZoneAddr;
  CONST UINT8    *Ring;
  UINT8          *Linear;
  UINTN          *LineOffs;
  UINTN          LineCount;
  UINTN          Pos;
  UINTN          TopLine;
  UINTN          Cols     = 80U;
  UINTN          Rows     = 25U;
  UINTN          ViewRows = 19U;
  UINTN          MaxCols  = 78U;
  EFI_INPUT_KEY  Key;

  if (gST->ConOut != NULL) {
    if (!EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, (UINTN)gST->ConOut->Mode->Mode, &Cols, &Rows))) {
      ViewRows = (Rows > 6U) ? (Rows - 5U) : 16U;
      MaxCols  = (Cols > 2U) ? (Cols - 2U) : 78U;
      if (MaxCols > 110U) {
        MaxCols = 110U;
      }
    }
    gST->ConOut->ClearScreen (gST->ConOut);
  }
  if (gST->ConIn != NULL) {
    while (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
    }
  }
  FeedWatchdog ();

  ZoneAddr = O1_PSTORE_BASE + O1_PSTORE_CONSOLE_OFF;
  ZoneSz   = O1_PSTORE_CONSOLE_SZ - 12U;
  Hdr      = (CONST UINT32 *)(UINTN)ZoneAddr;
  Sig      = Hdr[0];
  Start    = Hdr[1];
  Size     = Hdr[2];

  if ((Sig != O1_PSTORE_SIG) || (Size == 0U) || (Size > ZoneSz) || (Start >= ZoneSz)) {
    /* Fallback: check dmesg-ramoops zone at 0xA0000000 */
    ZoneAddr = O1_PSTORE_BASE;
    ZoneSz   = 0x40000U - 12U;
    Hdr      = (CONST UINT32 *)(UINTN)ZoneAddr;
    Sig      = Hdr[0];
    Start    = Hdr[1];
    Size     = Hdr[2];
  }

  if ((Sig != O1_PSTORE_SIG) || (Size == 0U) || (Size > ZoneSz) || (Start >= ZoneSz)) {
    Print (L"=== Android PStore (0xA0000000 / 0xA0040000) ===\n\n");
    Print (L"No ramoops 'DBGC' buffer found.\n");
    Print (L"  0xA0000000: sig=0x%08x start=%u size=%u\n",
           *(CONST volatile UINT32 *)(UINTN)O1_PSTORE_BASE,
           *(CONST volatile UINT32 *)(UINTN)(O1_PSTORE_BASE + 4U),
           *(CONST volatile UINT32 *)(UINTN)(O1_PSTORE_BASE + 8U));
    Print (L"  0xA0040000: sig=0x%08x start=%u size=%u\n",
           *(CONST volatile UINT32 *)(UINTN)(O1_PSTORE_BASE + O1_PSTORE_CONSOLE_OFF),
           *(CONST volatile UINT32 *)(UINTN)(O1_PSTORE_BASE + O1_PSTORE_CONSOLE_OFF + 4U),
           *(CONST volatile UINT32 *)(UINTN)(O1_PSTORE_BASE + O1_PSTORE_CONSOLE_OFF + 8U));
    Print (L"\nRun item [3] ANDROID DEBUG (WDT->PSTORE) first.\n");
    PauseBeforeReturn ();
    return;
  }

  Linear = AllocatePool (Size + 1U);
  if (Linear == NULL) {
    Print (L"[ERR] Out of memory allocating %u B for pstore\n", Size);
    PauseBeforeReturn ();
    return;
  }

  Ring = (CONST UINT8 *)(UINTN)(ZoneAddr + 12U);
  if (Size == ZoneSz) {
    UINT32  TailLen = ZoneSz - Start;
    CopyMem (Linear, Ring + Start, TailLen);
    if (Start > 0U) {
      CopyMem (Linear + TailLen, Ring, Start);
    }
  } else {
    CopyMem (Linear, Ring, Size);
  }
  Linear[Size] = '\0';

  LineOffs = AllocatePool (16384U * sizeof (UINTN));
  if (LineOffs == NULL) {
    FreePool (Linear);
    PauseBeforeReturn ();
    return;
  }

  LineCount = 0;
  Pos       = 0;
  while ((Pos < Size) && (LineCount < 16384U)) {
    LineOffs[LineCount++] = Pos;
    while ((Pos < Size) && (Linear[Pos] != '\n')) {
      Pos++;
    }
    if ((Pos < Size) && (Linear[Pos] == '\n')) {
      Pos++;
    }
  }

  TopLine = (LineCount > ViewRows) ? (LineCount - ViewRows) : 0;

  while (TRUE) {
    UINTN  Row;
    FeedWatchdog ();
    if (gST->ConOut != NULL) {
      gST->ConOut->ClearScreen (gST->ConOut);
    }
    Print (L"=== PSTORE @ 0x%lx (size=%u B, lines %u..%u / %u) ===\n",
           ZoneAddr, Size,
           (UINT32)(TopLine + 1U),
           (UINT32)((TopLine + ViewRows < LineCount) ? (TopLine + ViewRows) : LineCount),
           (UINT32)LineCount);
    Print (L"[VOL+]=OLDER  [VOL-]=NEWER  [POWER]=BACK TO MENU\n\n");

    for (Row = 0; (Row < ViewRows) && (TopLine + Row < LineCount); Row++) {
      CHAR8  Buf[112];
      UINTN  S = LineOffs[TopLine + Row];
      UINTN  K = 0;
      while ((S < Size) && (Linear[S] != '\n') && (K < MaxCols)) {
        UINT8  Ch = Linear[S++];
        if (Ch == '\r') {
          continue;
        }
        Buf[K++] = ((Ch >= 0x20U) && (Ch < 0x7FU)) ? (CHAR8)Ch : '.';
      }
      Buf[K] = '\0';
      Print (L"%a\n", Buf);
    }

    while (TRUE) {
      FeedWatchdog ();
      if ((gST->ConIn != NULL) && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
        UINTN  Step = (ViewRows > 3U) ? (ViewRows - 2U) : 10U;
        if ((Key.ScanCode == SCAN_UP) || (Key.UnicodeChar == L'k') || (Key.UnicodeChar == L'w')) {
          TopLine = (TopLine > Step) ? (TopLine - Step) : 0;
          break;
        }
        if ((Key.ScanCode == SCAN_DOWN) || (Key.UnicodeChar == L'j') || (Key.UnicodeChar == L's')) {
          if (LineCount > ViewRows) {
            TopLine += Step;
            if (TopLine > LineCount - ViewRows) {
              TopLine = LineCount - ViewRows;
            }
          }
          break;
        }
        if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) || (Key.UnicodeChar == CHAR_LINEFEED) ||
            (Key.ScanCode == SCAN_ESC) || (Key.UnicodeChar == L'q'))
        {
          FreePool (LineOffs);
          FreePool (Linear);
          return;
        }
      }
      gBS->Stall (50000);
    }
  }
}

STATIC
EFI_STATUS
AllocPreferLow4G (
  IN  UINTN                 Pages,
  OUT EFI_PHYSICAL_ADDRESS  *OutAddr
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Addr;

  /* Prefer Low RAM 1 (< 0x020000000, OS2+OS3+OS4 safe RAM right next to stock ABL 0x0A200000) */
  Addr   = 0x01FFFFFFFULL;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiLoaderData, Pages, &Addr);
  if (!EFI_ERROR (Status)) {
    *OutAddr = Addr;
    return EFI_SUCCESS;
  }

  /* Next fallback: Low RAM 2 (< 0x090000000, well below rsv_mem_pstore @ 0xA0000000) */
  Addr   = 0x08FFFFFFFULL;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiLoaderData, Pages, &Addr);
  if (!EFI_ERROR (Status)) {
    *OutAddr = Addr;
    return EFI_SUCCESS;
  }

  /* Final fallback: anywhere in clean ConventionalMemory (Bank 1 0x104000000..0x3FFFFE000) */
  Status = gBS->AllocatePages (AllocateAnyPages, EfiLoaderData, Pages, &Addr);
  if (!EFI_ERROR (Status)) {
    *OutAddr = Addr;
  }
  return Status;
}

STATIC
UINT32
PatchSlotSuffixTo (
  IN OUT CHAR8  *Buf,
  IN     UINTN  Len,
  IN     CHAR8  TargetSlotChar
  )
{
  STATIC CONST CHAR8  Key[] = "slot_suffix";
  UINTN               KeyLen = sizeof (Key) - 1;
  UINTN               Pos;
  UINT32              Hits = 0;
  CHAR8               OtherSlotChar = (TargetSlotChar == 'b') ? 'a' : 'b';

  if ((Buf == NULL) || (Len < KeyLen + 3)) {
    return 0;
  }

  for (Pos = 0; Pos + KeyLen + 2 <= Len; Pos++) {
    if (CompareMem (Buf + Pos, Key, KeyLen) == 0) {
      UINTN  Scan;
      for (Scan = Pos + KeyLen; Scan + 1 < Len && Scan < Pos + KeyLen + 10; Scan++) {
        if (Buf[Scan] == '\n' || Buf[Scan] == '\r') {
          break;
        }
        if ((Buf[Scan] == '_') && (Buf[Scan + 1] == OtherSlotChar)) {
          Buf[Scan + 1] = TargetSlotChar;
          Hits++;
          break;
        }
        if ((Buf[Scan] == '_') && (Buf[Scan + 1] == TargetSlotChar)) {
          Hits++;
          break;
        }
      }
    }
  }
  return Hits;
}

STATIC
EFI_STATUS
ReadFileAt (
  IN  EFI_FILE_PROTOCOL  *File,
  IN  UINT64             Offset,
  IN  UINTN              Size,
  OUT VOID               *Dst
  )
{
  EFI_STATUS  Status;
  UINTN       ReadSz;

  if ((File == NULL) || (Dst == NULL) || (Size == 0U)) {
    return EFI_INVALID_PARAMETER;
  }
  Status = File->SetPosition (File, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  ReadSz = Size;
  Status = File->Read (File, &ReadSz, Dst);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  return (ReadSz == Size) ? EFI_SUCCESS : EFI_END_OF_FILE;
}

STATIC
VOID
ConnectFsControllers (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles = NULL;
  UINTN       HandleCount = 0;
  UINTN       Idx;
  UINTN       SfsCount = 0;
  EFI_HANDLE  *SfsHandles = NULL;

  /* Fast path: bind DiskIo -> PartitionDxe -> FatDxe onto already-published BlockIo (e.g. O1UfsDxe LUN2) */
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (!EFI_ERROR (Status) && (Handles != NULL)) {
    for (Idx = 0; Idx < HandleCount; Idx++) {
      FeedWatchdog ();
      gBS->ConnectController (Handles[Idx], NULL, NULL, TRUE);
    }
    FreePool (Handles);
    Handles = NULL;
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &SfsCount, &SfsHandles);
  if (!EFI_ERROR (Status) && (SfsHandles != NULL)) {
    FreePool (SfsHandles);
    if (SfsCount > 0U) {
      return;
    }
  }

  /* Fallback (e.g. USB-boot boards such as violin): connect all controllers so external ESP volumes appear */
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &HandleCount, &Handles);
  if (!EFI_ERROR (Status) && (Handles != NULL)) {
    for (Idx = 0; Idx < HandleCount; Idx++) {
      FeedWatchdog ();
      gBS->ConnectController (Handles[Idx], NULL, NULL, TRUE);
    }
    FreePool (Handles);
  }
}

STATIC
BOOLEAN
OpenEspAndroidBootImg (
  IN  UINT8              *HdrBuf,
  OUT UINT8              KernHead[64],
  OUT UINT32             *OutKernelSize,
  OUT UINT32             *OutBootRdSize,
  OUT UINT32             *OutBootHdrVer,
  OUT CHAR8              BootCmdline[1537],
  OUT EFI_FILE_PROTOCOL  **OutFile,
  OUT CONST CHAR16       **OutPath
  )
{
  STATIC CONST CHAR16  *CandidatePaths[] = {
    L"\\EFI\\Android\\boot.img",
    L"\\EFI\\Android\\boot_a.img",
    L"\\EFI\\Android\\boot_b.img",
    L"\\Android\\boot.img"
  };
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles = NULL;
  UINTN       Count = 0;
  UINTN       Hi;
  UINTN       Pi;

  *OutFile = NULL;
  *OutPath = NULL;

  /* O1MultiBootMenuLib runs before BDS ConnectAll; bind PartitionDxe + FatDxe so ESP is visible */
  ConnectFsControllers ();

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL) || (Count == 0U)) {
    return FALSE;
  }

  for (Hi = 0; Hi < Count; Hi++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs = NULL;
    EFI_FILE_PROTOCOL                *Root = NULL;

    if (EFI_ERROR (gBS->HandleProtocol (Handles[Hi], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) ||
        (Sfs == NULL) || EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)) || (Root == NULL))
    {
      continue;
    }

    for (Pi = 0; Pi < ARRAY_SIZE (CandidatePaths); Pi++) {
      EFI_FILE_PROTOCOL  *File = NULL;
      UINT32             CandKernSz;
      UINT32             CandRdSz;
      UINT32             CandBootVer;

      if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)CandidatePaths[Pi], EFI_FILE_MODE_READ, 0)) || (File == NULL)) {
        continue;
      }
      if (EFI_ERROR (ReadFileAt (File, 0ULL, 4096U, HdrBuf)) || (CompareMem (HdrBuf, "ANDROID!", 8) != 0)) {
        File->Close (File);
        continue;
      }
      CandKernSz  = ReadLe32 (HdrBuf + 8);
      CandRdSz    = ReadLe32 (HdrBuf + 12);
      CandBootVer = ReadLe32 (HdrBuf + 40);
      if ((CandBootVer < 3U) || (CandKernSz < (8U * 1024U * 1024U)) || (CandKernSz > (90U * 1024U * 1024U))) {
        File->Close (File);
        continue;
      }
      if (EFI_ERROR (ReadFileAt (File, BOOT_IMG_PAGE_SIZE, 64U, KernHead)) || (CompareMem (KernHead + 56, "ARMd", 4) != 0)) {
        File->Close (File);
        continue;
      }

      ZeroMem (BootCmdline, 1537);
      CopyMem (BootCmdline, HdrBuf + 44, 1536);
      BootCmdline[1536] = '\0';
      *OutKernelSize = CandKernSz;
      *OutBootRdSize = CandRdSz;
      *OutBootHdrVer = CandBootVer;
      *OutFile       = File;
      *OutPath       = CandidatePaths[Pi];
      Root->Close (Root);
      FreePool (Handles);
      return TRUE;
    }

    Root->Close (Root);
  }

  FreePool (Handles);
  return FALSE;
}

STATIC
CHAR8
FindOppositeSlotInText (
  IN CONST CHAR8  *Text,
  IN UINTN        Len
  )
{
  STATIC CONST CHAR8  Key[] = "slot_suffix";
  UINTN               KeyLen = sizeof (Key) - 1;
  UINTN               Pos;

  if ((Text == NULL) || (Len < KeyLen + 2U)) {
    return '\0';
  }
  for (Pos = 0; Pos + KeyLen + 2U <= Len; Pos++) {
    if (CompareMem (Text + Pos, Key, KeyLen) == 0) {
      UINTN  Scan;
      for (Scan = Pos + KeyLen; Scan + 1U < Len && Scan < Pos + KeyLen + 16U; Scan++) {
        if ((Text[Scan] == '\n') || (Text[Scan] == '\r') || (Text[Scan] == '\0')) {
          break;
        }
        if ((Text[Scan] == '_') && (Text[Scan + 1U] == 'a')) {
          return 'b';
        }
        if ((Text[Scan] == '_') && (Text[Scan + 1U] == 'b')) {
          return 'a';
        }
      }
    }
  }
  return '\0';
}

STATIC
CHAR8
DetectAndroidTargetSlot (
  IN CONST VOID   *LiveFdt,
  IN CONST CHAR8  *LiveBcText OPTIONAL,
  IN UINTN        LiveBcLen
  )
{
  INT32        ChosenOff;
  INT32        BaLen = 0;
  CONST CHAR8  *Ba;
  CHAR8        Slot;

  /* 1. Prefer live ABL bootconfig (XRING O1 stores androidboot.slot_suffix = "_a"/"_b" here) */
  if ((LiveBcText != NULL) && (LiveBcLen > 0U)) {
    Slot = FindOppositeSlotInText (LiveBcText, LiveBcLen);
    if (Slot != '\0') {
      return Slot;
    }
  }

  /* 2. Fallback to FDT /chosen/bootargs */
  ChosenOff = FdtPathOffset (LiveFdt, "/chosen");
  if (ChosenOff >= 0) {
    Ba = FdtGetProp (LiveFdt, ChosenOff, "bootargs", &BaLen);
    if ((Ba != NULL) && (BaLen > 0)) {
      Slot = FindOppositeSlotInText (Ba, (UINTN)BaLen);
      if (Slot != '\0') {
        return Slot;
      }
    }
  }
  {
    CONST CHAR8 *DefSuffix = (CONST CHAR8 *)FixedPcdGetPtr (PcdO1AndroidSlotSuffix);
    if ((DefSuffix != NULL) && (DefSuffix[0] == '_') && ((DefSuffix[1] == 'a') || (DefSuffix[1] == 'b'))) {
      return DefSuffix[1];
    }
  }
  return 'a';
}

STATIC
BOOLEAN
CmdlineHasToken (
  IN CONST CHAR8  *Cmdline,
  IN CONST CHAR8  *Tok,
  IN UINTN        TokLen
  )
{
  CONST CHAR8  *Cur = Cmdline;

  while (*Cur != '\0') {
    while (*Cur == ' ' || *Cur == '\t') {
      Cur++;
    }
    if (*Cur == '\0') {
      break;
    }
    CONST CHAR8  *Start = Cur;
    while (*Cur != '\0' && *Cur != ' ' && *Cur != '\t') {
      Cur++;
    }
    if (((UINTN)(Cur - Start) == TokLen) && (CompareMem (Start, Tok, TokLen) == 0)) {
      return TRUE;
    }
  }
  return FALSE;
}

STATIC
VOID
AppendMissingCmdlineTokens (
  IN OUT CHAR8        *Dst,
  IN     UINTN        DstCap,
  IN     CONST CHAR8  *Extra
  )
{
  CONST CHAR8  *Cur = Extra;

  if ((Dst == NULL) || (Extra == NULL) || (DstCap == 0)) {
    return;
  }
  while (*Cur != '\0') {
    while (*Cur == ' ' || *Cur == '\t') {
      Cur++;
    }
    if (*Cur == '\0') {
      break;
    }
    CONST CHAR8  *Start = Cur;
    while (*Cur != '\0' && *Cur != ' ' && *Cur != '\t') {
      Cur++;
    }
    UINTN  TokLen = (UINTN)(Cur - Start);
    if ((TokLen > 0) && !CmdlineHasToken (Dst, Start, TokLen)) {
      UINTN  DstLen = AsciiStrLen (Dst);
      UINTN  Need   = ((DstLen > 0) ? 1U : 0U) + TokLen + 1U;
      if (DstLen + Need <= DstCap) {
        if (DstLen > 0) {
          Dst[DstLen++] = ' ';
        }
        CopyMem (Dst + DstLen, Start, TokLen);
        Dst[DstLen + TokLen] = '\0';
      }
    }
  }
}

typedef struct {
  CHAR8  BootFp[128];
  CHAR8  VndrFp[128];
  CHAR8  InitFp[128];
} O1_VBMETA_FPS;

STATIC
BOOLEAN
ExtractAvbProp (
  IN  CONST UINT8  *AvbBuf,
  IN  UINTN        AvbLen,
  IN  CONST CHAR8  *Key,
  OUT CHAR8        *OutVal,
  IN  UINTN        OutCap
  )
{
  UINT64  AuthSz;
  UINT64  AuxSz;
  UINT64  DescOff;
  UINT64  DescSz;
  UINTN   KeyLen;
  UINTN   Pos;
  CONST UINT8  *Descs;

  if ((AvbBuf == NULL) || (AvbLen < 256U) || (CompareMem (AvbBuf, "AVB0", 4) != 0) || (OutCap < 2U)) {
    return FALSE;
  }
  AuthSz  = ReadBe64 (AvbBuf + 12);
  AuxSz   = ReadBe64 (AvbBuf + 20);
  DescOff = ReadBe64 (AvbBuf + 96);
  DescSz  = ReadBe64 (AvbBuf + 104);
  if ((AuthSz > AvbLen) || (AuxSz > AvbLen) || ((256ULL + AuthSz + AuxSz) > (UINT64)AvbLen) ||
      (DescOff > AuxSz) || (DescSz > (AuxSz - DescOff)))
  {
    return FALSE;
  }
  Descs  = AvbBuf + 256U + (UINTN)AuthSz + (UINTN)DescOff;
  KeyLen = AsciiStrLen (Key);
  Pos    = 0;
  while (Pos + 16U <= (UINTN)DescSz) {
    UINT64  Tag    = ReadBe64 (Descs + Pos);
    UINT64  NBytes = ReadBe64 (Descs + Pos + 8U);
    if ((NBytes > (UINT64)((UINTN)DescSz - Pos - 16U)) || ((NBytes & 7ULL) != 0ULL)) {
      break;
    }
    if ((Tag == 0ULL) && (NBytes >= 16ULL)) {
      CONST UINT8  *Body = Descs + Pos + 16U;
      UINT64       KLen  = ReadBe64 (Body);
      UINT64       VLen  = ReadBe64 (Body + 8U);
      if ((KLen == (UINT64)KeyLen) && (VLen > 0ULL) && ((16ULL + KLen + 1ULL + VLen) <= NBytes) &&
          (CompareMem (Body + 16U, Key, KeyLen) == 0))
      {
        UINTN  CopyLen = ((UINTN)VLen < (OutCap - 1U)) ? (UINTN)VLen : (OutCap - 1U);
        CopyMem (OutVal, Body + 16U + KeyLen + 1U, CopyLen);
        OutVal[CopyLen] = '\0';
        return TRUE;
      }
    }
    Pos += 16U + (UINTN)NBytes;
  }
  return FALSE;
}

STATIC
BOOLEAN
ExtractAvbFooterProp (
  IN  EFI_BLOCK_IO_PROTOCOL  *Bio,
  IN  CONST O1_GPT_PART      *Part OPTIONAL,
  IN  EFI_FILE_PROTOCOL      *File OPTIONAL,
  IN  CONST CHAR8            *Key,
  OUT CHAR8                  *OutVal,
  IN  UINTN                  OutCap
  )
{
  UINT8       Footer[64];
  UINT64      TotalSz = 0;
  UINT64      VbOff;
  UINT64      VbSz;
  UINT8       *AvbBuf;
  EFI_STATUS  Status;
  BOOLEAN     Ok;

  OutVal[0] = '\0';
  if (File != NULL) {
    Status = File->SetPosition (File, 0xFFFFFFFFFFFFFFFFULL);
    if (EFI_ERROR (Status) || EFI_ERROR (File->GetPosition (File, &TotalSz)) || (TotalSz < 64ULL)) {
      return FALSE;
    }
    Status = ReadFileAt (File, TotalSz - 64ULL, 64U, Footer);
  } else if ((Bio != NULL) && (Part != NULL) && Part->Found) {
    TotalSz = (Part->LastLba - Part->FirstLba + 1ULL) * 4096ULL;
    if (TotalSz < 64ULL) {
      return FALSE;
    }
    Status = ReadPartAligned (Bio, Part, TotalSz - 64ULL, 64U, Footer);
  } else {
    return FALSE;
  }
  if (EFI_ERROR (Status) || (CompareMem (Footer, "AVBf", 4) != 0)) {
    return FALSE;
  }
  VbOff = ReadBe64 (Footer + 20);
  VbSz  = ReadBe64 (Footer + 28);
  if ((VbSz < 256ULL) || (VbSz > 65536ULL) || (VbOff > TotalSz) || (VbSz > (TotalSz - VbOff))) {
    return FALSE;
  }
  AvbBuf = AllocatePool ((UINTN)VbSz);
  if (AvbBuf == NULL) {
    return FALSE;
  }
  Status = (File != NULL)
    ? ReadFileAt (File, VbOff, (UINTN)VbSz, AvbBuf)
    : ReadPartAligned (Bio, Part, VbOff, (UINTN)VbSz, AvbBuf);
  Ok = (!EFI_ERROR (Status)) && ExtractAvbProp (AvbBuf, (UINTN)VbSz, Key, OutVal, OutCap);
  FreePool (AvbBuf);
  return Ok;
}

STATIC
BOOLEAN
HashOneAvbPartition (
  IN     EFI_BLOCK_IO_PROTOCOL  *Bio,
  IN     CONST O1_GPT_PART      *Part,
  IN OUT O1_SHA256_CTX          *Sha,
  IN OUT UINT64                 *TotalSize,
  OUT    UINT32                 *OutFlags OPTIONAL,
  OUT    O1_VBMETA_FPS          *OutFps OPTIONAL
  )
{
  UINT8       Hdr[256];
  UINT64      AuthSz;
  UINT64      AuxSz;
  UINT64      ImgSz;
  UINT64      PartBytes;
  UINT8       *Buf;
  EFI_STATUS  Status;

  if (!Part->Found) {
    return FALSE;
  }
  Status = ReadPartAligned (Bio, Part, 0, sizeof (Hdr), Hdr);
  if (EFI_ERROR (Status) || (CompareMem (Hdr, "AVB0", 4) != 0)) {
    return FALSE;
  }
  AuthSz    = ReadBe64 (Hdr + 12);
  AuxSz     = ReadBe64 (Hdr + 20);
  ImgSz     = 256ULL + AuthSz + AuxSz;
  PartBytes = (Part->LastLba - Part->FirstLba + 1ULL) * 4096ULL;
  if ((ImgSz < 256ULL) || (ImgSz > (1024ULL * 1024ULL)) || (ImgSz > PartBytes)) {
    return FALSE;
  }
  if (OutFlags != NULL) {
    *OutFlags = ReadBe32 (Hdr + 120);
  }
  Buf = AllocatePool ((UINTN)ImgSz);
  if (Buf == NULL) {
    return FALSE;
  }
  Status = ReadPartAligned (Bio, Part, 0, (UINTN)ImgSz, Buf);
  if (!EFI_ERROR (Status)) {
    O1Sha256Update (Sha, Buf, (UINTN)ImgSz);
    *TotalSize += ImgSz;
    if (OutFps != NULL) {
      (VOID)ExtractAvbProp (Buf, (UINTN)ImgSz, "com.android.build.boot.fingerprint", OutFps->BootFp, sizeof (OutFps->BootFp));
      (VOID)ExtractAvbProp (Buf, (UINTN)ImgSz, "com.android.build.vendor_boot.fingerprint", OutFps->VndrFp, sizeof (OutFps->VndrFp));
      (VOID)ExtractAvbProp (Buf, (UINTN)ImgSz, "com.android.build.init_boot.fingerprint", OutFps->InitFp, sizeof (OutFps->InitFp));
    }
  }
  FreePool (Buf);
  return !EFI_ERROR (Status);
}

STATIC
BOOLEAN
TryParseBootconfigAtEnd (
  IN  UINT64  WindowStart,
  IN  UINT64  RdEnd,
  IN  BOOLEAN RequireAndroidBoot,
  OUT CHAR8   **OutText,
  OUT UINTN   *OutTextLen,
  OUT UINTN   *OutTextCap
  )
{
  CONST UINT8  *Tail;
  UINT32       BcSize;
  UINT32       BcCsum;
  UINT32       CalcCsum;
  CONST UINT8  *BcData;
  UINT32       Idx;
  CHAR8        *Copy;
  UINTN        ActualLen;

  if ((RdEnd <= WindowStart) || ((RdEnd - WindowStart) < BOOTCONFIG_TRAILER_LEN)) {
    return FALSE;
  }
  Tail = (CONST UINT8 *)(UINTN)(RdEnd - BOOTCONFIG_TRAILER_LEN);
  if (CompareMem (Tail + 8, "#BOOTCONFIG\n", BOOTCONFIG_MAGIC_LEN) != 0) {
    return FALSE;
  }
  BcSize = ReadLe32 (Tail + 0);
  BcCsum = ReadLe32 (Tail + 4);
  if ((BcSize == 0) || (BcSize > 65536U) || ((UINT64)BcSize > (RdEnd - WindowStart - BOOTCONFIG_TRAILER_LEN))) {
    return FALSE;
  }
  BcData   = (CONST UINT8 *)(UINTN)(RdEnd - BOOTCONFIG_TRAILER_LEN - BcSize);
  CalcCsum = 0;
  for (Idx = 0; Idx < BcSize; Idx++) {
    CalcCsum += (UINT32)BcData[Idx];
  }
  if (CalcCsum != BcCsum) {
    if (!RequireAndroidBoot) {
      Print (L"[WARN] Live bootconfig checksum mismatch (%08x != %08x), ignoring\n", CalcCsum, BcCsum);
    }
    return FALSE;
  }

  ActualLen = BcSize;
  while ((ActualLen > 0) && (BcData[ActualLen - 1] == 0)) {
    ActualLen--;
  }
  if (RequireAndroidBoot) {
    BOOLEAN  HasKey = FALSE;
    UINTN    Pos;
    for (Pos = 0; Pos + 12U <= ActualLen; Pos++) {
      if (CompareMem (BcData + Pos, "androidboot.", 12U) == 0) {
        HasKey = TRUE;
        break;
      }
    }
    if (!HasKey) {
      return FALSE;
    }
  }

  Copy = AllocateZeroPool (ActualLen + 4096U);
  if (Copy == NULL) {
    return FALSE;
  }
  CopyMem (Copy, BcData, ActualLen);
  *OutText    = Copy;
  *OutTextLen = ActualLen;
  *OutTextCap = ActualLen + 4096U;
  return TRUE;
}

STATIC
BOOLEAN
ExtractBootargsKeyValue (
  IN  CONST CHAR8  *Bootargs,
  IN  UINTN        BootargsLen,
  IN  CONST CHAR8  *Prefix,
  OUT CHAR8        *OutVal,
  IN  UINTN        OutCap
  )
{
  UINTN  PfxLen;
  UINTN  Pos;

  if ((Bootargs == NULL) || (Prefix == NULL) || (OutVal == NULL) || (OutCap < 2U)) {
    return FALSE;
  }
  PfxLen = AsciiStrLen (Prefix);
  Pos    = 0;
  while (Pos < BootargsLen && Bootargs[Pos] != '\0') {
    while (Pos < BootargsLen && (Bootargs[Pos] == ' ' || Bootargs[Pos] == '\t')) {
      Pos++;
    }
    if (Pos >= BootargsLen || Bootargs[Pos] == '\0') {
      break;
    }
    UINTN  Start = Pos;
    while (Pos < BootargsLen && Bootargs[Pos] != '\0' && Bootargs[Pos] != ' ' && Bootargs[Pos] != '\t') {
      Pos++;
    }
    UINTN  TokLen = Pos - Start;
    if ((TokLen > PfxLen) && (CompareMem (Bootargs + Start, Prefix, PfxLen) == 0)) {
      UINTN  VLen = TokLen - PfxLen;
      if (VLen >= OutCap) {
        VLen = OutCap - 1U;
      }
      CopyMem (OutVal, Bootargs + Start + PfxLen, VLen);
      OutVal[VLen] = '\0';
      return TRUE;
    }
  }
  return FALSE;
}

STATIC
BOOLEAN
ExtractLiveBootconfig (
  IN  CONST VOID  *LiveFdt,
  OUT CHAR8       **OutText,
  OUT UINTN       *OutTextLen,
  OUT UINTN       *OutTextCap
  )
{
  INT32        ChosenOff;
  CONST UINT8  *PropStart;
  CONST UINT8  *PropEnd;
  INT32        LenStart = 0;
  INT32        LenEnd   = 0;
  UINT64       RdStart  = 0ULL;
  UINT64       RdEnd    = 0ULL;
  UINT64       ScanAddr;

  *OutText    = NULL;
  *OutTextLen = 0;
  *OutTextCap = 0;

  ChosenOff = FdtSubnodeOffset (LiveFdt, 0, "chosen");
  if (ChosenOff >= 0) {
    PropStart = FdtGetProp (LiveFdt, ChosenOff, "linux,initrd-start", &LenStart);
    PropEnd   = FdtGetProp (LiveFdt, ChosenOff, "linux,initrd-end", &LenEnd);
    if ((PropStart != NULL) && (PropEnd != NULL)) {
      RdStart = ReadBeAddr (PropStart, LenStart);
      RdEnd   = ReadBeAddr (PropEnd, LenEnd);
      /* Priority 1: Exact ABL initrd bounds inside mapped Boot Initrd window (0x0A000000..0x0C000000) */
      if ((RdStart >= 0x00A000000ULL) && (RdEnd <= 0x00C000000ULL) &&
          TryParseBootconfigAtEnd (RdStart, RdEnd, FALSE, OutText, OutTextLen, OutTextCap))
      {
        return TRUE;
      }
    }
  }

  /* Priority 2 (HyperOS 4.0.6 / Android 17 fallback): scan mapped Boot Initrd window
   * [0x0A200000, 0x0C000000) for verified #BOOTCONFIG\n trailer + 32-bit checksum. */
  for (ScanAddr = 0x00A200000ULL + 8ULL; ScanAddr + BOOTCONFIG_MAGIC_LEN <= 0x00C000000ULL; ScanAddr += 4ULL) {
    CONST UINT8  *P = (CONST UINT8 *)(UINTN)ScanAddr;
    if ((P[0] == '#') && (P[1] == 'B') && (CompareMem (P, "#BOOTCONFIG\n", BOOTCONFIG_MAGIC_LEN) == 0)) {
      UINT64  CandEnd = ScanAddr + BOOTCONFIG_MAGIC_LEN;
      if (TryParseBootconfigAtEnd (0x00A000000ULL, CandEnd, TRUE, OutText, OutTextLen, OutTextCap)) {
        Print (L"      [INFO] Recovered live bootconfig via Boot Initrd scan @ 0x%lx (%u B)\n",
               CandEnd, (UINT32)(*OutTextLen));
        return TRUE;
      }
    }
  }

  Print (L"      [WARN] Live bootconfig not found (chosen initrd=0x%lx..0x%lx)\n", RdStart, RdEnd);
  return FALSE;
}

EFI_STATUS
EFIAPI
O1AndroidBootMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL  *Bio = NULL;
  EFI_FILE_PROTOCOL      *EspBootFile = NULL;
  CONST CHAR16           *EspBootPath = NULL;
  O1_GPT_PART            BootA;
  O1_GPT_PART            InitBootA;
  O1_GPT_PART            VendorBootA;
  O1_GPT_PART            RecoveryA;
  O1_GPT_PART            VbmetaA;
  O1_GPT_PART            VbmetaSysA;
  O1_GPT_PART            VbmetaVndA;
  VOID                   *LiveFdt = NULL;
  UINT8                  *HdrBuf = NULL;
  UINT32                 BootHdrVer = 0;
  UINT32                 KernelSize = 0;
  UINT32                 BootRdSize = 0;
  UINT8                  KernHead[64];
  UINT64                 TextOffset;
  UINT64                 ImageSize;
  UINTN                  KernelAllocPages = 0;
  EFI_PHYSICAL_ADDRESS   KernelAllocBase  = 0;
  EFI_PHYSICAL_ADDRESS   KernelEntry      = 0;
  UINT32                 VndrVer  = 0;
  UINT32                 VndrPage = 0;
  UINT32                 VndrHdrSz;
  UINT32                 VndrRdSz;
  UINT32                 VndrDtbSz;
  UINT32                 VndrVrtSz = 0;
  UINT32                 VndrVrtNum = 0;
  UINT32                 VndrVrtEntSz = 0;
  UINT32                 VndrBcSz = 0;
  UINT64                 VndrRdOff;
  UINT64                 VndrVrtOff;
  UINT64                 VndrBcOff;
  CHAR8                  BootCmdline[1537];
  CHAR8                  VndrCmdline[2049];
  CHAR8                  RecCmdline[1537];
  UINT8                  *VrtBuf = NULL;
  UINT32                 InitRdSize = 0;
  UINT64                 InitRdOff  = 0;
  UINT32                 RecRdSize  = 0;
  UINT64                 RecRdOff   = 0;
  CHAR8                  *BcText = NULL;
  UINTN                  BcTextLen = 0;
  UINTN                  BcTextCap = 0;
  BOOLEAN                GotLiveBc = FALSE;
  UINT32                 BcAlignedSz;
  UINT32                 BcCsum;
  UINTN                  TotalRdCap;
  UINTN                  InitrdPages = 0;
  EFI_PHYSICAL_ADDRESS   InitrdBase  = 0;
  UINTN                  RdPos       = 0;
  UINTN                  FdtAllocPages = 0;
  EFI_PHYSICAL_ADDRESS   FdtAllocBase  = 0;
  EFI_PHYSICAL_ADDRESS   NewFdtBase  = 0;
  UINTN                  NewFdtCap   = 0;
  INT32                  ChosenOff;
  UINTN                  MapSize;
  UINTN                  MapKey;
  UINTN                  DescSize;
  UINT32                 DescVer;
  EFI_MEMORY_DESCRIPTOR  *MemMap = NULL;
  UINTN                  Retry;
  UINT64                 BootMode;
  BOOLEAN                DebugWdtMode;
  BOOLEAN                RecoveryMode;

  ZeroMem (RecCmdline, sizeof (RecCmdline));
  BootMode = *(volatile UINT64 *)(UINTN)O1_ANDROID_MODE_ADDR;
  *(volatile UINT64 *)(UINTN)O1_ANDROID_MODE_ADDR = 0ULL;
  if (BootMode == O1_ANDROID_MODE_VIEW) {
    ViewPstoreRamoops ();
    return EFI_SUCCESS;
  }
  DebugWdtMode = (BootMode == O1_ANDROID_MODE_DBG);
  RecoveryMode = (BootMode == O1_ANDROID_MODE_REC);

  if (gST->ConOut != NULL) {
    gST->ConOut->ClearScreen (gST->ConOut);
  }
  FeedWatchdog ();
  if (DebugWdtMode) {
    Print (L"=== Project Silicium -> Android (Auto Slot) DEBUG (WDT->PSTORE) ===\n\n");
    ZeroMem ((VOID *)(UINTN)O1_PSTORE_BASE, O1_PSTORE_LINUX_SIZE);
    WriteBackDataCacheRange ((VOID *)(UINTN)O1_PSTORE_BASE, O1_PSTORE_LINUX_SIZE);
  } else if (RecoveryMode) {
    Print (L"=== Project Silicium -> Android Recovery Direct Boot ===\n\n");
  } else {
    Print (L"=== Project Silicium -> Android (Auto Slot) Direct Boot ===\n\n");
  }

  /* [1/5] Locate FDT & LUN 2 partitions */
  Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, &LiveFdt);
  if (EFI_ERROR (Status) || (LiveFdt == NULL) || (FdtCheckHeader (LiveFdt) != 0)) {
    Print (L"[ERR] Original FDT not found in UEFI ConfigurationTable (%r)\n", Status);
    PauseBeforeReturn ();
    return EFI_NOT_FOUND;
  }

  /* Extract live ABL bootconfig BEFORE slot detection so androidboot.slot_suffix = "_a"/"_b" is visible */
  GotLiveBc = ExtractLiveBootconfig (LiveFdt, &BcText, &BcTextLen, &BcTextCap);

  CHAR8    TargetSlotChar = DetectAndroidTargetSlot (LiveFdt, BcText, BcTextLen);
  CHAR8    SlotSuffixStr[3];
  UINTN    Attempt;
  BOOLEAN  FoundAndroid = FALSE;

  HdrBuf = AllocatePool (4096U);
  if (HdrBuf == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Fail;
  }

  /* Priority 1: Load Android boot.img from ESP (\EFI\Android\boot.img, etc.) first */
  if (OpenEspAndroidBootImg (HdrBuf, KernHead, &KernelSize, &BootRdSize, &BootHdrVer, BootCmdline, &EspBootFile, &EspBootPath)) {
    for (Attempt = 0; Attempt < 2U; Attempt++) {
      CHAR8   CandSlot = (Attempt == 0U) ? TargetSlotChar : ((TargetSlotChar == 'b') ? 'a' : 'b');
      UINT32  CandVndrVer;
      UINT32  CandVndrPage;

      Status = LocateLun2AndPartitions (CandSlot, &Bio, &BootA, &InitBootA, &VendorBootA, &RecoveryA, &VbmetaA, &VbmetaSysA, &VbmetaVndA);
      if (EFI_ERROR (Status)) {
        continue;
      }
      Status = ReadPartAligned (Bio, &VendorBootA, 0, 4096U, HdrBuf);
      if (EFI_ERROR (Status) || (CompareMem (HdrBuf, "VNDRBOOT", 8) != 0)) {
        continue;
      }
      CandVndrVer  = ReadLe32 (HdrBuf + 8);
      CandVndrPage = ReadLe32 (HdrBuf + 12);
      if ((CandVndrVer < 3U) || (CandVndrPage < 2048U) || (CandVndrPage > 16384U)) {
        continue;
      }
      VndrVer        = CandVndrVer;
      VndrPage       = CandVndrPage;
      TargetSlotChar = CandSlot;
      FoundAndroid   = TRUE;
      break;
    }
    if (!FoundAndroid && (EspBootFile != NULL)) {
      EspBootFile->Close (EspBootFile);
      EspBootFile = NULL;
      EspBootPath = NULL;
    }
  }

  /* Priority 2: Fallback to opposite-slot (then other-slot) LUN 2 boot_<slot> + vendor_boot_<slot> */
  if (!FoundAndroid) {
    for (Attempt = 0; Attempt < 2U; Attempt++) {
      CHAR8   CandSlot = (Attempt == 0U) ? TargetSlotChar : ((TargetSlotChar == 'b') ? 'a' : 'b');
      UINT32  CandBootVer;
      UINT32  CandKernSz;
      UINT32  CandRdSz;
      UINT32  CandVndrVer;
      UINT32  CandVndrPage;

      Status = LocateLun2AndPartitions (CandSlot, &Bio, &BootA, &InitBootA, &VendorBootA, &RecoveryA, &VbmetaA, &VbmetaSysA, &VbmetaVndA);
      if (EFI_ERROR (Status)) {
        continue;
      }
      Status = ReadPartAligned (Bio, &BootA, 0, 4096U, HdrBuf);
      if (EFI_ERROR (Status) || (CompareMem (HdrBuf, "ANDROID!", 8) != 0)) {
        continue;
      }
      CandKernSz  = ReadLe32 (HdrBuf + 8);
      CandRdSz    = ReadLe32 (HdrBuf + 12);
      CandBootVer = ReadLe32 (HdrBuf + 40);
      /* Linux ARM64 Image is 8..90 MiB with BootHdr v3+; Project Silicium UEFI FD is ~2-4 MiB */
      if ((CandBootVer < 3U) || (CandKernSz < (8U * 1024U * 1024U)) || (CandKernSz > (90U * 1024U * 1024U))) {
        continue;
      }
      Status = ReadPartAligned (Bio, &BootA, BOOT_IMG_PAGE_SIZE, sizeof (KernHead), KernHead);
      if (EFI_ERROR (Status) || (CompareMem (KernHead + 56, "ARMd", 4) != 0)) {
        continue;
      }
      ZeroMem (BootCmdline, sizeof (BootCmdline));
      CopyMem (BootCmdline, HdrBuf + 44, 1536);
      BootCmdline[1536] = '\0';

      /* Jointly verify vendor_boot_<slot> so we never select a half-populated or UEFI slot */
      Status = ReadPartAligned (Bio, &VendorBootA, 0, 4096U, HdrBuf);
      if (EFI_ERROR (Status) || (CompareMem (HdrBuf, "VNDRBOOT", 8) != 0)) {
        continue;
      }
      CandVndrVer  = ReadLe32 (HdrBuf + 8);
      CandVndrPage = ReadLe32 (HdrBuf + 12);
      if ((CandVndrVer < 3U) || (CandVndrPage < 2048U) || (CandVndrPage > 16384U)) {
        continue;
      }

      KernelSize     = CandKernSz;
      BootRdSize     = CandRdSz;
      BootHdrVer     = CandBootVer;
      VndrVer        = CandVndrVer;
      VndrPage       = CandVndrPage;
      TargetSlotChar = CandSlot;
      FoundAndroid   = TRUE;
      break;
    }
    if (!FoundAndroid) {
      UINTN       DiagSfs = 0;
      UINTN       DiagBio = 0;
      EFI_HANDLE  *DiagH  = NULL;
      if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &DiagSfs, &DiagH)) && (DiagH != NULL)) {
        FreePool (DiagH);
        DiagH = NULL;
      }
      if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &DiagBio, &DiagH)) && (DiagH != NULL)) {
        FreePool (DiagH);
      }
      Print (L"[ERR] No ESP \\EFI\\Android\\boot.img and no valid Android kernel in boot_a/boot_b.\n");
      Print (L"      Diag: SFS=%u BlockIo=%u LastLun2Status=%r\n", (UINT32)DiagSfs, (UINT32)DiagBio, Status);
      Status = EFI_LOAD_ERROR;
      goto Fail;
    }
  }
  SlotSuffixStr[0] = '_';
  SlotSuffixStr[1] = TargetSlotChar;
  SlotSuffixStr[2] = '\0';
  (VOID)PatchSlotSuffixTo (BootCmdline, AsciiStrLen (BootCmdline), TargetSlotChar);
  if (EspBootFile != NULL) {
    Print (L"[1/5] ESP Android boot OK (slot _%c, bhdr=v%u, live_bc=%u): %s\n",
           (CHAR16)TargetSlotChar, BootHdrVer, GotLiveBc ? 1U : 0U, EspBootPath);
  } else {
    Print (L"[1/5] LUN 2 GPT fallback OK (slot _%c, bhdr=v%u, live_bc=%u): boot=%lu init_boot=%lu(%u) vendor_boot=%lu\n",
           (CHAR16)TargetSlotChar, BootHdrVer, GotLiveBc ? 1U : 0U,
           BootA.FirstLba, InitBootA.FirstLba, InitBootA.Found ? 1 : 0, VendorBootA.FirstLba);
  }
  TextOffset = ReadLe64 (KernHead + 8);
  ImageSize  = ReadLe64 (KernHead + 16);
  if (ImageSize < (UINT64)KernelSize) {
    ImageSize = (UINT64)KernelSize;
  }
  ImageSize = ALIGN_UP_U64 (ImageSize, 4096ULL);
  if ((TextOffset > (16ULL * 1024ULL * 1024ULL)) || (ImageSize > (128ULL * 1024ULL * 1024ULL))) {
    Print (L"[ERR] Invalid ARM64 Image header text_off=0x%lx img_sz=0x%lx\n", TextOffset, ImageSize);
    Status = EFI_LOAD_ERROR;
    goto Fail;
  }

  /* Place Linux kernel at exact stock ABL physical address (0x00200000 + TextOffset, < 0x08000000)
   * so XHEE EL2 Stage-1 kernel protection (kmem_protect / kmod_protect) can translate kernel PAs! */
  if ((O1_ABL_KERNEL_BASE + TextOffset + ImageSize) <= O1_ABL_KERNEL_LIMIT) {
    KernelEntry = O1_ABL_KERNEL_BASE + TextOffset;
  } else {
    KernelAllocPages = EFI_SIZE_TO_PAGES ((UINTN)(TextOffset + ImageSize + (2ULL * 1024ULL * 1024ULL)));
    Status = AllocPreferLow4G (KernelAllocPages, &KernelAllocBase);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Failed to allocate %u pages for Linux kernel (%r)\n", (UINT32)KernelAllocPages, Status);
      goto Fail;
    }
    KernelEntry = ALIGN_UP_U64 (KernelAllocBase, 2ULL * 1024ULL * 1024ULL) + TextOffset;
  }
  ZeroMem ((VOID *)(UINTN)KernelEntry, (UINTN)ImageSize);

  if (EspBootFile != NULL) {
    Print (L"[2/5] Loading ESP %s kernel (%u KiB) -> 0x%lx...\n",
           EspBootPath, KernelSize / 1024U, KernelEntry);
    Status = ReadFileAt (
               EspBootFile,
               BOOT_IMG_PAGE_SIZE,
               KernelSize,
               (VOID *)(UINTN)KernelEntry
               );
  } else {
    Print (L"[2/5] Loading boot_%c kernel (%u KiB) -> 0x%lx...\n",
           (CHAR16)TargetSlotChar, KernelSize / 1024U, KernelEntry);
    Status = ReadPartAligned (
               Bio,
               &BootA,
               BOOT_IMG_PAGE_SIZE,
               ALIGN_UP_U32 (KernelSize, 4096U),
               (VOID *)(UINTN)KernelEntry
               );
  }
  if (EFI_ERROR (Status)) {
    Print (L"[ERR] Read boot_%c kernel failed (%r)\n", (CHAR16)TargetSlotChar, Status);
    goto Fail;
  }
  if (ImageSize > (UINT64)KernelSize) {
    ZeroMem ((UINT8 *)(UINTN)KernelEntry + KernelSize, (UINTN)(ImageSize - (UINT64)KernelSize));
  }

  /* [3/5] Parse vendor_boot_<slot> & init_boot_<slot> */
  Status = ReadPartAligned (Bio, &VendorBootA, 0, 4096U, HdrBuf);
  if (EFI_ERROR (Status) || (CompareMem (HdrBuf, "VNDRBOOT", 8) != 0)) {
    Print (L"[ERR] vendor_boot_%c missing VNDRBOOT magic (%r)\n", (CHAR16)TargetSlotChar, Status);
    Status = EFI_LOAD_ERROR;
    goto Fail;
  }
  VndrVer   = ReadLe32 (HdrBuf + 8);
  VndrPage  = ReadLe32 (HdrBuf + 12);
  VndrRdSz  = ReadLe32 (HdrBuf + 24);
  VndrHdrSz = ReadLe32 (HdrBuf + 2096);
  VndrDtbSz = ReadLe32 (HdrBuf + 2100);
  if ((VndrVer < 3U) || (VndrPage < 2048U) || (VndrPage > 16384U)) {
    Print (L"[ERR] Unsupported vendor_boot_%c v%u page=%u\n", (CHAR16)TargetSlotChar, VndrVer, VndrPage);
    Status = EFI_UNSUPPORTED;
    goto Fail;
  }
  if (VndrVer >= 4U) {
    VndrVrtSz    = ReadLe32 (HdrBuf + 2112);
    VndrVrtNum   = ReadLe32 (HdrBuf + 2116);
    VndrVrtEntSz = ReadLe32 (HdrBuf + 2120);
    VndrBcSz     = ReadLe32 (HdrBuf + 2124);
  }
  VndrRdOff  = ALIGN_UP_U64 (VndrHdrSz, VndrPage);
  VndrVrtOff = VndrRdOff + ALIGN_UP_U64 (VndrRdSz, VndrPage) + ALIGN_UP_U64 (VndrDtbSz, VndrPage);
  VndrBcOff  = VndrVrtOff + ALIGN_UP_U64 (VndrVrtSz, VndrPage);
  ZeroMem (VndrCmdline, sizeof (VndrCmdline));
  CopyMem (VndrCmdline, HdrBuf + 28, 2048);
  VndrCmdline[2048] = '\0';
  (VOID)PatchSlotSuffixTo (VndrCmdline, AsciiStrLen (VndrCmdline), TargetSlotChar);

  if ((VndrVrtNum > 0U) && (VndrVrtSz > 0U) && (VndrVrtEntSz >= 12U) && (VndrVrtSz <= (256U * 1024U))) {
    VrtBuf = AllocatePool (VndrVrtSz);
    if (VrtBuf == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      goto Fail;
    }
    Status = ReadPartAligned (Bio, &VendorBootA, VndrVrtOff, VndrVrtSz, VrtBuf);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Read vendor_ramdisk_table failed (%r)\n", Status);
      goto Fail;
    }
  }

  if (RecoveryMode && RecoveryA.Found) {
    Status = ReadPartAligned (Bio, &RecoveryA, 0, 4096U, HdrBuf);
    if (!EFI_ERROR (Status) && (CompareMem (HdrBuf, "ANDROID!", 8) == 0)) {
      UINT32  RecKernSz = ReadLe32 (HdrBuf + 8);
      RecRdSize = ReadLe32 (HdrBuf + 12);
      RecRdOff  = BOOT_IMG_PAGE_SIZE + ALIGN_UP_U64 (RecKernSz, BOOT_IMG_PAGE_SIZE);
      CopyMem (RecCmdline, HdrBuf + 44, 1536);
      RecCmdline[1536] = '\0';
      (VOID)PatchSlotSuffixTo (RecCmdline, AsciiStrLen (RecCmdline), TargetSlotChar);
    }
  }

  if (InitBootA.Found && !(RecoveryMode && (RecRdSize > 0U))) {
    Status = ReadPartAligned (Bio, &InitBootA, 0, 4096U, HdrBuf);
    if (!EFI_ERROR (Status) && (CompareMem (HdrBuf, "ANDROID!", 8) == 0)) {
      UINT32  IbKernSz = ReadLe32 (HdrBuf + 8);
      InitRdSize = ReadLe32 (HdrBuf + 12);
      InitRdOff  = BOOT_IMG_PAGE_SIZE + ALIGN_UP_U64 (IbKernSz, BOOT_IMG_PAGE_SIZE);
    }
  }

  /* Reuse live ABL bootconfig extracted before slot detection, or fallback to vendor_boot_<slot> */
  if (!GotLiveBc) {
    BcTextCap = (UINTN)VndrBcSz + 4096U;
    BcText    = AllocateZeroPool (BcTextCap);
    if (BcText == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      goto Fail;
    }
    if ((VndrBcSz > 0U) && (VndrBcSz <= 65536U)) {
      Status = ReadPartAligned (Bio, &VendorBootA, VndrBcOff, VndrBcSz, BcText);
      if (EFI_ERROR (Status)) {
        Print (L"[ERR] Read vendor_boot_%c bootconfig failed (%r)\n", (CHAR16)TargetSlotChar, Status);
        goto Fail;
      }
      BcTextLen = VndrBcSz;
      while ((BcTextLen > 0) && (BcText[BcTextLen - 1] == '\0')) {
        BcTextLen--;
      }
    }
  }

  SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.slot_suffix", SlotSuffixStr);
  if (!GotLiveBc) {
    INT32        LiveChosenOff;
    INT32        LiveBaLen = 0;
    CONST CHAR8  *LiveBa   = NULL;
    CHAR8        TmpVal[96];

    if (!RecoveryMode) {
      SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.force_normal_boot", "1");
    }
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.dynamic_partitions", "true");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.boot_devices", "soc/e1a40000.dwc_ufs");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.verifiedbootstate", "orange");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.vbmeta.device_state", "unlocked");
    /* Android 17 / HyperOS 4.0.6+ required AVB & boot keys */
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.vbmeta.avb_version", "1.3");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.vbmeta.device", "PARTUUID=00000000-0000-0000-0000-000000000000");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.android_full_boot", "true");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.secureboot", "1");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.antirollback", "1");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hidden_size_of_userdata", "0");
    SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.kdump_size", "0");

    /* Mirror hwid.* tokens from live ABL FDT /chosen/bootargs into androidboot.hw* */
    LiveChosenOff = FdtSubnodeOffset (LiveFdt, 0, "chosen");
    if (LiveChosenOff >= 0) {
      LiveBa = FdtGetProp (LiveFdt, LiveChosenOff, "bootargs", &LiveBaLen);
    }
    if ((LiveBa != NULL) && (LiveBaLen > 0)) {
      if (ExtractBootargsKeyValue (LiveBa, (UINTN)LiveBaLen, "hwid.hwid_value=", TmpVal, sizeof (TmpVal))) {
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hwid_value", TmpVal);
      }
      if (ExtractBootargsKeyValue (LiveBa, (UINTN)LiveBaLen, "hwid.project=", TmpVal, sizeof (TmpVal))) {
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hwproject", TmpVal);
      }
      if (ExtractBootargsKeyValue (LiveBa, (UINTN)LiveBaLen, "hwid.project_name=", TmpVal, sizeof (TmpVal))) {
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hwproductname", TmpVal);
      }
      if (ExtractBootargsKeyValue (LiveBa, (UINTN)LiveBaLen, "hwid.hwlevel=", TmpVal, sizeof (TmpVal))) {
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hwlevel", TmpVal);
      }
      if (ExtractBootargsKeyValue (LiveBa, (UINTN)LiveBaLen, "hwid.hwc=", TmpVal, sizeof (TmpVal))) {
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hwc", TmpVal);
      }
      if (ExtractBootargsKeyValue (LiveBa, (UINTN)LiveBaLen, "hwid.hwversion=", TmpVal, sizeof (TmpVal))) {
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.hwversion", TmpVal);
      }
    }
  }
  if (RecoveryMode) {
    /* Android GKI first_stage_init enters Recovery when force_normal_boot != 1 */
    RemoveBootconfigKey (BcText, &BcTextLen, "androidboot.force_normal_boot");
  }

  /* Patch vbmeta.digest / vbmeta.size / veritymode from Slot _a (prevent Slot _b vbmeta leak!) */
  {
    O1_VBMETA_FPS  VbFps;
    CHAR8          CurBootFp[128];
    CHAR8          VndrFp[128];
    CHAR8          InitFp[128];
    BOOLEAN        VerMismatch = FALSE;

    ZeroMem (&VbFps, sizeof (VbFps));
    ZeroMem (CurBootFp, sizeof (CurBootFp));
    ZeroMem (VndrFp, sizeof (VndrFp));
    ZeroMem (InitFp, sizeof (InitFp));

    if (VbmetaA.Found) {
      O1_SHA256_CTX  VbSha;
      UINT64         VbTotalSz = 0;
      UINT32         VbFlags   = 0;

      O1Sha256Init (&VbSha);
      if (HashOneAvbPartition (Bio, &VbmetaA, &VbSha, &VbTotalSz, &VbFlags, &VbFps)) {
        STATIC CONST CHAR8  Hex[] = "0123456789abcdef";
        UINT8               Digest[32];
        CHAR8               DigestStr[65];
        CHAR8               SizeStr[24];
        CONST CHAR8         *VerityMode;
        UINT32              Di;

        if (VbmetaSysA.Found) {
          (VOID)HashOneAvbPartition (Bio, &VbmetaSysA, &VbSha, &VbTotalSz, NULL, NULL);
        }
        if (VbmetaVndA.Found) {
          (VOID)HashOneAvbPartition (Bio, &VbmetaVndA, &VbSha, &VbTotalSz, NULL, NULL);
        }
        O1Sha256Final (&VbSha, Digest);
        for (Di = 0; Di < 32U; Di++) {
          DigestStr[Di * 2U + 0U] = Hex[(Digest[Di] >> 4) & 0xFU];
          DigestStr[Di * 2U + 1U] = Hex[Digest[Di] & 0xFU];
        }
        DigestStr[64] = '\0';
        AsciiSPrint (SizeStr, sizeof (SizeStr), "%lu", VbTotalSz);
        VerityMode = ((VbFlags & 3U) != 0U) ? "disabled" : "enforcing";

        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.vbmeta.hash_alg", "sha256");
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.vbmeta.size", SizeStr);
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.vbmeta.digest", DigestStr);
        SetOrReplaceBootconfigKey (BcText, &BcTextLen, BcTextCap, "androidboot.veritymode", VerityMode);

        Print (L"      vbmeta_%c: size=%lu flags=0x%x verity=%a digest=%c%c%c%c%c%c%c%c\n",
               (CHAR16)TargetSlotChar, VbTotalSz, VbFlags, VerityMode,
               DigestStr[0], DigestStr[1], DigestStr[2], DigestStr[3],
               DigestStr[4], DigestStr[5], DigestStr[6], DigestStr[7]);
      }
    }

    /* Cross-check ESP/LUN2 boot.img AVB build fingerprint against slot vendor_boot/init_boot/vbmeta */
    (VOID)ExtractAvbFooterProp (Bio, &BootA, EspBootFile, "com.android.build.boot.fingerprint", CurBootFp, sizeof (CurBootFp));
    (VOID)ExtractAvbFooterProp (Bio, &VendorBootA, NULL, "com.android.build.vendor_boot.fingerprint", VndrFp, sizeof (VndrFp));
    if (InitBootA.Found) {
      (VOID)ExtractAvbFooterProp (Bio, &InitBootA, NULL, "com.android.build.init_boot.fingerprint", InitFp, sizeof (InitFp));
    }
    if ((CurBootFp[0] != '\0') && (VndrFp[0] != '\0') && (AsciiStrCmp (CurBootFp, VndrFp) != 0)) {
      VerMismatch = TRUE;
      Print (L"      [WARN] boot != vendor_boot_%c\n             boot       : %a\n             vendor_boot: %a\n",
             (CHAR16)TargetSlotChar, CurBootFp, VndrFp);
    }
    if ((CurBootFp[0] != '\0') && (VbFps.BootFp[0] != '\0') && (AsciiStrCmp (CurBootFp, VbFps.BootFp) != 0)) {
      VerMismatch = TRUE;
      Print (L"      [WARN] boot != vbmeta_%c(boot)\n             boot  : %a\n             vbmeta: %a\n",
             (CHAR16)TargetSlotChar, CurBootFp, VbFps.BootFp);
    }
    if ((VndrFp[0] != '\0') && (VbFps.VndrFp[0] != '\0') && (AsciiStrCmp (VndrFp, VbFps.VndrFp) != 0)) {
      VerMismatch = TRUE;
      Print (L"      [WARN] vendor_boot_%c != vbmeta_%c(vendor_boot)\n",
             (CHAR16)TargetSlotChar, (CHAR16)TargetSlotChar);
    }
    if ((InitFp[0] != '\0') && (VbFps.InitFp[0] != '\0') && (AsciiStrCmp (InitFp, VbFps.InitFp) != 0)) {
      VerMismatch = TRUE;
      Print (L"      [WARN] init_boot_%c != vbmeta_%c(init_boot)\n",
             (CHAR16)TargetSlotChar, (CHAR16)TargetSlotChar);
    }
    if (VerMismatch) {
      EFI_INPUT_KEY  Key;
      UINTN          Tick;
      Print (L"\n[WARN] === ANDROID BOOT VERSION MISMATCH (slot _%c) ===\n", (CHAR16)TargetSlotChar);
      Print (L"       ESP boot.img does not match slot _%c images; Android may fail to boot.\n", (CHAR16)TargetSlotChar);
      Print (L"       Fix: boot Android on slot _%c and sync \\EFI\\Android\\boot.img via KSU module.\n", (CHAR16)TargetSlotChar);
      Print (L"       [VOL-/ESC]=Back to Menu   [POWER/ENTER]=Boot anyway (auto in 5s)...\n");
      if (gST->ConIn != NULL) {
        while (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
        }
      }
      for (Tick = 0; Tick < 100U; Tick++) {
        FeedWatchdog ();
        if ((gST->ConIn != NULL) && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
          if ((Key.ScanCode == SCAN_ESC) || (Key.ScanCode == SCAN_DOWN)) {
            Status = EFI_ABORTED;
            goto Fail;
          }
          break;
        }
        gBS->Stall (50000);
      }
    } else if (CurBootFp[0] != '\0') {
      Print (L"      ver OK: %a\n", CurBootFp);
    } else if (EspBootFile != NULL) {
      Print (L"      [INFO] ESP boot.img has no AVB footer (patched/custom boot)\n");
    }
  }

  BcAlignedSz = ALIGN_UP_U32 ((UINT32)(BcTextLen + 1U), 4U);
  ZeroMem (BcText + BcTextLen, BcAlignedSz - BcTextLen);
  BcCsum      = 0;
  {
    UINT32  Idx;
    for (Idx = 0; Idx < BcAlignedSz; Idx++) {
      BcCsum += (UINT32)(UINT8)BcText[Idx];
    }
  }

  /* Assemble combined initrd:
   *   Normal   : vendor_ramdisk (non-recovery) + init_boot_<slot> + boot_rd + bootconfig
   *   Recovery : vendor_ramdisk (all/recovery) + recovery_<slot> (or init_boot) + boot_rd + bootconfig (no force_normal_boot)
   */
  TotalRdCap = (UINTN)VndrRdSz + (UINTN)InitRdSize + (UINTN)RecRdSize + (UINTN)BootRdSize + (UINTN)BcAlignedSz + 4096U;
  if ((UINT64)TotalRdCap <= (O1_ABL_INITRD_LIMIT - O1_ABL_INITRD_BASE)) {
    InitrdBase = O1_ABL_INITRD_BASE;
    ZeroMem ((VOID *)(UINTN)InitrdBase, TotalRdCap);
  } else {
    InitrdPages = EFI_SIZE_TO_PAGES (TotalRdCap);
    Status      = AllocPreferLow4G (InitrdPages, &InitrdBase);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Failed to allocate %u pages for initrd (%r)\n", (UINT32)InitrdPages, Status);
      goto Fail;
    }
    ZeroMem ((VOID *)(UINTN)InitrdBase, InitrdPages * EFI_PAGE_SIZE);
  }

  if (RecoveryMode) {
    Print (L"[3/5] Loading vendor_boot_%c (%u KiB, vrt=%u) + recovery_%c (%u KiB) [RECOVERY]...\n",
           (CHAR16)TargetSlotChar, VndrRdSz / 1024U, VndrVrtNum, (CHAR16)TargetSlotChar, RecRdSize / 1024U);
  } else {
    Print (L"[3/5] Loading vendor_boot_%c (%u KiB, vrt=%u) + init_boot_%c (%u KiB)...\n",
           (CHAR16)TargetSlotChar, VndrRdSz / 1024U, VndrVrtNum, (CHAR16)TargetSlotChar, InitRdSize / 1024U);
  }

  if (VrtBuf != NULL) {
    UINT32  Idx;
    for (Idx = 0; Idx < VndrVrtNum && ((Idx + 1U) * VndrVrtEntSz) <= VndrVrtSz; Idx++) {
      CONST UINT8  *Ent   = VrtBuf + (UINTN)Idx * VndrVrtEntSz;
      UINT32       SegSz  = ReadLe32 (Ent + 0);
      UINT32       SegOff = ReadLe32 (Ent + 4);
      UINT32       SegTyp = ReadLe32 (Ent + 8);

      if (SegSz == 0) {
        continue;
      }
      if (!RecoveryMode && (SegTyp == VENDOR_RAMDISK_TYPE_RECOVERY)) {
        continue;
      }
      if ((UINT64)SegOff + (UINT64)SegSz > (UINT64)VndrRdSz) {
        continue;
      }
      Status = ReadPartAligned (Bio, &VendorBootA, VndrRdOff + SegOff, SegSz, (UINT8 *)(UINTN)InitrdBase + RdPos);
      if (EFI_ERROR (Status)) {
        Print (L"[ERR] Read vendor ramdisk seg#%u failed (%r)\n", Idx, Status);
        goto Fail;
      }
      /*
       * Concatenate compressed LZ4-legacy ramdisk streams back-to-back with ZERO
       * padding bytes (matching stock ABL linux,initrd-end = 0x0aa25eae). Inserting
       * 4-byte NUL padding between LZ4-legacy archives corrupts Linux unlz4() magic
       * detection ("rootfs image is not initramfs (Decoding failed)").
       */
      RdPos += SegSz;
    }
  } else if (VndrRdSz > 0U) {
    Status = ReadPartAligned (Bio, &VendorBootA, VndrRdOff, VndrRdSz, (UINT8 *)(UINTN)InitrdBase + RdPos);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Read vendor_boot_%c ramdisk failed (%r)\n", (CHAR16)TargetSlotChar, Status);
      goto Fail;
    }
    RdPos += VndrRdSz;
  }

  if (RecoveryMode && (RecRdSize > 0U)) {
    Status = ReadPartAligned (Bio, &RecoveryA, RecRdOff, RecRdSize, (UINT8 *)(UINTN)InitrdBase + RdPos);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Read recovery_%c ramdisk failed (%r)\n", (CHAR16)TargetSlotChar, Status);
      goto Fail;
    }
    RdPos += RecRdSize;
  }

  if (InitRdSize > 0U) {
    Status = ReadPartAligned (Bio, &InitBootA, InitRdOff, InitRdSize, (UINT8 *)(UINTN)InitrdBase + RdPos);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Read init_boot_%c ramdisk failed (%r)\n", (CHAR16)TargetSlotChar, Status);
      goto Fail;
    }
    RdPos += InitRdSize;
  }

  if (BootRdSize > 0U) {
    UINT64  BootRdOff = BOOT_IMG_PAGE_SIZE + ALIGN_UP_U64 (KernelSize, BOOT_IMG_PAGE_SIZE);
    if (EspBootFile != NULL) {
      Status = ReadFileAt (EspBootFile, BootRdOff, BootRdSize, (UINT8 *)(UINTN)InitrdBase + RdPos);
    } else {
      Status = ReadPartAligned (Bio, &BootA, BootRdOff, BootRdSize, (UINT8 *)(UINTN)InitrdBase + RdPos);
    }
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Read boot_%c ramdisk failed (%r)\n", (CHAR16)TargetSlotChar, Status);
      goto Fail;
    }
    RdPos += BootRdSize;
  }
  if (EspBootFile != NULL) {
    EspBootFile->Close (EspBootFile);
    EspBootFile = NULL;
  }

  /* Append patched bootconfig + 20-byte trailer */
  CopyMem ((UINT8 *)(UINTN)InitrdBase + RdPos, BcText, BcAlignedSz);
  RdPos += BcAlignedSz;
  WriteLe32 ((UINT8 *)(UINTN)InitrdBase + RdPos + 0, BcAlignedSz);
  WriteLe32 ((UINT8 *)(UINTN)InitrdBase + RdPos + 4, BcCsum);
  CopyMem ((UINT8 *)(UINTN)InitrdBase + RdPos + 8, "#BOOTCONFIG\n", BOOTCONFIG_MAGIC_LEN);
  RdPos += BOOTCONFIG_TRAILER_LEN;

  /* [4/5] Copy & patch FDT (/chosen initrd-start/end + bootargs slot_suffix=_a)
   * Place at exact stock ABL address 0x08200000 (2 MiB aligned, never overlaps O1FdtDxe heap copy). */
  NewFdtCap = (UINTN)FdtTotalSize (LiveFdt) + (64U * 1024U);
  if (((UINT64)NewFdtCap <= (O1_ABL_FDT_LIMIT - O1_ABL_FDT_BASE)) &&
      (((UINT64)(UINTN)LiveFdt < 0x008000000ULL) || ((UINT64)(UINTN)LiveFdt >= O1_ABL_FDT_LIMIT)))
  {
    NewFdtBase = O1_ABL_FDT_BASE;
  } else {
    FdtAllocPages = EFI_SIZE_TO_PAGES (NewFdtCap + (2U * 1024U * 1024U));
    Status        = AllocPreferLow4G (FdtAllocPages, &FdtAllocBase);
    if (EFI_ERROR (Status)) {
      Print (L"[ERR] Failed to allocate FDT pages (%r)\n", Status);
      goto Fail;
    }
    NewFdtBase = ALIGN_UP_U64 (FdtAllocBase, 2ULL * 1024ULL * 1024ULL);
  }
  if (FdtOpenInto (LiveFdt, (VOID *)(UINTN)NewFdtBase, (INT32)NewFdtCap) != 0) {
    Print (L"[ERR] FdtOpenInto failed\n");
    Status = EFI_LOAD_ERROR;
    goto Fail;
  }

  ChosenOff = FdtSubnodeOffset ((VOID *)(UINTN)NewFdtBase, 0, "chosen");
  if (ChosenOff < 0) {
    Print (L"[ERR] FDT /chosen node missing\n");
    Status = EFI_LOAD_ERROR;
    goto Fail;
  }

  if ((FdtSetPropU64 ((VOID *)(UINTN)NewFdtBase, ChosenOff, "linux,initrd-start", (UINT64)InitrdBase) != 0) ||
      (FdtSetPropU64 ((VOID *)(UINTN)NewFdtBase, ChosenOff, "linux,initrd-end", (UINT64)(InitrdBase + RdPos)) != 0))
  {
    Print (L"[ERR] Failed to update FDT linux,initrd-start/end\n");
    Status = EFI_LOAD_ERROR;
    goto Fail;
  }

  {
    INT32        BaLen = 0;
    CONST CHAR8  *Ba   = FdtGetProp ((VOID *)(UINTN)NewFdtBase, ChosenOff, "bootargs", &BaLen);
    UINTN        VndrCmdLen = AsciiStrLen (VndrCmdline);
    UINTN        BootCmdLen = AsciiStrLen (BootCmdline);
    if ((Ba != NULL) && (BaLen > 0) && (BaLen < 8192)) {
      UINTN  NewBaCap = (UINTN)BaLen + VndrCmdLen + BootCmdLen + 256U;
      CHAR8  *NewBa = AllocateZeroPool (NewBaCap);
      if (NewBa != NULL) {
        UINTN  ActualBaLen;
        CopyMem (NewBa, Ba, (UINTN)BaLen);
        ActualBaLen = AsciiStrLen (NewBa);
        {
          CHAR8  LiveFp[96];
          CHAR8  VndrFp[96];
          if (ExtractBootargsKeyValue (NewBa, ActualBaLen, "dump_display.fingerprint=", LiveFp, sizeof (LiveFp)) &&
              ExtractBootargsKeyValue (VndrCmdline, VndrCmdLen, "dump_display.fingerprint=", VndrFp, sizeof (VndrFp)) &&
              (AsciiStrCmp (LiveFp, VndrFp) != 0))
          {
            Print (L"      [WARN] Slot FDT fingerprint mismatch: live=%a vs vendor_boot_%c=%a\n",
                   LiveFp, (CHAR16)TargetSlotChar, VndrFp);
          }
        }
        (VOID)PatchSlotSuffixTo (NewBa, ActualBaLen, TargetSlotChar);
        /* Merge any tokens present in vendor_boot_a / boot_a / recovery_a cmdline */
        AppendMissingCmdlineTokens (NewBa, NewBaCap, VndrCmdline);
        AppendMissingCmdlineTokens (NewBa, NewBaCap, BootCmdline);
        if (RecoveryMode && (RecCmdline[0] != '\0')) {
          AppendMissingCmdlineTokens (NewBa, NewBaCap, RecCmdline);
        }
        AppendMissingCmdlineTokens (NewBa, NewBaCap, "bootconfig");
        if (RecoveryMode) {
          RemoveCmdlineTokensWithPrefix (NewBa, "androidboot.force_normal_boot=");
        }
        if (DebugWdtMode) {
          /* Debug mode: force immediate 10s RCU stall panic + ignore_loglevel so console-ramoops captures initcall_debug */
          AppendMissingCmdlineTokens (
            NewBa,
            NewBaCap,
            "ignore_loglevel rcupdate.rcu_cpu_stall_timeout=10 rcupdate.rcu_cpu_stall_panic=1 initcall_debug watchdog_thresh=5 softlockup_panic=1 hardlockup_panic=1 hung_task_panic=1"
            );
        }
        (VOID)FdtSetProp ((VOID *)(UINTN)NewFdtBase, ChosenOff, "bootargs", NewBa, (UINT32)(AsciiStrLen (NewBa) + 1U));
        FreePool (NewBa);
      }
    }
  }
  if (DebugWdtMode) {
    /* Disable watchdog DT node instead of blacklisting dw_wdt.ko so first_stage_init insmod succeeds cleanly
     * while HW WDT stays unfed and warm-reboots at ~28s right from bootup[111] with full kernel logs! */
    INT32  WdtOff = FdtPathOffset ((VOID *)(UINTN)NewFdtBase, "/soc/watchdog@EC00C000");
    if (WdtOff >= 0) {
      (VOID)FdtSetPropString ((VOID *)(UINTN)NewFdtBase, WdtOff, "status", "disabled");
      Print (L"      [DBG] Disabled FDT /soc/watchdog@EC00C000 (dw_wdt.ko loads cleanly, HW WDT stays armed)\n");
    }
  }
  (VOID)FdtPack ((VOID *)(UINTN)NewFdtBase);

  Print (L"[4/5] Patched FDT=0x%lx Initrd=0x%lx (%u KiB, live_bc=%u) Kernel=0x%lx\n",
         NewFdtBase, InitrdBase, (UINT32)(RdPos / 1024U), GotLiveBc ? 1 : 0, KernelEntry);
  Print (L"[5/5] Calling ExitBootServices & jumping to Android kernel...\n");
  gBS->Stall (60000);

  if (HdrBuf != NULL) { FreePool (HdrBuf); HdrBuf = NULL; }
  if (VrtBuf != NULL) { FreePool (VrtBuf); VrtBuf = NULL; }
  if (BcText != NULL) { FreePool (BcText); BcText = NULL; }

  /* Tell O1AcpiDxe ExitBootServices hook to skip Windows ntoskrnl patching */
  FeedWatchdog ();

  /* Standard UEFI GetMemoryMap + ExitBootServices loop */
  Status = EFI_LOAD_ERROR;
  for (Retry = 0; Retry < 6; Retry++) {
    MapSize = 0;
    Status  = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescSize, &DescVer);
    if (Status != EFI_BUFFER_TOO_SMALL) {
      break;
    }
    MapSize += DescSize * 8U;
    if (MemMap != NULL) {
      FreePool (MemMap);
    }
    MemMap = AllocatePool (MapSize);
    if (MemMap == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      break;
    }
    Status = gBS->GetMemoryMap (&MapSize, MemMap, &MapKey, &DescSize, &DescVer);
    if (EFI_ERROR (Status)) {
      continue;
    }
    *(volatile UINT64 *)(UINTN)O1_SKIP_WIN_EBS_ADDR = O1_SKIP_WIN_EBS_MAGIC;
    WriteBackDataCacheRange ((VOID *)(UINTN)O1_SKIP_WIN_EBS_ADDR, sizeof (UINT64));
    Status = gBS->ExitBootServices (ImageHandle, MapKey);
    if (!EFI_ERROR (Status)) {
      break;
    }
  }

  if (EFI_ERROR (Status)) {
    *(volatile UINT64 *)(UINTN)O1_SKIP_WIN_EBS_ADDR = 0ULL;
    Print (L"[ERR] ExitBootServices failed (%r)\n", Status);
    if (MemMap != NULL) { FreePool (MemMap); }
    goto Fail;
  }

  /* Point of no return: clean+invalidate payload & trampoline ranges to PoC and jump to ARM64 Linux.
   * NOTE: Do NOT call WriteBackInvalidateDataCache() — EDK2 ArmCacheMaintenanceLib implements it as ASSERT(FALSE)! */
  if (DebugWdtMode) {
    /* Arm DesignWare WDT directly (TORR=0xDD -> ~28s, RMOD=0 direct reset, EN=1) so Android
     * boots past bootup[110] into bootup[111], logs deeply into 0xA0040000, and auto-warm-reboots back to UEFI */
    MmioWrite32 ((UINTN)O1_WDT_TORR_ADDR, 0xDDU);
    FeedWatchdog ();
    MmioWrite32 ((UINTN)O1_WDT_CR_ADDR, (MmioRead32 ((UINTN)O1_WDT_CR_ADDR) & ~2U) | 1U);
  }
  FeedWatchdog ();
  ArmDisableInterrupts ();
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)KernelEntry, (UINTN)ImageSize);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)InitrdBase, RdPos);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)NewFdtBase, (UINTN)FdtTotalSize ((VOID *)(UINTN)NewFdtBase));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)&O1JumpToLinux, 1024U);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)KernelEntry, (UINTN)ImageSize);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)&O1JumpToLinux, 1024U);
  O1JumpToLinux ((UINT64)NewFdtBase, (UINT64)KernelEntry);

  /* Unreachable */
  while (TRUE) {
  }

Fail:
  *(volatile UINT64 *)(UINTN)O1_SKIP_WIN_EBS_ADDR = 0ULL;
  if (EspBootFile != NULL) { EspBootFile->Close (EspBootFile); }
  if (HdrBuf != NULL) { FreePool (HdrBuf); }
  if (VrtBuf != NULL) { FreePool (VrtBuf); }
  if (BcText != NULL) { FreePool (BcText); }
  if (KernelAllocPages != 0) { gBS->FreePages (KernelAllocBase, KernelAllocPages); }
  if (InitrdPages != 0) { gBS->FreePages (InitrdBase, InitrdPages); }
  if (FdtAllocPages != 0) { gBS->FreePages (FdtAllocBase, FdtAllocPages); }
  if (Status != EFI_ABORTED) {
    PauseBeforeReturn ();
  }
  return Status;
}
