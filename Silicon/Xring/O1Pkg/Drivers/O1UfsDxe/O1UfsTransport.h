/** @file
  Portable UFS descriptor serialization, completion validation, and ESP-only
  GPT write-window gating.
  Layouts checked against dijun-v-oss include/ufs/{ufshci.h,ufs.h} and
  include/uapi/scsi/scsi_bsg_ufs.h. No MMIO, allocation, DMA mapping or BlockIo.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef O1_UFS_TRANSPORT_H
#define O1_UFS_TRANSPORT_H

#ifdef O1_UFS_UEFI
#include <Base.h>
typedef UINT8  O1_UFS_U8;
typedef UINT16 O1_UFS_U16;
typedef UINT32 O1_UFS_U32;
typedef UINT64 O1_UFS_U64;
typedef UINTN  O1_UFS_SIZE;
typedef UINTN  O1_UFS_UINTPTR;
#else
#include <stddef.h>
#include <stdint.h>
typedef uint8_t  O1_UFS_U8;
typedef uint16_t O1_UFS_U16;
typedef uint32_t O1_UFS_U32;
typedef uint64_t O1_UFS_U64;
typedef size_t   O1_UFS_SIZE;
typedef uintptr_t O1_UFS_UINTPTR;
#endif

#define O1_UFS_UTRD_BYTES       32U
#define O1_UFS_SQE_BYTES        32U
#define O1_UFS_CQE_BYTES        32U
#define O1_UFS_UPIU_BYTES       512U
#define O1_UFS_RESPONSE_OFFSET  512U
#define O1_UFS_PRDT_OFFSET      1024U
#define O1_UFS_PRDT_BYTES       16U
#define O1_UFS_UCD_BYTES        1040U
#define O1_UFS_MAX_DATA_BYTES   262144U
#define O1_UFS_SENSE_BYTES      18U
#define O1_UFS_U64_MAX          ((O1_UFS_U64)~(O1_UFS_U64)0)
#define O1_UFS_UCDBA_MASK       (O1_UFS_U64_MAX ^ (O1_UFS_U64)127)

typedef enum {
  O1_UFS_VALID = 0,
  O1_UFS_INVALID_ARGUMENT,
  O1_UFS_BUFFER_TOO_SMALL,
  O1_UFS_UNSUPPORTED_COMMAND,
  O1_UFS_INVALID_CDB,
  O1_UFS_INVALID_GEOMETRY,
  O1_UFS_READ_RANGE,
  O1_UFS_TRANSFER_LENGTH,
  O1_UFS_PHYSICAL_ADDRESS,
  O1_UFS_COMPLETION_IDENTITY,
  O1_UFS_COMPLETION_LAYOUT,
  O1_UFS_OCS_ERROR,
  O1_UFS_TRUNCATED_RESPONSE,
  O1_UFS_INVALID_RESPONSE,
  O1_UFS_RESPONSE_ERROR,
  O1_UFS_SCSI_STATUS,
  O1_UFS_RESIDUAL_ERROR,
  O1_UFS_CAPACITY_OVERFLOW,
  O1_UFS_WRITE_PROTECTED
} O1_UFS_VALIDATION;

typedef enum {
  O1_UFS_OUTCOME_NONE = 0,
  O1_UFS_OUTCOME_COMPLETED,
  O1_UFS_OUTCOME_TRANSPORT_ERROR,
  O1_UFS_OUTCOME_PROTOCOL_ERROR,
  O1_UFS_OUTCOME_SCSI_ERROR
} O1_UFS_OUTCOME;

typedef struct {
  O1_UFS_U8 Transaction;
  O1_UFS_U8 Lun;
  O1_UFS_U8 TaskTag;
  O1_UFS_U8 Reserved;
  O1_UFS_U32 ExpectedBytes;
  O1_UFS_U8 Cdb[16];
  O1_UFS_U64 LastLba;
  O1_UFS_U32 BlockSize;
  O1_UFS_U32 WriteAllowed;
  O1_UFS_U64 WriteStartLba;
  O1_UFS_U64 WriteEndLba;
} O1_UFS_REQUEST;

typedef struct {
  O1_UFS_VALIDATION Validation;
  O1_UFS_OUTCOME Outcome;
  O1_UFS_U32 TransportCompleted;
  O1_UFS_U32 ResidualBytes;
  O1_UFS_U16 SenseLength;
  O1_UFS_U8 Ocs;
  O1_UFS_U8 Response;
  O1_UFS_U8 ScsiStatus;
  O1_UFS_U8 Flags;
  O1_UFS_U8 SenseKey;
  O1_UFS_U8 Asc;
  O1_UFS_U8 Ascq;
  O1_UFS_U8 Sense[O1_UFS_SENSE_BYTES];
} O1_UFS_COMPLETION;

typedef struct {
  O1_UFS_U64 LastLba;
  O1_UFS_U64 ByteCapacity;
  O1_UFS_U32 BlockSize;
  O1_UFS_U32 ReadOnly;
} O1_UFS_CAPACITY;

static inline void
O1UfsZero (void *Buffer, O1_UFS_SIZE Size)
{
  O1_UFS_U8 *Bytes = (O1_UFS_U8 *)Buffer;
  O1_UFS_SIZE Index;
  for (Index = 0; Index < Size; ++Index) { Bytes[Index] = 0; }
}

static inline O1_UFS_U16
O1UfsLoadLe16 (const O1_UFS_U8 *Bytes)
{
  return (O1_UFS_U16)((O1_UFS_U16)Bytes[0] | ((O1_UFS_U16)Bytes[1] << 8));
}

static inline O1_UFS_U32
O1UfsLoadLe32 (const O1_UFS_U8 *Bytes)
{
  return (O1_UFS_U32)Bytes[0] | ((O1_UFS_U32)Bytes[1] << 8) |
         ((O1_UFS_U32)Bytes[2] << 16) | ((O1_UFS_U32)Bytes[3] << 24);
}

static inline O1_UFS_U64
O1UfsLoadLe64 (const O1_UFS_U8 *Bytes)
{
  return (O1_UFS_U64)O1UfsLoadLe32 (Bytes) |
         ((O1_UFS_U64)O1UfsLoadLe32 (Bytes + 4) << 32);
}

static inline O1_UFS_U16
O1UfsLoadBe16 (const O1_UFS_U8 *Bytes)
{
  return (O1_UFS_U16)(((O1_UFS_U16)Bytes[0] << 8) | (O1_UFS_U16)Bytes[1]);
}

static inline O1_UFS_U32
O1UfsLoadBe32 (const O1_UFS_U8 *Bytes)
{
  return ((O1_UFS_U32)Bytes[0] << 24) | ((O1_UFS_U32)Bytes[1] << 16) |
         ((O1_UFS_U32)Bytes[2] << 8) | (O1_UFS_U32)Bytes[3];
}

static inline O1_UFS_U64
O1UfsLoadBe64 (const O1_UFS_U8 *Bytes)
{
  return ((O1_UFS_U64)O1UfsLoadBe32 (Bytes) << 32) | O1UfsLoadBe32 (Bytes + 4);
}

static inline void
O1UfsStoreLe16 (O1_UFS_U8 *Bytes, O1_UFS_U16 Value)
{
  Bytes[0] = (O1_UFS_U8)Value;
  Bytes[1] = (O1_UFS_U8)(Value >> 8);
}

static inline void
O1UfsStoreLe32 (O1_UFS_U8 *Bytes, O1_UFS_U32 Value)
{
  O1_UFS_SIZE Index;
  for (Index = 0; Index < 4; ++Index) { Bytes[Index] = (O1_UFS_U8)(Value >> (Index * 8)); }
}

static inline void
O1UfsStoreLe64 (O1_UFS_U8 *Bytes, O1_UFS_U64 Value)
{
  O1UfsStoreLe32 (Bytes, (O1_UFS_U32)Value);
  O1UfsStoreLe32 (Bytes + 4, (O1_UFS_U32)(Value >> 32));
}

static inline void
O1UfsStoreBe16 (O1_UFS_U8 *Bytes, O1_UFS_U16 Value)
{
  Bytes[0] = (O1_UFS_U8)(Value >> 8);
  Bytes[1] = (O1_UFS_U8)Value;
}

static inline void
O1UfsStoreBe32 (O1_UFS_U8 *Bytes, O1_UFS_U32 Value)
{
  O1_UFS_SIZE Index;
  for (Index = 0; Index < 4; ++Index) { Bytes[Index] = (O1_UFS_U8)(Value >> ((3 - Index) * 8)); }
}

static inline void
O1UfsStoreBe64 (O1_UFS_U8 *Bytes, O1_UFS_U64 Value)
{
  O1UfsStoreBe32 (Bytes, (O1_UFS_U32)(Value >> 32));
  O1UfsStoreBe32 (Bytes + 4, (O1_UFS_U32)Value);
}

static inline int
O1UfsAllZero (const O1_UFS_U8 *Bytes, O1_UFS_SIZE Size)
{
  O1_UFS_SIZE Index;
  for (Index = 0; Index < Size; ++Index) { if (Bytes[Index] != 0) { return 0; } }
  return 1;
}

static inline O1_UFS_VALIDATION
O1UfsValidateGeometry (O1_UFS_U64 LastLba, O1_UFS_U32 BlockSize)
{
  if (BlockSize != 512 && BlockSize != 4096) { return O1_UFS_INVALID_GEOMETRY; }
  if (LastLba == O1_UFS_U64_MAX || LastLba + 1 > O1_UFS_U64_MAX / BlockSize) {
    return O1_UFS_CAPACITY_OVERFLOW;
  }
  return O1_UFS_VALID;
}

static inline int
O1UfsIsWriteRequest (const O1_UFS_REQUEST *Request)
{
  return Request != NULL && Request->Transaction == 1 &&
         (Request->Cdb[0] == 0x2A || Request->Cdb[0] == 0x8A);
}

static inline O1_UFS_U32
O1UfsExpectedUtrdDw0 (const O1_UFS_REQUEST *Request, O1_UFS_U32 Bytes)
{
  if (Bytes == 0) {
    return 0x10000000U; /* Command Type = UFS Storage, DD = No Data */
  }
  if (O1UfsIsWriteRequest (Request)) {
    return 0x12000000U; /* Command Type = UFS Storage, DD = Host to Device (Write) */
  }
  return 0x14000000U;   /* Command Type = UFS Storage, DD = Device to Host (Read) */
}

/* No arbitrary CDB escapes: only canonical TUR, SYNCHRONIZE CACHE(10),
   READ(10/16), CAPACITY(16), and strictly ESP-window-gated WRITE(10/16). */
static inline O1_UFS_VALIDATION
O1UfsValidateRequest (const O1_UFS_REQUEST *Request, O1_UFS_U32 *ExpectedBytes)
{
  O1_UFS_U64 Lba;
  O1_UFS_U64 Bytes;
  O1_UFS_U32 Blocks;
  O1_UFS_VALIDATION Validation;
  const O1_UFS_U8 *Cdb;
  int IsWrite = 0;

  if (Request == NULL || ExpectedBytes == NULL || Request->Reserved != 0) {
    return O1_UFS_INVALID_ARGUMENT;
  }
  Cdb = Request->Cdb;
  if (Request->Transaction == 0) {
    if (Request->Lun != 0 || !O1UfsAllZero (Cdb, 16) || Request->ExpectedBytes != 0) {
      return O1_UFS_INVALID_CDB;
    }
    *ExpectedBytes = 0;
    return O1_UFS_VALID;
  }
  if (Request->Transaction != 1) { return O1_UFS_UNSUPPORTED_COMMAND; }
  if (Request->Lun > 0x7F) { return O1_UFS_INVALID_ARGUMENT; }
  switch (Cdb[0]) {
    case 0x00:
      if (!O1UfsAllZero (Cdb + 1, 15)) { return O1_UFS_INVALID_CDB; }
      Bytes = 0;
      break;
    case 0x35: /* SYNCHRONIZE CACHE(10): whole-LUN flush (LBA=0, Blocks=0) */
      if (!O1UfsAllZero (Cdb + 1, 15)) { return O1_UFS_INVALID_CDB; }
      Bytes = 0;
      break;
    case 0x9E:
      if (Cdb[1] != 0x10 || !O1UfsAllZero (Cdb + 2, 8) ||
          O1UfsLoadBe32 (Cdb + 10) != 32 || Cdb[14] != 0 || Cdb[15] != 0) {
        return O1_UFS_INVALID_CDB;
      }
      Bytes = 32;
      break;
    case 0x2A:
    case 0x8A:
      IsWrite = 1;
      /* fall through */
    case 0x28:
    case 0x88:
      if (Cdb[1] != 0) { return O1_UFS_INVALID_CDB; }
      if (Cdb[0] == 0x28 || Cdb[0] == 0x2A) {
        if (Cdb[6] != 0 || !O1UfsAllZero (Cdb + 9, 7)) { return O1_UFS_INVALID_CDB; }
        Lba = O1UfsLoadBe32 (Cdb + 2);
        Blocks = O1UfsLoadBe16 (Cdb + 7);
      } else {
        if (Cdb[14] != 0 || Cdb[15] != 0) { return O1_UFS_INVALID_CDB; }
        Lba = O1UfsLoadBe64 (Cdb + 2);
        Blocks = O1UfsLoadBe32 (Cdb + 10);
      }
      Validation = O1UfsValidateGeometry (Request->LastLba, Request->BlockSize);
      if (Validation != O1_UFS_VALID) { return Validation; }
      if (Blocks == 0 || Lba > Request->LastLba ||
          (O1_UFS_U64)(Blocks - 1) > Request->LastLba - Lba ||
          ((Cdb[0] == 0x28 || Cdb[0] == 0x2A) && (O1_UFS_U64)(Blocks - 1) > 0xFFFFFFFFULL - Lba)) {
        return O1_UFS_READ_RANGE;
      }
      if (IsWrite) {
        /* Second-layer transport guardrail: physically reject any write outside
           the verified LUN2 ESP LBA window [WriteStartLba, WriteEndLba].
           Always protects LBA 0..5 (MBR + Primary GPT) and tail backup GPT. */
        if (Request->WriteAllowed != 1U ||
            Request->LastLba < 16ULL ||
            Request->WriteStartLba < 6ULL ||
            Request->WriteEndLba < Request->WriteStartLba ||
            Request->WriteEndLba > Request->LastLba - 4ULL ||
            Lba < Request->WriteStartLba ||
            Lba > Request->WriteEndLba ||
            (O1_UFS_U64)(Blocks - 1) > Request->WriteEndLba - Lba) {
          return O1_UFS_WRITE_PROTECTED;
        }
      }
      Bytes = (O1_UFS_U64)Blocks * Request->BlockSize;
      if (Bytes > O1_UFS_MAX_DATA_BYTES) { return O1_UFS_TRANSFER_LENGTH; }
      break;
    default:
      return O1_UFS_UNSUPPORTED_COMMAND;
  }
  if (Request->ExpectedBytes != (O1_UFS_U32)Bytes) { return O1_UFS_TRANSFER_LENGTH; }
  *ExpectedBytes = (O1_UFS_U32)Bytes;
  return O1_UFS_VALID;
}

