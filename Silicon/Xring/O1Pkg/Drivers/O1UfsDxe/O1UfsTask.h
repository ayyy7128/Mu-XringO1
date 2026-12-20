/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Portable QUERY TASK / owned ABORT TASK serialization. No controller access.
 */
#ifndef O1_UFS_TASK_H
#define O1_UFS_TASK_H

#include "O1UfsTransport.h"

#define O1_UFS_TASK_BYTES  80U
#define O1_UFS_QUERY_TASK  0x80U
#define O1_UFS_ABORT_TASK  0x01U

static inline O1_UFS_VALIDATION
O1UfsBuildTask (
  O1_UFS_U8 Lun, O1_UFS_U8 TransferTag, O1_UFS_U8 TaskSlot,
  O1_UFS_U8 Function, int TransferOwned,
  O1_UFS_U8 *Descriptor, O1_UFS_SIZE Size
  )
{
  if (Descriptor == NULL || Lun > 0x7F || TransferTag > 31 || TaskSlot > 7) {
    return O1_UFS_INVALID_ARGUMENT;
  }
  if (Size < O1_UFS_TASK_BYTES) { return O1_UFS_BUFFER_TOO_SMALL; }
  if (Function != O1_UFS_QUERY_TASK && Function != O1_UFS_ABORT_TASK) {
    return O1_UFS_UNSUPPORTED_COMMAND;
  }
  if (Function == O1_UFS_ABORT_TASK && !TransferOwned) {
    return O1_UFS_INVALID_ARGUMENT;
  }
  O1UfsZero (Descriptor, O1_UFS_TASK_BYTES);
  O1UfsStoreLe32 (Descriptor + 8, 0x0F);
  Descriptor[16] = 0x04;
  Descriptor[18] = Lun;
  Descriptor[19] = TaskSlot;
  Descriptor[21] = Function;
  O1UfsStoreBe32 (Descriptor + 28, Lun);
  O1UfsStoreBe32 (Descriptor + 32, TransferTag);
  return O1_UFS_VALID;
}

static inline O1_UFS_VALIDATION
O1UfsVerifyTask (
  O1_UFS_U8 Lun, O1_UFS_U8 TransferTag, O1_UFS_U8 TaskSlot,
  O1_UFS_U8 Function, const O1_UFS_U8 *Descriptor, O1_UFS_SIZE Size,
  O1_UFS_U8 *ServiceResponse
  )
{
  const O1_UFS_U8 *Request;
  const O1_UFS_U8 *Response;
  O1_UFS_U32 Service;

  if (Descriptor == NULL || ServiceResponse == NULL || Lun > 0x7F ||
      TransferTag > 31 || TaskSlot > 7) { return O1_UFS_INVALID_ARGUMENT; }
  if (Size < O1_UFS_TASK_BYTES) { return O1_UFS_BUFFER_TOO_SMALL; }
  if (Function != O1_UFS_QUERY_TASK && Function != O1_UFS_ABORT_TASK) {
    return O1_UFS_UNSUPPORTED_COMMAND;
  }
  if (O1UfsLoadLe32 (Descriptor) != 0 || O1UfsLoadLe32 (Descriptor + 4) != 0 ||
      O1UfsLoadLe32 (Descriptor + 12) != 0) { return O1_UFS_COMPLETION_LAYOUT; }
  if (O1UfsLoadLe32 (Descriptor + 8) != 0) { return O1_UFS_OCS_ERROR; }
  Request = Descriptor + 16;
  if (Request[0] != 0x04 || Request[1] != 0 || Request[2] != Lun ||
      Request[3] != TaskSlot || Request[4] != 0 || Request[5] != Function ||
      !O1UfsAllZero (Request + 6, 6) || O1UfsLoadBe32 (Request + 12) != Lun ||
      O1UfsLoadBe32 (Request + 16) != TransferTag || !O1UfsAllZero (Request + 20, 12)) {
    return O1_UFS_COMPLETION_IDENTITY;
  }
  Response = Descriptor + 48;
  if (Response[0] != 0x24 || Response[1] != 0 || Response[2] != Lun ||
      Response[3] != TaskSlot || Response[4] != 0 || Response[5] != 0 ||
      Response[6] != 0 || Response[7] != 0 || Response[8] != 0 ||
      O1UfsLoadBe16 (Response + 10) != 0 || !O1UfsAllZero (Response + 20, 12)) {
    return O1_UFS_INVALID_RESPONSE;
  }
  Service = O1UfsLoadBe32 (Response + 12);
  if (Service > 0xFF || (Service != 0 && Service != 4 && Service != 5 && Service != 8)) {
    return O1_UFS_RESPONSE_ERROR;
  }
  *ServiceResponse = (O1_UFS_U8)Service;
  return O1_UFS_VALID;
}

#endif
