// SPDX-License-Identifier: BSD-2-Clause-Patent

#include <AsmMacroLib.h>

// Stage-one translation only; the caller separately qualifies the DMA bus.
ASM_FUNC(O1UfsReadTranslation)
  mrs x2, CurrentEL
  cmp x2, #4
  b.eq 1f
  cmp x2, #8
  b.ne 5f
  mrs x3, hcr_el2
  tbnz x3, #0, 5f
  tbnz x3, #34, 5f
  cbnz x1, 3f
  at s1e2r, x0
  b 4f
3:
  at s1e2w, x0
  b 4f
1:
  cbnz x1, 2f
  at s1e1r, x0
  b 4f
2:
  at s1e1w, x0
4:
  isb
  mrs x0, par_el1
  ret
5:
  mov x0, #1
  ret