/* Transaction 0 = NOP (no CDB, Lun 0); 1 = whitelisted SCSI. Failure leaves
   Request unchanged. CDB length is 6/16 for TUR, 10/16 for READ10/WRITE10/SYNC10, else 16.
   LastLba/BlockSize must describe verified media for READ/WRITE. */
static inline O1_UFS_VALIDATION
O1UfsPrepareRequest (
  O1_UFS_U8 Transaction, O1_UFS_U8 Lun, O1_UFS_U8 TaskTag,
  const O1_UFS_U8 *Cdb, O1_UFS_SIZE CdbSize,
  O1_UFS_U64 LastLba, O1_UFS_U32 BlockSize, O1_UFS_REQUEST *Request
  )
{
  O1_UFS_REQUEST Prepared;
  O1_UFS_U32 Expected;
  O1_UFS_U64 Bytes;
  O1_UFS_SIZE Index;
  O1_UFS_VALIDATION Validation;

  if (Request == NULL || CdbSize > 16 || (CdbSize != 0 && Cdb == NULL)) {
    return O1_UFS_INVALID_ARGUMENT;
  }
  O1UfsZero (&Prepared, sizeof (Prepared));
  Prepared.Transaction = Transaction;
  Prepared.Lun = Lun;
  Prepared.TaskTag = TaskTag;
  Prepared.LastLba = LastLba;
  Prepared.BlockSize = BlockSize;
  for (Index = 0; Index < CdbSize; ++Index) { Prepared.Cdb[Index] = Cdb[Index]; }
  if (Transaction == 0) {
    if (CdbSize != 0) { return O1_UFS_INVALID_CDB; }
  } else if (Transaction == 1) {
    if (CdbSize == 0) { return O1_UFS_INVALID_CDB; }
    switch (Prepared.Cdb[0]) {
      case 0x00:
        if (CdbSize != 6 && CdbSize != 16) { return O1_UFS_INVALID_CDB; }
        break;
      case 0x35:
        if (CdbSize != 10 && CdbSize != 16) { return O1_UFS_INVALID_CDB; }
        break;
      case 0x9E:
        if (CdbSize != 16) { return O1_UFS_INVALID_CDB; }
        Prepared.ExpectedBytes = 32;
        break;
      case 0x28:
        if (CdbSize != 10 && CdbSize != 16) { return O1_UFS_INVALID_CDB; }
        Bytes = (O1_UFS_U64)O1UfsLoadBe16 (Prepared.Cdb + 7) * BlockSize;
        if (Bytes > O1_UFS_MAX_DATA_BYTES) { return O1_UFS_TRANSFER_LENGTH; }
        Prepared.ExpectedBytes = (O1_UFS_U32)Bytes;
        break;
      case 0x88:
        if (CdbSize != 16) { return O1_UFS_INVALID_CDB; }
        Bytes = (O1_UFS_U64)O1UfsLoadBe32 (Prepared.Cdb + 10) * BlockSize;
        if (Bytes > O1_UFS_MAX_DATA_BYTES) { return O1_UFS_TRANSFER_LENGTH; }
        Prepared.ExpectedBytes = (O1_UFS_U32)Bytes;
        break;
      default:
        return O1_UFS_UNSUPPORTED_COMMAND;
    }
  }
  Validation = O1UfsValidateRequest (&Prepared, &Expected);
  if (Validation != O1_UFS_VALID) { return Validation; }
  *Request = Prepared;
  return O1_UFS_VALID;
}

static inline O1_UFS_VALIDATION
O1UfsPrepareSyncCache10 (O1_UFS_U8 Lun, O1_UFS_U8 TaskTag, O1_UFS_REQUEST *Request)
{
  O1_UFS_U8 Cdb[16];
  O1UfsZero (Cdb, sizeof (Cdb));
  Cdb[0] = 0x35;
  return O1UfsPrepareRequest (1, Lun, TaskTag, Cdb, sizeof (Cdb), 0, 0, Request);
}

static inline O1_UFS_VALIDATION
O1UfsPrepareWrite (
  O1_UFS_U8 Lun, O1_UFS_U8 TaskTag, O1_UFS_U64 Lba, O1_UFS_U32 Blocks,
  O1_UFS_U64 LastLba, O1_UFS_U32 BlockSize,
  O1_UFS_U32 WriteAllowed, O1_UFS_U64 WriteStartLba, O1_UFS_U64 WriteEndLba,
  O1_UFS_REQUEST *Request
  )
{
  O1_UFS_REQUEST Prepared;
  O1_UFS_U32 Expected;
  O1_UFS_U64 Bytes;
  O1_UFS_VALIDATION Validation;

  if (Request == NULL) { return O1_UFS_INVALID_ARGUMENT; }
  O1UfsZero (&Prepared, sizeof (Prepared));
  Prepared.Transaction = 1;
  Prepared.Lun = Lun;
  Prepared.TaskTag = TaskTag;
  Prepared.LastLba = LastLba;
  Prepared.BlockSize = BlockSize;
  Prepared.WriteAllowed = WriteAllowed;
  Prepared.WriteStartLba = WriteStartLba;
  Prepared.WriteEndLba = WriteEndLba;

  if (Blocks != 0 && Blocks <= 0xFFFF && Lba <= 0xFFFFFFFFULL &&
      (O1_UFS_U64)(Blocks - 1) <= 0xFFFFFFFFULL - Lba) {
    Prepared.Cdb[0] = 0x2A;
    O1UfsStoreBe32 (Prepared.Cdb + 2, (O1_UFS_U32)Lba);
    O1UfsStoreBe16 (Prepared.Cdb + 7, (O1_UFS_U16)Blocks);
  } else {
    Prepared.Cdb[0] = 0x8A;
    O1UfsStoreBe64 (Prepared.Cdb + 2, Lba);
    O1UfsStoreBe32 (Prepared.Cdb + 10, Blocks);
  }
  Bytes = (O1_UFS_U64)Blocks * BlockSize;
  if (Bytes > O1_UFS_MAX_DATA_BYTES) { return O1_UFS_TRANSFER_LENGTH; }
  Prepared.ExpectedBytes = (O1_UFS_U32)Bytes;

  Validation = O1UfsValidateRequest (&Prepared, &Expected);
  if (Validation != O1_UFS_VALID) { return Validation; }
  *Request = Prepared;
  return O1_UFS_VALID;
}

static inline O1_UFS_VALIDATION
O1UfsPrepareCapacity16 (O1_UFS_U8 Lun, O1_UFS_U8 TaskTag, O1_UFS_REQUEST *Request)
{
  O1_UFS_U8 Cdb[16];
  O1UfsZero (Cdb, sizeof (Cdb));
  Cdb[0] = 0x9E;
  Cdb[1] = 0x10;
  O1UfsStoreBe32 (Cdb + 10, 32);
  return O1UfsPrepareRequest (1, Lun, TaskTag, Cdb, sizeof (Cdb), 0, 0, Request);
}

/* Select READ10 only when the complete range fits its 32-bit LBA. */
static inline O1_UFS_VALIDATION
O1UfsPrepareRead (
  O1_UFS_U8 Lun, O1_UFS_U8 TaskTag, O1_UFS_U64 Lba, O1_UFS_U32 Blocks,
  O1_UFS_U64 LastLba, O1_UFS_U32 BlockSize, O1_UFS_REQUEST *Request
  )
{
  O1_UFS_U8 Cdb[16];
  O1UfsZero (Cdb, sizeof (Cdb));
  if (Blocks != 0 && Blocks <= 0xFFFF && Lba <= 0xFFFFFFFFULL &&
      (O1_UFS_U64)(Blocks - 1) <= 0xFFFFFFFFULL - Lba) {
    Cdb[0] = 0x28;
    O1UfsStoreBe32 (Cdb + 2, (O1_UFS_U32)Lba);
    O1UfsStoreBe16 (Cdb + 7, (O1_UFS_U16)Blocks);
  } else {
    Cdb[0] = 0x88;
    O1UfsStoreBe64 (Cdb + 2, Lba);
    O1UfsStoreBe32 (Cdb + 10, Blocks);
  }
  return O1UfsPrepareRequest (1, Lun, TaskTag, Cdb, sizeof (Cdb), LastLba, BlockSize, Request);
}

static inline O1_UFS_VALIDATION
O1UfsValidateUcdAddress (O1_UFS_U64 UcdPhys)
{
  if (UcdPhys == 0 || (UcdPhys & 127) != 0 ||
      UcdPhys > O1_UFS_U64_MAX - (O1_UFS_UCD_BYTES - 1)) {
    return O1_UFS_PHYSICAL_ADDRESS;
  }
  return O1_UFS_VALID;
}

/* Legacy UTRL base is 1 KiB aligned. The caller still checks controller NUTRS. */
static inline O1_UFS_VALIDATION
O1UfsValidateUtrl (O1_UFS_U64 BasePhys, O1_UFS_U32 Slots)
{
  if (BasePhys == 0 || (BasePhys & 1023) != 0 || Slots == 0 || Slots > 32 ||
      BasePhys > O1_UFS_U64_MAX - ((O1_UFS_U64)Slots * O1_UFS_UTRD_BYTES - 1)) {
    return O1_UFS_PHYSICAL_ADDRESS;
  }
  return O1_UFS_VALID;
}

/* Build one UTRD (also an MCQ SQE) and UCD. Physical addresses must already be
   mapped/prepared by the caller; no virtual-to-physical identity assumption.
   IRQ=0, one PRD at most. Outputs are unchanged on failure; trailing capacity
   is untouched. Output spans must not overlap. The caller owns cache clean,
   barriers, submission, polling, invalidation and device qualification. */
