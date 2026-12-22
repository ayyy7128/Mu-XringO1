_Head:
#if REQUIRES_KERNEL_HEADER == 1
  /* Standard 64-byte ARM64 Linux Image header (required by violin ABL). */
  .word 0x91005a4d                /* "MZ": add x13, x18, #0x16 */
  b     _Start

  .quad 0x0                       /* text_offset */
  .quad (FD_SIZE + 0x10000)       /* image_size */
  .quad 0xa                       /* flags */
  .quad 0x0                       /* res2 */
  .quad 0x0                       /* res3 */
  .quad 0x0                       /* res4 */
  .word 0x644d5241                /* "ARM\x64" */
  .word 0x0                       /* res5 */

_Start:
  adr   x1, _Payload              /* Set _Entry address */
#else
  adr   x1, _Payload    /* Set _Entry address */
  b     _Start          /* Jump to the real code */

_Start:
#endif
  /* Save incoming FDT PA (x0) at 0x100480000 with magic "O1FDT001" (0x313030544446314F) */
  movz  x2, #0x0048, lsl #16
  movk  x2, #0x0001, lsl #32

  movz  x3, #0x314F
  movk  x3, #0x4446, lsl #16
  movk  x3, #0x3054, lsl #32
  movk  x3, #0x3130, lsl #48

  str   x3, [x2, #0]
  str   x0, [x2, #8]
  dc    civac, x2
  dsb   sy

  mov   x4, x1
  ldr   x5, =FD_BASE
  cmp   x4, x5
  beq   _Entry
  ldr   x6, =FD_SIZE

_CopyLoop:
  ldp   x2, x3, [x4], #16
  stp   x2, x3, [x5], #16
  subs  x6, x6, #16
  b.ne  _CopyLoop
  ldr   x5, =FD_BASE

_Entry:
  br    x5

_Dead:
  b     _Dead

.ltorg
.text
#if REQUIRES_KERNEL_HEADER == 1
.align 12
#else
.align 4
#endif

_Payload:
