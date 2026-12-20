#!/usr/bin/env python3
r"""
Build standalone Xiaomi Pad 7 Ultra (jinghu / XRING O1) UEFI v79 Multi-Boot Image:
  - Output image : F:\WOA\jinghu_woa\v2_reboot\out\Mu-jinghu-v79-multiboot.img (4,202,496 B)
  - Output FD    : F:\WOA\jinghu_woa\v2_reboot\out\SILICIUM_UEFI-jinghu-v79-multiboot.fd (4,194,304 B)
  - Output EFI   : F:\WOA\jinghu_woa\v2_reboot\out\O1AcpiDxe-jinghu-v79-multiboot.efi
  - Output AndEFI: F:\WOA\jinghu_woa\v2_reboot\out\O1AndroidBoot-jinghu-v79-multiboot.efi
  - Source snap  : F:\WOA\jinghu_woa\v2_reboot\src\uefi_v79_multiboot\
  - Baseline Mu-jinghu-v78-overnight.img, $HOME/silicium_jinghu_v78_overnight, and
    F:\WOA\jinghu_woa\v2_reboot\src\uefi_v78_overnight are NEVER modified!

Ported from dijun UEFI v7 multi-boot with production-clean menu (debug/PStore items removed):
  - O1MultiBootMenuLib (clean 3-item production menu: 1. WINDOWS 11 ARM64 (ESP) [5s default],
    2. ANDROID HYPEROS (SLOT _A), 3. POWER OFF; adaptive scaling for 3200x2136 / 2136x3200;
    feeds watchdog 0x0EC00C00C; no ANDROID DEBUG WDT-PSTORE / VIEW PSTORE LOG)
  - O1BootOptionsLib (registers "Android (HyperOS Slot _a)" in SI Boot Manager)
  - O1AndroidBoot (read-only direct boot of Android Slot _a via LUN2 boot_a / vendor_boot_a /
    init_boot_a / vbmeta_a; inherits live ABL bootconfig + patches slot_suffix=_a + vbmeta digest)
  - O1AcpiDxe: O1_SKIP_WIN_EBS_MAGIC (0x4F31414E44524F49 "O1ANDROI") guard in EBS hook to skip
    Windows ntoskrnl patching & tear down UEFI USB host on Android boot; defers USB/ACPI init
    to ReadyToBoot (Windows path only) so Android direct boot never touches USB/GPIO/I2C12.
  - MemoryMapLib: reserve Android Kernel (0x00200000..0x08000000) + Boot Initrd (0x0A000000..0x0C000000)
  - O1GopDxe: cancel refresh timer & restore ABL RCH/Mixer registers on Android EBS
  - O1UfsDxe: skip WindowsControllerHandoff on Android EBS (preserve ABL UFS state)
  - BootManager.c: bypass Volume-Up KeyCallback hijack of O1MultiBootMenuLib
  - Preserves all 13 XRING O1 ACPI _HIDs (4 old + 9 overnight Wave1/Wave2) and 3200x2136 GOP.
"""
import hashlib
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

OUT_DIR = Path(r"F:\WOA\jinghu_woa\v2_reboot\out")
SCRATCH_CLEAN_MENU = Path(__file__).resolve().parent / "O1MultiBootMenuLib_jinghu_clean.c"
if not SCRATCH_CLEAN_MENU.is_file():
    SCRATCH_CLEAN_MENU = Path(
        r"%USERPROFILE%\.gemini\antigravity-cli\brain\509d7ddd-f40a-4b11-940b-72862cccd36e\scratch\O1MultiBootMenuLib_jinghu_clean.c"
    )

# Write clean menu source into overlay staging area before invoking WSL
OVERLAY_DIR = Path(r"F:\WOA\jinghu_woa\v2_reboot\src\uefi_v79_multiboot_overlay")
MENU_DIR = OVERLAY_DIR / "O1Pkg" / "Library" / "O1MultiBootMenuLib"
MENU_DIR.mkdir(parents=True, exist_ok=True)
(MENU_DIR / "O1MultiBootMenuLib.c").write_text(SCRATCH_CLEAN_MENU.read_text(encoding="utf-8"), encoding="utf-8")