static inline O1_UFS_VALIDATION
O1UfsBuildDescriptors (
  const O1_UFS_REQUEST *Request, O1_UFS_U64 UcdPhys, O1_UFS_U64 DmaPhys,
  O1_UFS_U8 *Utrd, O1_UFS_SIZE UtrdSize, O1_UFS_U8 *Ucd, O1_UFS_SIZE UcdSize
  )
{
  O1_UFS_REQUEST Prepared;
  O1_UFS_U32 Bytes;
  O1_UFS_SIZE Index;
  O1_UFS_UINTPTR UtrdAddress;
  O1_UFS_UINTPTR UcdAddress;
  O1_UFS_VALIDATION Validation;

  Validation = O1UfsValidateRequest (Request, &Bytes);
  if (Validation != O1_UFS_VALID) { return Validation; }
  if (Utrd == NULL || Ucd == NULL) { return O1_UFS_INVALID_ARGUMENT; }
  if (UtrdSize < O1_UFS_UTRD_BYTES || UcdSize < O1_UFS_UCD_BYTES) { return O1_UFS_BUFFER_TOO_SMALL; }
  UtrdAddress = (O1_UFS_UINTPTR)Utrd;
  UcdAddress = (O1_UFS_UINTPTR)Ucd;
  if ((UtrdAddress <= UcdAddress && UcdAddress - UtrdAddress < O1_UFS_UTRD_BYTES) ||
      (UcdAddress < UtrdAddress && UtrdAddress - UcdAddress < O1_UFS_UCD_BYTES)) {
    return O1_UFS_INVALID_ARGUMENT;
  }
  Validation = O1UfsValidateUcdAddress (UcdPhys);
  if (Validation != O1_UFS_VALID) { return Validation; }
  if (Bytes == 0) {
    if (DmaPhys != 0) { return O1_UFS_PHYSICAL_ADDRESS; }
  } else {
    if (Bytes < 4 || Bytes > O1_UFS_MAX_DATA_BYTES || (Bytes & 3) != 0) {
      return O1_UFS_TRANSFER_LENGTH;
    }
    if (DmaPhys == 0 || (DmaPhys & 3) != 0 || DmaPhys > O1_UFS_U64_MAX - (Bytes - 1) ||
        (DmaPhys <= UcdPhys && UcdPhys - DmaPhys < Bytes) ||
        (UcdPhys < DmaPhys && DmaPhys - UcdPhys < O1_UFS_UCD_BYTES)) {
      return O1_UFS_PHYSICAL_ADDRESS;
    }
  }
  Prepared = *Request;
  O1UfsZero (Utrd, O1_UFS_UTRD_BYTES);
  O1UfsZero (Ucd, O1_UFS_UCD_BYTES);
  O1UfsStoreLe32 (Utrd, O1UfsExpectedUtrdDw0 (&Prepared, Bytes));
  O1UfsStoreLe32 (Utrd + 8, 0x0F);
  O1UfsStoreLe64 (Utrd + 16, UcdPhys);
  O1UfsStoreLe16 (Utrd + 24, 128);
  O1UfsStoreLe16 (Utrd + 26, 128);
  O1UfsStoreLe16 (Utrd + 28, (O1_UFS_U16)(Bytes != 0));
  O1UfsStoreLe16 (Utrd + 30, 256);
  Ucd[0] = Prepared.Transaction;
  Ucd[1] = (O1_UFS_U8)(Bytes == 0 ? 0 : (O1UfsIsWriteRequest (&Prepared) ? 0x20 : 0x40));
  Ucd[2] = Prepared.Lun;
  Ucd[3] = Prepared.TaskTag;
  O1UfsStoreBe32 (Ucd + 12, Bytes);
  for (Index = 0; Index < 16; ++Index) { Ucd[16 + Index] = Prepared.Cdb[Index]; }
  if (Bytes != 0) {
    O1UfsStoreLe64 (Ucd + O1_UFS_PRDT_OFFSET, DmaPhys);
    O1UfsStoreLe32 (Ucd + O1_UFS_PRDT_OFFSET + 12, Bytes - 1);
  }
  return O1_UFS_VALID;
}

static inline O1_UFS_VALIDATION
O1UfsCompletionFailure (
  O1_UFS_COMPLETION *Result, O1_UFS_VALIDATION Validation, O1_UFS_OUTCOME Outcome
  )
{
  Result->Validation = Validation;
  Result->Outcome = Outcome;
  return Validation;
}

/* Internal response parser. Result is zeroed by a public verifier. Sense is
   bounded by both the announced segment and the Linux 18-byte UFS sense area.
   A well-formed CHECK CONDITION is a transported SCSI error, never success. */
static inline O1_UFS_VALIDATION
O1UfsVerifyResponse (
  const O1_UFS_REQUEST *Request, const O1_UFS_U8 *Response,
  O1_UFS_SIZE ResponseSize, O1_UFS_COMPLETION *Result
  )
{
  O1_UFS_SIZE EhsBytes;
  O1_UFS_SIZE SegmentBytes;
  O1_UFS_SIZE SenseOffset;
  O1_UFS_SIZE Index;
  O1_UFS_U8 SenseType;

  Result->TransportCompleted = 1;
  if (Response == NULL || ResponseSize < 32) {
    return O1UfsCompletionFailure (Result, O1_UFS_TRUNCATED_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  Result->Response = Response[6];
  Result->ScsiStatus = Response[7];
  Result->Flags = Response[1];
  if (Response[0] != (Request->Transaction == 0 ? 0x20 : 0x21) ||
      Response[2] != Request->Lun || Response[3] != Request->TaskTag) {
    return O1UfsCompletionFailure (Result, O1_UFS_COMPLETION_IDENTITY, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  if (Response[4] != 0 || Response[5] != 0) {
    return O1UfsCompletionFailure (Result, O1_UFS_INVALID_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  if (ResponseSize > O1_UFS_UPIU_BYTES) { ResponseSize = O1_UFS_UPIU_BYTES; }
  EhsBytes = (O1_UFS_SIZE)Response[8] * 32;
  SegmentBytes = O1UfsLoadBe16 (Response + 10);
  if (EhsBytes > ResponseSize - 32 || SegmentBytes > ResponseSize - 32 - EhsBytes) {
    return O1UfsCompletionFailure (Result, O1_UFS_TRUNCATED_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  if (Request->Transaction == 0) {
    if (Result->Response != 0 || Result->ScsiStatus != 0 || Result->Flags != 0 ||
        EhsBytes != 0 || SegmentBytes != 0) {
      return O1UfsCompletionFailure (Result, O1_UFS_INVALID_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
    }
  } else {
    Result->ResidualBytes = O1UfsLoadBe32 (Response + 12);
    SenseOffset = 32 + EhsBytes;
    if (SegmentBytes == 0 && ResponseSize - SenseOffset >= 2 &&
        O1UfsLoadBe16 (Response + SenseOffset) != 0) {
      return O1UfsCompletionFailure (Result, O1_UFS_INVALID_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
    }
    if (SegmentBytes != 0) {
      if (SegmentBytes < 2) {
        return O1UfsCompletionFailure (Result, O1_UFS_INVALID_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
      }
      Result->SenseLength = O1UfsLoadBe16 (Response + SenseOffset);
      if (Result->SenseLength > O1_UFS_SENSE_BYTES || Result->SenseLength > SegmentBytes - 2) {
        return O1UfsCompletionFailure (Result, O1_UFS_INVALID_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
      }
      for (Index = 0; Index < Result->SenseLength; ++Index) {
        Result->Sense[Index] = Response[SenseOffset + 2 + Index];
      }
      if (Result->SenseLength != 0) {
        SenseType = (O1_UFS_U8)(Result->Sense[0] & 0x7F);
        if ((SenseType == 0x70 || SenseType == 0x71) && Result->SenseLength >= 14) {
          Result->SenseKey = (O1_UFS_U8)(Result->Sense[2] & 0x0F);
          Result->Asc = Result->Sense[12];
          Result->Ascq = Result->Sense[13];
        } else if ((SenseType == 0x72 || SenseType == 0x73) && Result->SenseLength >= 4) {
          Result->SenseKey = (O1_UFS_U8)(Result->Sense[1] & 0x0F);
          Result->Asc = Result->Sense[2];
          Result->Ascq = Result->Sense[3];
        }
      }
    }
    if (Result->Response != 0) {
      return O1UfsCompletionFailure (Result, O1_UFS_RESPONSE_ERROR, O1_UFS_OUTCOME_PROTOCOL_ERROR);
    }
    if (Result->ScsiStatus != 0) {
      return O1UfsCompletionFailure (Result, O1_UFS_SCSI_STATUS, O1_UFS_OUTCOME_SCSI_ERROR);
    }
    if ((Result->Flags & 0x60) != 0 || Result->ResidualBytes != 0) {
      return O1UfsCompletionFailure (Result, O1_UFS_RESIDUAL_ERROR, O1_UFS_OUTCOME_PROTOCOL_ERROR);
    }
    if (Result->Flags != 0 || Result->SenseLength != 0) {
      return O1UfsCompletionFailure (Result, O1_UFS_INVALID_RESPONSE, O1_UFS_OUTCOME_PROTOCOL_ERROR);
    }
  }
  Result->Validation = O1_UFS_VALID;
  Result->Outcome = O1_UFS_OUTCOME_COMPLETED;
  return O1_UFS_VALID;
}

/* Input buffers are caller-invalidated CPU snapshots AFTER a real poll says
   completion occurred, not a poll implementation. On every return Result is
   initialized diagnostic data. Only VALID + OUTCOME_COMPLETED permits use of
   received data. OCS errors do not read Response. UcdPhys is the submitted PA. */
static inline O1_UFS_VALIDATION
O1UfsVerifyUtrd (
  const O1_UFS_REQUEST *Request, O1_UFS_U64 UcdPhys,
  const O1_UFS_U8 *Utrd, O1_UFS_SIZE UtrdSize,
  const O1_UFS_U8 *Response, O1_UFS_SIZE ResponseSize, O1_UFS_COMPLETION *Result
  )
{
  O1_UFS_U32 Bytes;
  O1_UFS_VALIDATION Validation;
  if (Result == NULL) { return O1_UFS_INVALID_ARGUMENT; }
  O1UfsZero (Result, sizeof (*Result));
  Validation = O1UfsValidateRequest (Request, &Bytes);
  if (Validation == O1_UFS_VALID) { Validation = O1UfsValidateUcdAddress (UcdPhys); }
  if (Validation != O1_UFS_VALID) { return O1UfsCompletionFailure (Result, Validation, O1_UFS_OUTCOME_NONE); }
  if (Utrd == NULL || UtrdSize < O1_UFS_UTRD_BYTES) {
    return O1UfsCompletionFailure (Result, O1_UFS_BUFFER_TOO_SMALL, O1_UFS_OUTCOME_NONE);
  }
  if (O1UfsLoadLe64 (Utrd + 16) != UcdPhys) {
    return O1UfsCompletionFailure (Result, O1_UFS_COMPLETION_IDENTITY, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  if (O1UfsLoadLe32 (Utrd) != O1UfsExpectedUtrdDw0 (Request, Bytes) ||
      O1UfsLoadLe16 (Utrd + 24) != 128 || O1UfsLoadLe16 (Utrd + 26) != 128 ||
      O1UfsLoadLe16 (Utrd + 28) != (O1_UFS_U16)(Bytes != 0) || O1UfsLoadLe16 (Utrd + 30) != 256) {
    return O1UfsCompletionFailure (Result, O1_UFS_COMPLETION_LAYOUT, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  Result->Ocs = (O1_UFS_U8)(O1UfsLoadLe32 (Utrd + 8) & 0x0F);
  if (Result->Ocs != 0) {
    return O1UfsCompletionFailure (Result, O1_UFS_OCS_ERROR, O1_UFS_OUTCOME_TRANSPORT_ERROR);
  }
  return O1UfsVerifyResponse (Request, Response, ResponseSize, Result);
}

/* MCQ CQE is 32 bytes, not a UTRD: address/SQid at +0; status/OCS at +16.
   Match all UCDBA bits 63:7 and the exact SQid bits 4:0 (not a tag-derived PA).
   CQE bits 6:5 are not address or SQid. Caller owns CQ head/tail and invalidation. */
static inline O1_UFS_VALIDATION
O1UfsVerifyMcq (
  const O1_UFS_REQUEST *Request, O1_UFS_U64 UcdPhys, O1_UFS_U32 Sqid,
  const O1_UFS_U8 *Cqe, O1_UFS_SIZE CqeSize,
  const O1_UFS_U8 *Response, O1_UFS_SIZE ResponseSize, O1_UFS_COMPLETION *Result
  )
{
  O1_UFS_U64 Address;
  O1_UFS_U32 Bytes;
  O1_UFS_VALIDATION Validation;
  if (Result == NULL) { return O1_UFS_INVALID_ARGUMENT; }
  O1UfsZero (Result, sizeof (*Result));
  Validation = O1UfsValidateRequest (Request, &Bytes);
  if (Validation == O1_UFS_VALID) { Validation = O1UfsValidateUcdAddress (UcdPhys); }
  if (Sqid > 31) { Validation = O1_UFS_INVALID_ARGUMENT; }
  if (Validation != O1_UFS_VALID) { return O1UfsCompletionFailure (Result, Validation, O1_UFS_OUTCOME_NONE); }
  if (Cqe == NULL || CqeSize < O1_UFS_CQE_BYTES) {
    return O1UfsCompletionFailure (Result, O1_UFS_BUFFER_TOO_SMALL, O1_UFS_OUTCOME_NONE);
  }
  Address = O1UfsLoadLe64 (Cqe);
  if ((Address & O1_UFS_UCDBA_MASK) != UcdPhys || (Address & 31) != Sqid) {
    return O1UfsCompletionFailure (Result, O1_UFS_COMPLETION_IDENTITY, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  if (O1UfsLoadLe16 (Cqe + 8) != 128 || O1UfsLoadLe16 (Cqe + 10) != 128 ||
      O1UfsLoadLe16 (Cqe + 12) != (O1_UFS_U16)(Bytes != 0) || O1UfsLoadLe16 (Cqe + 14) != 256) {
    return O1UfsCompletionFailure (Result, O1_UFS_COMPLETION_LAYOUT, O1_UFS_OUTCOME_PROTOCOL_ERROR);
  }
  Result->Ocs = (O1_UFS_U8)(O1UfsLoadLe32 (Cqe + 16) & 0x0F);
  if (Result->Ocs != 0) {
    return O1UfsCompletionFailure (Result, O1_UFS_OCS_ERROR, O1_UFS_OUTCOME_TRANSPORT_ERROR);
  }
  return O1UfsVerifyResponse (Request, Response, ResponseSize, Result);
}

/* Decode the actual 32-byte READ CAPACITY(16) data only after the caller has
   verified that command's successful completion. Never synthesize capacity.
   Failure leaves Capacity unchanged; no registration/media-present side effect. */
static inline O1_UFS_VALIDATION
O1UfsParseCapacity16 (
  const O1_UFS_U8 *Data, O1_UFS_SIZE DataSize, O1_UFS_CAPACITY *Capacity
  )
{
  O1_UFS_CAPACITY Parsed;
  O1_UFS_VALIDATION Validation;
  if (Data == NULL || Capacity == NULL) { return O1_UFS_INVALID_ARGUMENT; }
  if (DataSize < 32) { return O1_UFS_BUFFER_TOO_SMALL; }
  Parsed.LastLba = O1UfsLoadBe64 (Data);
  Parsed.BlockSize = O1UfsLoadBe32 (Data + 8);
  Validation = O1UfsValidateGeometry (Parsed.LastLba, Parsed.BlockSize);
  if (Validation != O1_UFS_VALID) { return Validation; }
  Parsed.ByteCapacity = (Parsed.LastLba + 1) * Parsed.BlockSize;
  Parsed.ReadOnly = 1;
  *Capacity = Parsed;
  return O1_UFS_VALID;
}

/* Portable IEEE 802.3 CRC32 for GPT header & entry-array verification. */
static inline O1_UFS_U32
O1UfsCrc32 (const O1_UFS_U8 *Data, O1_UFS_SIZE Len)
{
  O1_UFS_U32 Crc = 0xFFFFFFFFU;
  O1_UFS_SIZE I;
  O1_UFS_U32 Bit;

  for (I = 0; I < Len; ++I) {
    Crc ^= (O1_UFS_U32)Data[I];
    for (Bit = 0; Bit < 8U; ++Bit) {
      Crc = (Crc & 1U) ? ((Crc >> 1) ^ 0xEDB88320U) : (Crc >> 1);
    }
  }
  return ~Crc;
}

static inline int
O1UfsVerifyGptHeader (
  const O1_UFS_U8 *Lba1, O1_UFS_U32 BlockSize, O1_UFS_U64 LastLba,
  O1_UFS_U64 *FirstUsable, O1_UFS_U64 *LastUsable,
  O1_UFS_U64 *EntryLba, O1_UFS_U32 *EntryCount, O1_UFS_U32 *EntrySize,
  O1_UFS_U32 *EntryCrc
  )
{
  O1_UFS_U32 HdrSz;
  O1_UFS_U32 StoredCrc;
  O1_UFS_U32 CalcCrc;
  O1_UFS_U8  HdrCopy[512];
  O1_UFS_SIZE I;
  O1_UFS_U64 MyLba;
  O1_UFS_U64 FirstU;
  O1_UFS_U64 LastU;
  O1_UFS_U64 EntLba;
  O1_UFS_U32 EntCnt;
  O1_UFS_U32 EntSz;
  O1_UFS_U64 TotalEntBytes;

  if (Lba1 == NULL || BlockSize < 512U || BlockSize > 4096U) { return 0; }
  if (Lba1[0] != 'E' || Lba1[1] != 'F' || Lba1[2] != 'I' || Lba1[3] != ' ' ||
      Lba1[4] != 'P' || Lba1[5] != 'A' || Lba1[6] != 'R' || Lba1[7] != 'T') {
    return 0;
  }
  HdrSz = O1UfsLoadLe32 (Lba1 + 12);
  if (HdrSz < 92U || HdrSz > 512U || HdrSz > BlockSize) { return 0; }
  StoredCrc = O1UfsLoadLe32 (Lba1 + 16);
  for (I = 0; I < HdrSz; ++I) { HdrCopy[I] = Lba1[I]; }
  HdrCopy[16] = 0; HdrCopy[17] = 0; HdrCopy[18] = 0; HdrCopy[19] = 0;
  CalcCrc = O1UfsCrc32 (HdrCopy, HdrSz);
  if (CalcCrc != StoredCrc) { return 0; }

  MyLba  = O1UfsLoadLe64 (Lba1 + 24);
  FirstU = O1UfsLoadLe64 (Lba1 + 40);
  LastU  = O1UfsLoadLe64 (Lba1 + 48);
  EntLba = O1UfsLoadLe64 (Lba1 + 72);
  EntCnt = O1UfsLoadLe32 (Lba1 + 80);
  EntSz  = O1UfsLoadLe32 (Lba1 + 84);
  if (MyLba != 1ULL || FirstU < 2ULL || LastU < FirstU || LastU > LastLba - 1ULL) { return 0; }
  if (EntLba < 2ULL || EntLba >= FirstU) { return 0; }
  if (EntCnt == 0U || EntCnt > 256U || EntSz < 128U || EntSz > 512U) { return 0; }
  TotalEntBytes = (O1_UFS_U64)EntCnt * (O1_UFS_U64)EntSz;
  if (TotalEntBytes == 0ULL || TotalEntBytes > O1_UFS_MAX_DATA_BYTES) { return 0; }

  *FirstUsable = FirstU;
  *LastUsable  = LastU;
  *EntryLba    = EntLba;
  *EntryCount  = EntCnt;
  *EntrySize   = EntSz;
  *EntryCrc    = O1UfsLoadLe32 (Lba1 + 88);
  return 1;
}

static inline int
O1UfsIsForbiddenPartitionName (const O1_UFS_U8 *Utf16Name)
{
  char Asc[36];
  O1_UFS_SIZE I;
  for (I = 0; I < 35U; ++I) {
    O1_UFS_U16 Ch = O1UfsLoadLe16 (Utf16Name + I * 2U);
    if (Ch == 0U) { break; }
    if (Ch >= 'A' && Ch <= 'Z') { Ch = (O1_UFS_U16)(Ch - 'A' + 'a'); }
    Asc[I] = (Ch < 128U) ? (char)Ch : '?';
  }
  Asc[I] = '\0';
  /* Never allow sec_* or critical Android/OS partitions even if mis-typed. */
  if (Asc[0] == 's' && Asc[1] == 'e' && Asc[2] == 'c' && Asc[3] == '_') { return 1; }
  if ((Asc[0] == 'u' && Asc[1] == 'e' && Asc[2] == 'f' && Asc[3] == 'i') ||
      (Asc[0] == 'b' && Asc[1] == 'o' && Asc[2] == 'o' && Asc[3] == 't') ||
      (Asc[0] == 'u' && Asc[1] == 's' && Asc[2] == 'e' && Asc[3] == 'r' && Asc[4] == 'd' && Asc[5] == 'a' && Asc[6] == 't' && Asc[7] == 'a')) {
    return 1;
  }
  return 0;
}

/* Parse verified GPT entry array to locate the unique EFI System Partition
   (Type GUID C12A7328-F81F-11D2-BA4B-00A0C93EC93B). Returns 1 iff exact
   entry CRC32 passes and strictly ONE safe ESP partition exists. */
static inline int
O1UfsFindUniqueEspInGpt (
  const O1_UFS_U8 *Entries, O1_UFS_U32 EntryCount, O1_UFS_U32 EntrySize,
  O1_UFS_U32 ExpectedCrc, O1_UFS_U32 BlockSize,
  O1_UFS_U64 FirstUsable, O1_UFS_U64 LastUsable, O1_UFS_U64 LastLba,
  O1_UFS_U64 *OutStartLba, O1_UFS_U64 *OutEndLba
  )
{
  static const O1_UFS_U8 EspGuid[16] = {
    0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
    0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B
  };
  O1_UFS_SIZE TotalBytes = (O1_UFS_SIZE)EntryCount * (O1_UFS_SIZE)EntrySize;
  O1_UFS_U32  I;
  O1_UFS_U32  MatchCount = 0U;
  O1_UFS_U64  FoundStart = 0ULL;
  O1_UFS_U64  FoundEnd   = 0ULL;

  if (Entries == NULL || TotalBytes == 0U || OutStartLba == NULL || OutEndLba == NULL) {
    return 0;
  }
  if (O1UfsCrc32 (Entries, TotalBytes) != ExpectedCrc) {
    return 0;
  }
  for (I = 0; I < EntryCount; ++I) {
    const O1_UFS_U8 *Ent = Entries + (O1_UFS_SIZE)I * (O1_UFS_SIZE)EntrySize;
    O1_UFS_SIZE J;
    int Eq = 1;
    O1_UFS_U64 StartLba;
    O1_UFS_U64 EndLba;
    O1_UFS_U64 PartBytes;

    for (J = 0; J < 16U; ++J) {
      if (Ent[J] != EspGuid[J]) { Eq = 0; break; }
    }
    if (!Eq) { continue; }
    if (O1UfsIsForbiddenPartitionName (Ent + 56)) { return 0; }

    StartLba = O1UfsLoadLe64 (Ent + 32);
    EndLba   = O1UfsLoadLe64 (Ent + 40);
    if (StartLba < 6ULL || StartLba < FirstUsable || EndLba < StartLba ||
        EndLba > LastUsable || EndLba > LastLba - 4ULL) {
      return 0;
    }
    PartBytes = (EndLba - StartLba + 1ULL) * (O1_UFS_U64)BlockSize;
    /* ESP must be between 16 MiB and 8 GiB */
    if (PartBytes < (16ULL << 20) || PartBytes > (8ULL << 30)) {
      return 0;
    }
    FoundStart = StartLba;
    FoundEnd   = EndLba;
    MatchCount++;
  }
  if (MatchCount != 1U) {
    return 0;
  }
  *OutStartLba = FoundStart;
  *OutEndLba   = FoundEnd;
  return 1;
}

/* Verify that the first sector of the candidate ESP is a valid FAT boot sector. */
static inline int
O1UfsIsValidFatBootSector (const O1_UFS_U8 *Sector, O1_UFS_U32 BlockSize)
{
  O1_UFS_U16 Bps;
  int HasFatSig = 0;

  if (Sector == NULL || BlockSize < 512U) { return 0; }
  if (Sector[510] != 0x55U || Sector[511] != 0xAAU) { return 0; }
  Bps = O1UfsLoadLe16 (Sector + 11);
  if (Bps != 512U && Bps != 1024U && Bps != 2048U && Bps != 4096U) { return 0; }
  if (Sector[13] == 0U || (Sector[13] & (Sector[13] - 1U)) != 0U) { return 0; }
  if ((Sector[54] == 'F' && Sector[55] == 'A' && Sector[56] == 'T') ||
      (Sector[82] == 'F' && Sector[83] == 'A' && Sector[84] == 'T')) {
    HasFatSig = 1;
  }
  return HasFatSig;
}

#endif