WSL_BUILD_SCRIPT = r"""
set -e
set -o pipefail

SRC_TREE="$HOME/silicium_jinghu_v78_overnight"
WORK="$HOME/silicium_jinghu_v79_multiboot"
OUT="/mnt/f/WOA/jinghu_woa/v2_reboot/out"
SNAP="/mnt/f/WOA/jinghu_woa/v2_reboot/src/uefi_v79_multiboot"
DIJUN_O1="/mnt/f/WOA/dijun_woa/src/uefi_v7/Silicon/Xring/O1Pkg"
OVERLAY="/mnt/f/WOA/jinghu_woa/v2_reboot/src/uefi_v79_multiboot_overlay"

if [ ! -d "$SRC_TREE/Mu_Basecore" ]; then
  echo "FATAL: Missing baseline WSL tree $SRC_TREE" >&2
  exit 1
fi

echo "[1/6] Preparing clean isolated WSL build tree $WORK from $SRC_TREE (never touching v78)..."
rm -rf "$WORK"
mkdir -p "$WORK"
rsync -a --exclude='Build/' --exclude='.git/' "$SRC_TREE/" "$WORK/"

echo "[2/6] Copying dijun multi-boot components + clean jinghu menu..."
mkdir -p "$WORK/Silicon/Xring/O1Pkg/Applications" "$WORK/Silicon/Xring/O1Pkg/Library"
rm -rf "$WORK/Silicon/Xring/O1Pkg/Applications/O1AndroidBoot" \
       "$WORK/Silicon/Xring/O1Pkg/Library/O1BootOptionsLib" \
       "$WORK/Silicon/Xring/O1Pkg/Library/O1MultiBootMenuLib"
cp -a "$DIJUN_O1/Applications/O1AndroidBoot" "$WORK/Silicon/Xring/O1Pkg/Applications/"
cp -a "$DIJUN_O1/Library/O1BootOptionsLib" "$WORK/Silicon/Xring/O1Pkg/Library/"
cp -a "$DIJUN_O1/Library/O1MultiBootMenuLib" "$WORK/Silicon/Xring/O1Pkg/Library/"
cp -f "$OVERLAY/O1Pkg/Library/O1MultiBootMenuLib/O1MultiBootMenuLib.c" \
      "$WORK/Silicon/Xring/O1Pkg/Library/O1MultiBootMenuLib/O1MultiBootMenuLib.c"

echo "[3/6] Patching jinghuPkg / O1Pkg / O1AcpiDxe / O1GopDxe / O1UfsDxe / MemoryMapLib / BootManager (idempotent)..."
python3 - <<'PY'
from pathlib import Path

root = Path('$HOME/silicium_jinghu_v79_multiboot')

# 1. O1Pkg.dec: add gO1AndroidBootFileGuid
dec = root / 'Silicon/Xring/O1Pkg/O1Pkg.dec'
txt = dec.read_text(encoding='utf-8')
guid_line = '  gO1AndroidBootFileGuid         = { 0x6F4A9C12, 0x8D31, 0x4E5B, { 0x92, 0x7A, 0x4C, 0x1D, 0x5E, 0x8B, 0x3A, 0x01 } }\n'
if 'gO1AndroidBootFileGuid' not in txt:
    anchor = '  gO1PkgTokenSpaceGuid           = { 0xA1B2C3D4, 0xE5F6, 0x4789, { 0x90, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0x02 } }\n'
    assert anchor in txt, 'O1Pkg.dec anchor missing'
    txt = txt.replace(anchor, anchor + guid_line, 1)
    dec.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1Pkg.dec')

# 2. O1AcpiDxe.c: O1_SKIP_WIN_EBS_MAGIC guard + O1UsbTeardownForAndroid + defer USB/ACPI to ReadyToBoot
acpi = root / 'Silicon/Xring/O1Pkg/Drivers/O1AcpiDxe/O1AcpiDxe.c'
txt = acpi.read_text(encoding='utf-8')
usb_teardown_helper = '''STATIC BOOLEAN  mO1UsbTornDown = FALSE;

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

'''
old_ebs = '''  O1ClearPanAndSpan ();
  if (!mO1PgPatched) {
    UINT32  HitMask = O1PatchWindowsKernelAtEbs ();'''
new_ebs = '''  O1ClearPanAndSpan ();
  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Direct Android Linux boot — skip Windows ntoskrnl patching & reset UEFI USB host */
    EFI_STATUS  EbsStatus = mO1OrigExitBootServices (ImageHandle, MapKey);
    if (!EFI_ERROR (EbsStatus)) {
      O1UsbTeardownForAndroid ();
      *(volatile UINT64 *)(UINTN)0x100480010ULL = 0ULL;
    }
    return EbsStatus;
  }
  if (!mO1PgPatched) {
    UINT32  HitMask = O1PatchWindowsKernelAtEbs ();'''
if 'O1UsbTeardownForAndroid' not in txt:
    hook_anchor = '''STATIC
EFI_STATUS
EFIAPI
O1ExitBootServicesHook ('''
    assert hook_anchor in txt, 'O1AcpiDxe.c O1ExitBootServicesHook anchor missing'
    txt = txt.replace(hook_anchor, usb_teardown_helper + hook_anchor, 1)
    assert old_ebs in txt, 'O1AcpiDxe.c EBS patch anchor missing'
    txt = txt.replace(old_ebs, new_ebs, 1)

old_init = '''  O1GfxInit ();
  mO1Stage = 1;
  O1GfxStage ();
  O1LogInit ();
  O1LogStage ("[O1USB] v54g DXE enter");
  mO1XhciReady = O1UsbHostInit ();
  O1LogPrint ("[O1USB] XHCI ready=%u\\n", mO1XhciReady);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] v54g XHCI=%u -> XrInstallAcpiTables\\n", mO1XhciReady));
  XrAcpiSelectXhci (mO1XhciReady);
  Status = XrInstallAcpiTables ();
  O1LogPrint ("[O1USB] ACPI install=%r\\n", Status);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] XrInstallAcpiTables: %r\\n", Status));
  return Status;
}'''
new_init = '''  O1GfxInit ();
  mO1Stage = 1;
  O1GfxStage ();
  O1LogInit ();
  O1LogStage ("[O1USB] v54g DXE enter");
  Status = EfiCreateEventReadyToBootEx (TPL_CALLBACK, O1OnReadyToBoot, NULL, &mO1ReadyToBootEvent);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] Deferred USB/ACPI to ReadyToBoot: %r\\n", Status));
  return EFI_SUCCESS;
}'''
if 'O1OnReadyToBoot' not in txt:
    init_header = '''STATIC EFI_EVENT  mO1ReadyToBootEvent;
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
  mO1XhciReady = O1UsbHostInit ();
  O1LogPrint ("[O1USB] XHCI ready=%u\\n", mO1XhciReady);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] v54g XHCI=%u -> XrInstallAcpiTables\\n", mO1XhciReady));
  XrAcpiSelectXhci (mO1XhciReady);
  Status = XrInstallAcpiTables ();
  O1LogPrint ("[O1USB] ACPI install=%r\\n", Status);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] XrInstallAcpiTables: %r\\n", Status));
}

EFI_STATUS
EFIAPI
O1AcpiDxeInitialize ('''
    init_anchor = '''EFI_STATUS
EFIAPI
O1AcpiDxeInitialize ('''
    assert init_anchor in txt, 'O1AcpiDxeInitialize anchor missing'
    txt = txt.replace(init_anchor, init_header, 1)
    assert old_init in txt, 'O1AcpiDxeInitialize body anchor missing'
    txt = txt.replace(old_init, new_init, 1)
acpi.write_text(txt, encoding='utf-8')
print('[OK] Patched O1AcpiDxe.c (Android EBS skip + USB teardown + deferred ReadyToBoot)')

# 3. MemoryMapLib.c: map Android Kernel (0x00200000..0x08000000) & Boot Initrd (0x0A000000..0x0C000000) Reserved
mmap = root / 'Platforms/Xiaomi/jinghuPkg/Library/MemoryMapLib/MemoryMapLib.c'
txt = mmap.read_text(encoding='utf-8')
mmap_changed = False
fdt_anchor = '  {"Boot FDT",            0x008000000ULL, 0x00400000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},\n'
assert fdt_anchor in txt, 'MemoryMapLib.c Boot FDT anchor missing'
if 'Android Kernel' not in txt:
    txt = txt.replace(
        fdt_anchor,
        '  {"Android Kernel",      0x000200000ULL, 0x007E00000ULL, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},\n' + fdt_anchor,
        1,
    )
    mmap_changed = True
if 'Boot Initrd' not in txt:
    txt = txt.replace(
        fdt_anchor,
        fdt_anchor + '  {"Boot Initrd",         0x00A000000ULL, 0x02000000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},\n',
        1,
    )
    mmap_changed = True
if mmap_changed:
    mmap.write_text(txt, encoding='utf-8')
    print('[OK] Patched MemoryMapLib.c (Android Kernel + Boot Initrd Reserved)')

# 4. jinghu.dsc: bind O1MultiBootMenuLib + O1BootOptionsLib + O1AndroidBoot + PcdPlatformBootTimeOut=0 + move RamLog out of pstore
dsc = root / 'Platforms/Xiaomi/jinghuPkg/jinghu.dsc'
txt = dsc.read_text(encoding='utf-8')
if 'O1MultiBootMenuLib' not in txt:
    lib_anchor = '  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf\n'
    lib_add = (
        lib_anchor +
        '  DeviceBootManagerLib|O1Pkg/Library/O1MultiBootMenuLib/O1MultiBootMenuLib.inf\n'
        '  PlatformBootOptionsLib|O1Pkg/Library/O1BootOptionsLib/O1BootOptionsLib.inf\n'
    )
    assert lib_anchor in txt, 'jinghu.dsc LibraryClasses anchor missing'
    txt = txt.replace(lib_anchor, lib_add, 1)

    comp_anchor = '  O1Pkg/Drivers/O1UfsDxe/O1UfsDxe.inf\n'
    comp_add = comp_anchor + '  O1Pkg/Applications/O1AndroidBoot/O1AndroidBoot.inf\n'
    assert comp_anchor in txt, 'jinghu.dsc Components anchor missing'
    txt = txt.replace(comp_anchor, comp_add, 1)

    pcd_anchor = '  gO1PkgTokenSpaceGuid.PcdO1UsbOtgEnGpio7Bit|14\n'
    pcd_add = pcd_anchor + '\n  # Multi-boot menu handles its own 5s countdown\n  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0\n'
    assert pcd_anchor in txt, 'jinghu.dsc PCD anchor missing'
    txt = txt.replace(pcd_anchor, pcd_add, 1)

    # Move O1RamLogLib out of Android console-ramoops (0xA0040000) into pmsg zone (0xA00C0000, 256 KiB)
    txt = txt.replace('PcdO1RamoopsConsoleBase|0xA0040000', 'PcdO1RamoopsConsoleBase|0xA00C0000', 1)
    txt = txt.replace('PcdO1RamoopsConsoleSize|0x00080000', 'PcdO1RamoopsConsoleSize|0x00040000', 1)

    dsc.write_text(txt, encoding='utf-8')
    print('[OK] Patched jinghu.dsc (MultiBootMenuLib + BootOptionsLib + O1AndroidBoot + PCDs)')

# 5. Extra.inc: include O1AndroidBoot.inf in FVMAIN
extra = root / 'Platforms/Xiaomi/jinghuPkg/Include/Extra.inc'
txt = extra.read_text(encoding='utf-8')
if 'O1AndroidBoot.inf' not in txt:
    anchor = '  INF PcBdsPkg/MsBootPolicy/MsBootPolicy.inf\n'
    repl = anchor + '  INF O1Pkg/Applications/O1AndroidBoot/O1AndroidBoot.inf\n'
    assert anchor in txt, 'Extra.inc anchor missing'
    txt = txt.replace(anchor, repl, 1)
    extra.write_text(txt, encoding='utf-8')
    print('[OK] Patched Extra.inc')

# 6. BootManager.c: bypass Volume-Up KeyCallback hijack of Multi-Boot Menu
bm = root / 'Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c'
txt = bm.read_text(encoding='utf-8')
if 'O1_MULTIBOOT_DIRECT_MENU' not in txt:
    old_after = '''  // Register Key Callback
  Status = RegisterKeyCallback ((EFI_DEVICE_PATH_PROTOCOL *)&KeypadDevicePath);
  if (!EFI_ERROR (Status) && GopProtocol != NULL) {
    // Set Screen Resolution
    UINT32 ScreenWidth  = GopProtocol->Mode->Info->HorizontalResolution;
    UINT32 ScreenHeight = GopProtocol->Mode->Info->VerticalResolution;

    // Set Combo Message Position
    XPos = (ScreenWidth - AsciiStrLen (ComboMessage) * EFI_GLYPH_WIDTH) / 2;
    YPos = ScreenHeight * 48 / 50;
  }

  // Execute Secondary After Console
  DeviceBootManagerAfterConsole ();'''
    new_after = '''  // O1_MULTIBOOT_DIRECT_MENU: Run O1MultiBootMenuLib directly without Volume-Up BootManager hijack
  (VOID)Status;
  (VOID)GopProtocol;
  DeviceBootManagerAfterConsole ();'''
    assert old_after in txt, 'BootManager.c AfterConsole anchor missing'
    txt = txt.replace(old_after, new_after, 1)
    bm.write_text(txt, encoding='utf-8')
    print('[OK] Patched BootManager.c')

# 7. O1GopDxe: cancel refresh timer & restore ABL RCH/Mixer regs on Android EBS
gop_c = root / 'Silicon/Xring/O1Pkg/Drivers/O1GopDxe/O1GopDxe.c'
txt = gop_c.read_text(encoding='utf-8')
if 'O1GopOnExitBootServices' not in txt:
    inc_anchor = '#include <Uefi.h>\n'
    inc_add = inc_anchor + '#include <Guid/EventGroup.h>\n'
    assert inc_anchor in txt, 'O1GopDxe.c include anchor missing'
    txt = txt.replace(inc_anchor, inc_add, 1)

    ev_anchor = 'STATIC EFI_EVENT                             mRefreshEvent;\n'
    ev_add = ev_anchor + 'STATIC EFI_EVENT                             mGopExitEvent;\n'
    assert ev_anchor in txt, 'O1GopDxe.c mRefreshEvent anchor missing'
    txt = txt.replace(ev_anchor, ev_add, 1)

    cb_anchor = '''STATIC
VOID
EFIAPI
O1GopRefresh (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  O1DpuPresent ();
}'''
    cb_add = cb_anchor + '''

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
}'''
    assert cb_anchor in txt, 'O1GopDxe.c O1GopRefresh anchor missing'
    txt = txt.replace(cb_anchor, cb_add, 1)

    timer_anchor = '''    if (!EFI_ERROR (TimerStatus)) {
      gBS->SetTimer (mRefreshEvent, TimerPeriodic, 333333);
    }'''
    timer_add = timer_anchor + '''
    gBS->CreateEventEx (
           EVT_NOTIFY_SIGNAL,
           TPL_NOTIFY,
           O1GopOnExitBootServices,
           NULL,
           &gEfiEventExitBootServicesGuid,
           &mGopExitEvent
           );'''
    assert timer_anchor in txt, 'O1GopDxe.c timer anchor missing'
    txt = txt.replace(timer_anchor, timer_add, 1)
    gop_c.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1GopDxe.c (ExitBootServices timer cancel)')

txt = gop_c.read_text(encoding='utf-8')
if 'mOrigRchSaved' not in txt:
    st_anchor = 'STATIC UINT32                                mConsecutiveFailures;\n'
    st_add = st_anchor + '''STATIC BOOLEAN                               mOrigRchSaved;
STATIC BOOLEAN                               mOrigMixSaved;
STATIC UINTN                                 mOrigRchBase;
STATIC UINT32                                mOrigStride0;
STATIC UINT32                                mOrigCropX;
STATIC UINT32                                mOrigCropY;
STATIC UINT32                                mOrigMixX;
STATIC UINT32                                mOrigMixY;
'''
    assert st_anchor in txt, 'O1GopDxe.c mConsecutiveFailures anchor missing'
    txt = txt.replace(st_anchor, st_add, 1)

    save_anchor = '''          MmioWrite32 (RchBase + DPU_RCH_LSTRIDE0_OFF, FullStrideBytes);
          MmioWrite32 (RchBase + DPU_RCH_LCROP_X_OFF, CropX);
          MmioWrite32 (RchBase + DPU_RCH_LCROP_Y_OFF, CropY);
          if ((MmioRead32 (DpuBase + DPU_MIXER0_L0_CTL_OFF) & 0xFFU) == ((Idx << 4) | 1U)) {
            MmioWrite32 (DpuBase + DPU_MIXER0_L0_X_OFF, CropX);
            MmioWrite32 (DpuBase + DPU_MIXER0_L0_Y_OFF, CropY);
          }'''
    save_repl = '''          mOrigRchBase  = RchBase;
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
          }'''
    assert save_anchor in txt, 'O1GopDxe.c RCH write anchor missing'
    txt = txt.replace(save_anchor, save_repl, 1)

    ebs_anchor = '''  if (mRefreshEvent != NULL) {
    gBS->SetTimer (mRefreshEvent, TimerCancel, 0);
  }
  mCommandMode = FALSE;'''
    ebs_repl = '''  if (mRefreshEvent != NULL) {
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
  }'''
    assert ebs_anchor in txt, 'O1GopDxe.c EBS anchor missing'
    txt = txt.replace(ebs_anchor, ebs_repl, 1)
    gop_c.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1GopDxe.c (restore ABL RCH/Mixer regs on Android boot)')

gop_inf = root / 'Silicon/Xring/O1Pkg/Drivers/O1GopDxe/O1GopDxe.inf'
txt = gop_inf.read_text(encoding='utf-8')
if 'gEfiEventExitBootServicesGuid' not in txt:
    if '[Guids]' in txt:
        txt = txt.replace('[Guids]\n', '[Guids]\n  gEfiEventExitBootServicesGuid\n', 1)
    else:
        txt = txt.rstrip() + '\n\n[Guids]\n  gEfiEventExitBootServicesGuid\n'
    gop_inf.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1GopDxe.inf')

# 8. O1UfsDxe: skip WindowsControllerHandoff on Android direct boot
ufs_c = root / 'Silicon/Xring/O1Pkg/Drivers/O1UfsDxe/O1UfsDxe.c'
txt = ufs_c.read_text(encoding='utf-8')
if 'O1_SKIP_WIN_EBS_MAGIC' not in txt:
    ufs_anchor = '''  if (mChanged) {
    MarkDma (1);
    Status = ReleaseLists ();
    if (EFI_ERROR (Status)) { HaltQuarantined (); }
  }
  WindowsControllerHandoff ();'''
    ufs_repl = '''  if (mChanged) {
    MarkDma (1);
    Status = ReleaseLists ();
    if (EFI_ERROR (Status)) { HaltQuarantined (); }
  }
  if (*(volatile UINT64 *)(UINTN)0x100480010ULL != 0x4F31414E44524F49ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Keep ReleaseLists()-restored ABL UFS state intact for Android xr_ufs.ko */
    WindowsControllerHandoff ();
  }'''
    assert ufs_anchor in txt, 'O1UfsDxe.c EBS anchor missing'
    txt = txt.replace(ufs_anchor, ufs_repl, 1)
    ufs_c.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1UfsDxe.c (preserve ABL UFS handoff on Android boot)')
PY

echo "[4/6] Building jinghuPkg UEFI v79-multiboot with CLANGDWARF..."
cd "$WORK"
export WORKSPACE="$WORK"
export EDK_TOOLS_PATH="$WORKSPACE/Mu_Basecore/BaseTools"
export PACKAGES_PATH="$WORKSPACE:$WORKSPACE/Mu_Basecore:$WORKSPACE/Silicon/Xring:$WORKSPACE/Silicon/Silicium:$WORKSPACE/Common/Mu:$WORKSPACE/Common/Mu_OEM_Sample:$WORKSPACE/Platforms:$WORKSPACE/Platforms/Xiaomi"
export PATH="$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/c/bin:$PATH"
export PYTHON_COMMAND=python3
export CLANG_BIN=/usr/bin/
export CLANG_HOST_BIN=/usr/bin/

build -p Platforms/Xiaomi/jinghuPkg/jinghu.dsc -a AARCH64 -t CLANGDWARF -b DEBUG \
  -D ENABLE_SECUREBOOT=0 -D FD_BASE=0x100000000 -D FD_SIZE=0x400000 -D FD_BLOCKS=0x400 \
  2>&1 | tee /tmp/jinghu_build_v79_multiboot.log | tail -50

echo "[5/6] Packing Mu-jinghu-v79-multiboot.img..."
FD="$WORK/Build/jinghuPkg/DEBUG_CLANGDWARF/FV/SILICIUM_UEFI.fd"
EFI="$WORK/Build/jinghuPkg/DEBUG_CLANGDWARF/AARCH64/O1AcpiDxe.efi"
ANDEFI="$WORK/Build/jinghuPkg/DEBUG_CLANGDWARF/AARCH64/O1AndroidBoot.efi"
KERNEL="/tmp/jinghu_v79_multiboot_kernel"
IMG="/tmp/Mu-jinghu-v79-multiboot.img"

test -f "$FD" && test -f "$EFI" && test -f "$ANDEFI"
cat BootShim/BootShim.bin "$FD" > "$KERNEL"
python3 Resources/Scripts/mkbootimg.py --kernel "$KERNEL" -o "$IMG" --header_version 4
python3 - "$KERNEL" "$IMG" <<'PY'
import os, sys
kernel, image = sys.argv[1], sys.argv[2]
ks = os.path.getsize(kernel)
size = 4096 + ((ks + 4095) // 4096) * 4096
with open(image, "r+b") as f:
    f.truncate(size)
print(f"kernel={ks} image={os.path.getsize(image)} target={size}")
PY

echo "[6/6] Copying artifacts & clean source snapshot to Windows workspace..."
mkdir -p "$OUT" "$SNAP/Platforms/Xiaomi" "$SNAP/Silicon/Xring" "$SNAP/BootShim"
cp -f "$IMG" "$OUT/Mu-jinghu-v79-multiboot.img"
cp -f "$FD" "$OUT/SILICIUM_UEFI-jinghu-v79-multiboot.fd"
cp -f "$EFI" "$OUT/O1AcpiDxe-jinghu-v79-multiboot.efi"
cp -f "$ANDEFI" "$OUT/O1AndroidBoot-jinghu-v79-multiboot.efi"
cp -f "$WORK/Build/jinghuPkg/DEBUG_CLANGDWARF/AARCH64/BdsDxe.efi" "$OUT/BdsDxe-jinghu-v79-multiboot.efi"
rm -rf "$SNAP/Platforms/Xiaomi/jinghuPkg" "$SNAP/Silicon/Xring/O1Pkg"
cp -a "$WORK/Platforms/Xiaomi/jinghuPkg" "$SNAP/Platforms/Xiaomi/"
cp -a "$WORK/Silicon/Xring/O1Pkg" "$SNAP/Silicon/Xring/"
cp -a "$WORK/BootShim/." "$SNAP/BootShim/"
sha256sum "$OUT/Mu-jinghu-v79-multiboot.img" "$OUT/SILICIUM_UEFI-jinghu-v79-multiboot.fd" \
          "$OUT/O1AcpiDxe-jinghu-v79-multiboot.efi" "$OUT/O1AndroidBoot-jinghu-v79-multiboot.efi"
"""


def main() -> None:
    p = subprocess.run(["wsl", "-e", "bash", "-lc", WSL_BUILD_SCRIPT])
    if p.returncode != 0:
        raise SystemExit(p.returncode)

    img = OUT_DIR / "Mu-jinghu-v79-multiboot.img"
    fd = OUT_DIR / "SILICIUM_UEFI-jinghu-v79-multiboot.fd"
    efi = OUT_DIR / "O1AcpiDxe-jinghu-v79-multiboot.efi"
    and_efi = OUT_DIR / "O1AndroidBoot-jinghu-v79-multiboot.efi"
    for f in (img, fd, efi, and_efi):
        assert f.is_file(), f"Missing output artifact: {f}"
    assert img.stat().st_size == 4202496, f"Unexpected img size: {img.stat().st_size}"
    assert fd.stat().st_size == 4194304, f"Unexpected fd size: {fd.stat().st_size}"

    bds_efi = OUT_DIR / "BdsDxe-jinghu-v79-multiboot.efi"
    assert bds_efi.is_file(), f"Missing BdsDxe EFI: {bds_efi}"

    efi_bytes = efi.read_bytes()
    required_acpi_markers = (
        b"XRJH_V78", b"XRJH_F78",
        b"QCOM24A5", b"HS1B", b"PNP0D10", b"CPU9",
        b"XRNG9916", b"XRNG6639", b"XRNGD001", b"XRNG0925",
        b"XRNG0400", b"XRNG2756", b"XRNG663B", b"XRNG9917", b"XRNG0B01", b"XRNG0A01",
        b"XRNG0C01", b"XRNG8030", b"XRNG0D01",
        b"NPU0", b"BATT", b"BTH0", b"PEN0", b"BTN0", b"AUD0", b"RTCT", b"POG0", b"HAL0",
        b"\x00\x00\x00\xe7", b"\x00\x10\x08\xe8", b"\x00\x10\x18\xe8",
        b"\x00\x80\x00\xeb", b"\x00\xa0\x10\xec",
        b"[O1USB] v54g ReadyToBoot enter",
    )
    for marker in required_acpi_markers:
        assert marker in efi_bytes, f"Missing marker {marker!r} in {efi.name}"
    for forbidden in (b"XRNG3910", b"XRDJ_V05", b"XRDJ_V06"):
        assert forbidden not in efi_bytes, f"Forbidden dijun marker {forbidden!r} in {efi.name}"

    bds_bytes = bds_efi.read_bytes()
    for marker in (b"XIAOMI PAD 7 ULTRA - MULTI BOOT", b"1. WINDOWS 11 ARM64 (ESP)",
                   b"2. ANDROID HYPEROS (SLOT _A)", b"3. POWER OFF", b"LOADING ANDROID SLOT _A...",
                   b"AUTO BOOT WINDOWS 11 IN %uS..."):
        assert marker in bds_bytes, f"Missing clean menu marker {marker!r} in {bds_efi.name}"
    for debug_tok in (b"ANDROID DEBUG", b"WDT-PSTORE", b"VIEW PSTORE LOG", b"RAMOOPS", b"PSTORE LOG CAPTURED"):
        assert debug_tok not in bds_bytes, f"Debug/PStore token {debug_tok!r} leaked into {bds_efi.name}!"

    and_bytes = and_efi.read_bytes()
    assert b"VNDRBOOT" in and_bytes and b"#BOOTCONFIG" in and_bytes, "O1AndroidBoot markers missing"

    # Confirm v78 baseline intact
    v78 = OUT_DIR / "Mu-jinghu-v78-overnight.img"
    assert v78.is_file() and v78.stat().st_size == 4202496, "Baseline Mu-jinghu-v78-overnight.img missing/corrupt!"

    for f in (img, fd, efi, and_efi, bds_efi):
        sha = hashlib.sha256(f.read_bytes()).hexdigest()
        print(f"[VERIFIED] {f.name} ({f.stat().st_size} B) sha256={sha}")
    print("[VERIFIED] jinghu v79-multiboot: 13 XRNG _HIDs + clean 3-item menu + no DEBUG/PSTORE tokens + O1AndroidBoot!")


if __name__ == "__main__":
    main()
