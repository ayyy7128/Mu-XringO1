#!/usr/bin/env python3
r"""
在 WSL 独立构建树 $HOME/silicium_dijun_v7 中构建 UEFI v7（Project Silicium 多系统选单 + 只读 Android Slot _a 直启）：
  - 零污染：从 $HOME/silicium_dijun_v6 克隆独立构建树 $HOME/silicium_dijun_v7；
  - 合入 O1Pkg/Applications/O1AndroidBoot (只读解析 LUN 2 boot_a + vendor_boot_a + init_boot_a + 继承/修补 live bootconfig & FDT 直启 Android)；
  - 合入 O1Pkg/Library/O1MultiBootMenuLib (开机大字号图形选单，5s 倒计时默认进 Windows 11，按键可选 Android / UEFI Boot Manager / 关机)；
  - 合入 O1Pkg/Library/O1BootOptionsLib (向 SI Boot Manager 注册 "Android (HyperOS Slot _a)")；
  - 扩展 MemoryMapLib.c 保留映射 "Boot Initrd" (0x0A000000..0x0C000000, 32 MiB) 供安全读取 ABL live bootconfig；
  - 在 O1AcpiDxe.c 的 ExitBootServices Hook 中增加 O1_SKIP_WIN_EBS_MAGIC 判断，启动 Android 时不执行 Windows ntoskrnl 补丁与画方块；
  - 编译产出 Mu-dijun-v7.img / SILICIUM_UEFI-dijun-v7.fd / O1AcpiDxe-dijun-v7.efi / O1AndroidBoot-dijun-v7.efi，
    并同步完整源码快照到 F:\WOA\dijun_woa\src\uefi_v7\。

纯本地构建，绝不触碰手机。
"""
import hashlib
import subprocess
from pathlib import Path

WSL_SCRIPT = r"""
set -e

SRC_TREE=$HOME/silicium_dijun_v6
V7_TREE=$HOME/silicium_dijun_v7
OVERLAY=/mnt/f/WOA/dijun_woa/src/uefi_v7_overlay
OUT=/mnt/f/WOA/dijun_woa/out

if [ ! -d "$V7_TREE" ]; then
  echo "[*] Cloning $SRC_TREE -> $V7_TREE (hardlink/copy)..."
  cp -a "$SRC_TREE" "$V7_TREE"
fi

# Sync clean overlay files into V7_TREE
mkdir -p "$V7_TREE/Silicon/Xring/O1Pkg/Applications" "$V7_TREE/Silicon/Xring/O1Pkg/Library"
rm -rf "$V7_TREE/Silicon/Xring/O1Pkg/Applications/O1AndroidBoot" \
       "$V7_TREE/Silicon/Xring/O1Pkg/Library/O1BootOptionsLib" \
       "$V7_TREE/Silicon/Xring/O1Pkg/Library/O1MultiBootMenuLib"
cp -a "$OVERLAY/O1Pkg/Applications/O1AndroidBoot" "$V7_TREE/Silicon/Xring/O1Pkg/Applications/"
cp -a "$OVERLAY/O1Pkg/Library/O1BootOptionsLib" "$V7_TREE/Silicon/Xring/O1Pkg/Library/"
cp -a "$OVERLAY/O1Pkg/Library/O1MultiBootMenuLib" "$V7_TREE/Silicon/Xring/O1Pkg/Library/"

# Patch O1Pkg.dec, O1AcpiDxe.c, MemoryMapLib.c, dijun.dsc, Extra.inc, build_dijun.sh cleanly (idempotent)
python3 - <<'PY'
from pathlib import Path

root = Path('$HOME/silicium_dijun_v7')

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

# 2. O1AcpiDxe.c: skip Windows kernel patching & tear down UEFI USB host state when booting Android (O1_SKIP_WIN_EBS_MAGIC)
acpi = root / 'Silicon/Xring/O1Pkg/Drivers/O1AcpiDxe/O1AcpiDxe.c'
txt = acpi.read_text(encoding='utf-8')
old_skip_v1 = '''  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Direct Android Linux boot — skip Windows ntoskrnl EBS patching */
    *(volatile UINT64 *)(UINTN)0x100480010ULL = 0ULL;
    return mO1OrigExitBootServices (ImageHandle, MapKey);
  }'''
old_skip_v2 = '''  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Direct Android Linux boot — skip Windows ntoskrnl EBS patching (preserve on retry) */
    EFI_STATUS  EbsStatus = mO1OrigExitBootServices (ImageHandle, MapKey);
    if (!EFI_ERROR (EbsStatus)) {
      *(volatile UINT64 *)(UINTN)0x100480010ULL = 0ULL;
    }
    return EbsStatus;
  }'''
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

  /* Turn off OTG 5V power GPIOs enabled by O1UsbSetOtgPower() */
  OtgEnBit = FixedPcdGet32 (PcdO1UsbOtgEnGpio7Bit);
  if (OtgEnBit < 32U) {
    O1GpioSetOutput (O1_GPIO7_BASE, OtgEnBit, FALSE);
  }
  O1GpioSetOutput (O1_GPIO6_BASE, O1_GPIO_210_BIT, FALSE);

  /* Hold DWC3 controller in reset and clear UEFI USB2-only/VBUS overrides */
  O1UsbControllerReset (TRUE);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_VBUS_CC_SEL);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_VBUS_CC_SEL, Reg & ~3U);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_COMBOPHY_BYPASS, Reg & ~O1_USBS_BYPASS_U2ONLY);
  Reg = O1Read32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE);
  O1Write32 (O1_USB_SCTRL_BASE, O1_USBS_STAR_FIX_DISABLE, Reg & ~O1_USBS_STAR_DECOUPLE_U3);

  /* Assert HSS1 USB subsystem reset so Android xring-usb probes a clean cold controller */
  O1MmioWrite32 (O1_USB_HSS1_BASE, O1_HSS1_RST0_W1C, O1_HSS1_RST0_USB_ALL);
  MicroSecondDelay (5000);
}

'''
new_skip_v3 = '''  if (*(volatile UINT64 *)(UINTN)0x100480010ULL == 0x4F31414E44524F49ULL) {
    /* O1_SKIP_WIN_EBS_MAGIC: Direct Android Linux boot — skip Windows ntoskrnl patching & reset UEFI USB host */
    EFI_STATUS  EbsStatus = mO1OrigExitBootServices (ImageHandle, MapKey);
    if (!EFI_ERROR (EbsStatus)) {
      O1UsbTeardownForAndroid ();
      *(volatile UINT64 *)(UINTN)0x100480010ULL = 0ULL;
    }
    return EbsStatus;
  }'''
if 'O1UsbTeardownForAndroid' not in txt:
    hook_anchor = '''STATIC
EFI_STATUS
EFIAPI
O1ExitBootServicesHook ('''
    assert hook_anchor in txt, 'O1AcpiDxe.c O1ExitBootServicesHook anchor missing'
    txt = txt.replace(hook_anchor, usb_teardown_helper + hook_anchor, 1)
    if old_skip_v2 in txt:
        txt = txt.replace(old_skip_v2, new_skip_v3, 1)
    elif old_skip_v1 in txt:
        txt = txt.replace(old_skip_v1, new_skip_v3, 1)
    else:
        anchor = '''  O1ClearPanAndSpan ();
  if (!mO1PgPatched) {'''
        repl = '  O1ClearPanAndSpan ();\n' + new_skip_v3 + '\n  if (!mO1PgPatched) {'
        assert anchor in txt, 'O1AcpiDxe.c EBS anchor missing'
        txt = txt.replace(anchor, repl, 1)
    acpi.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1AcpiDxe.c (Android EBS skip guard + USB teardown)')

# 2b. O1AcpiDxe.c: Defer O1UsbHostInit() + XrInstallAcpiTables() to ReadyToBoot so Android direct boot NEVER touches USB/HSS1/LPIS/I2C12/PTN3222/GPIO
txt = acpi.read_text(encoding='utf-8')
if 'O1OnReadyToBoot' not in txt:
    init_anchor = '''EFI_STATUS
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
  mO1XhciReady = O1UsbHostInit ();
  O1LogPrint ("[O1USB] XHCI ready=%u\\n", mO1XhciReady);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] v54g XHCI=%u -> XrInstallAcpiTables\\n", mO1XhciReady));
  XrAcpiSelectXhci (mO1XhciReady);
  Status = XrInstallAcpiTables ();
  O1LogPrint ("[O1USB] ACPI install=%r\\n", Status);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] XrInstallAcpiTables: %r\\n", Status));
  return Status;
}'''
    init_repl = '''STATIC EFI_EVENT  mO1ReadyToBootEvent;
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
O1AcpiDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  O1ClearPanAndSpan ();
  gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, O1OnExitBootServices, NULL, &mO1EbsNotifyEvent);
  gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, O1OnExitBootServices, NULL, &mO1EbsCallbackEvent);
  O1InstallEbsHook ();
  O1GfxInit ();

  /* Defer USB host bring-up & ACPI table install to ReadyToBoot (Windows path only) */
  Status = EfiCreateEventReadyToBootEx (TPL_CALLBACK, O1OnReadyToBoot, NULL, &mO1ReadyToBootEvent);
  DEBUG ((DEBUG_ERROR, "[O1Acpi] Deferred USB/ACPI to ReadyToBoot: %r\\n", Status));
  return EFI_SUCCESS;
}'''
    assert init_anchor in txt, 'O1AcpiDxe.c O1AcpiDxeInitialize anchor missing'
    txt = txt.replace(init_anchor, init_repl, 1)
    acpi.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1AcpiDxe.c (deferred O1UsbHostInit & ACPI install to Windows ReadyToBoot)')

# 3. MemoryMapLib.c: map stock ABL Android Kernel (0x00200000..0x08000000) & Boot Initrd (0x0A000000..0x0C000000) as Reserved
mmap = root / 'Platforms/Xiaomi/dijunPkg/Library/MemoryMapLib/MemoryMapLib.c'
txt = mmap.read_text(encoding='utf-8')
mmap_changed = False
if 'Android Kernel' not in txt:
    anchor = '  {"Boot FDT",            0x008000000ULL, 0x00400000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},\n'
    repl = '  {"Android Kernel",      0x000200000ULL, 0x007E00000ULL, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},\n' + anchor
    assert anchor in txt, 'MemoryMapLib.c Boot FDT anchor missing'
    txt = txt.replace(anchor, repl, 1)
    mmap_changed = True
if 'Boot Initrd' not in txt:
    anchor = '  {"Boot FDT",            0x008000000ULL, 0x00400000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},\n'
    repl = anchor + '  {"Boot Initrd",         0x00A000000ULL, 0x02000000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},\n'
    assert anchor in txt, 'MemoryMapLib.c Boot FDT anchor missing'
    txt = txt.replace(anchor, repl, 1)
    mmap_changed = True
if mmap_changed:
    mmap.write_text(txt, encoding='utf-8')
    print('[OK] Patched MemoryMapLib.c (Android Kernel 0x00200000..0x08000000 + Boot Initrd 0x0A000000..0x0C000000 Reserved)')

# 4. dijun.dsc: bind O1MultiBootMenuLib + O1BootOptionsLib + build O1AndroidBoot.inf + set timeout=0 (our menu handles 5s countdown)
dsc = root / 'Platforms/Xiaomi/dijunPkg/dijun.dsc'
txt = dsc.read_text(encoding='utf-8')
if 'O1MultiBootMenuLib' not in txt:
    lib_anchor = '  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf\n'
    lib_add = (
        lib_anchor +
        '  DeviceBootManagerLib|O1Pkg/Library/O1MultiBootMenuLib/O1MultiBootMenuLib.inf\n'
        '  PlatformBootOptionsLib|O1Pkg/Library/O1BootOptionsLib/O1BootOptionsLib.inf\n'
    )
    assert lib_anchor in txt, 'dijun.dsc LibraryClasses anchor missing'
    txt = txt.replace(lib_anchor, lib_add, 1)

    comp_anchor = '  O1Pkg/Drivers/O1UfsDxe/O1UfsDxe.inf\n'
    comp_add = comp_anchor + '  O1Pkg/Applications/O1AndroidBoot/O1AndroidBoot.inf\n'
    assert comp_anchor in txt, 'dijun.dsc Components anchor missing'
    txt = txt.replace(comp_anchor, comp_add, 1)

    pcd_anchor = '  gO1PkgTokenSpaceGuid.PcdO1UsbOtgEnGpio7Bit|15\n'
    pcd_add = pcd_anchor + '\n  # Multi-boot menu handles its own 5s countdown\n  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0\n'
    assert pcd_anchor in txt, 'dijun.dsc PCD anchor missing'
    txt = txt.replace(pcd_anchor, pcd_add, 1)

    dsc.write_text(txt, encoding='utf-8')
    print('[OK] Patched dijun.dsc')

# 4b. dijun.dsc: move UEFI O1RamLogLib out of Linux console-ramoops (0xA0040000) into pmsg zone (0xA00C0000, 256 KiB)
txt = dsc.read_text(encoding='utf-8')
dsc_ram_changed = False
if 'PcdO1RamoopsConsoleBase|0xA0040000' in txt:
    txt = txt.replace('PcdO1RamoopsConsoleBase|0xA0040000', 'PcdO1RamoopsConsoleBase|0xA00C0000', 1)
    dsc_ram_changed = True
if 'PcdO1RamoopsConsoleSize|0x00080000' in txt:
    txt = txt.replace('PcdO1RamoopsConsoleSize|0x00080000', 'PcdO1RamoopsConsoleSize|0x00040000', 1)
    dsc_ram_changed = True
if dsc_ram_changed:
    dsc.write_text(txt, encoding='utf-8')
    print('[OK] Patched dijun.dsc (moved O1RamLogLib to 0xA00C0000/0x40000, freeing 0xA0040000 for Android console-ramoops)')

# 5. Extra.inc: include O1AndroidBoot.inf in FVMAIN
extra = root / 'Platforms/Xiaomi/dijunPkg/Include/Extra.inc'
txt = extra.read_text(encoding='utf-8')
if 'O1AndroidBoot.inf' not in txt:
    anchor = '  INF PcBdsPkg/MsBootPolicy/MsBootPolicy.inf\n'
    repl = anchor + '  INF O1Pkg/Applications/O1AndroidBoot/O1AndroidBoot.inf\n'
    assert anchor in txt, 'Extra.inc anchor missing'
    txt = txt.replace(anchor, repl, 1)
    extra.write_text(txt, encoding='utf-8')
    print('[OK] Patched Extra.inc')

# 6. BootManager.c: avoid Volume-Up KeyCallback hijacking our Multi-Boot Menu selection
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
    print('[OK] Patched BootManager.c (disabled Volume-Up BootManager hijack)')

# 7. O1GopDxe: cancel DPU Command Mode refresh timer cleanly on ExitBootServices & restore ABL RCH/Mixer on Android boot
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
    print('[OK] Patched O1GopDxe.c (restore original RCH/Mixer regs on Android direct boot)')

# 7b. O1UfsDxe: on Android direct boot (O1_SKIP_WIN_EBS_MAGIC), skip WindowsControllerHandoff so ABL UFS state is preserved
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
    print('[OK] Patched O1UfsDxe.c (preserve ABL UFS handoff on Android direct boot)')

gop_inf = root / 'Silicon/Xring/O1Pkg/Drivers/O1GopDxe/O1GopDxe.inf'
txt = gop_inf.read_text(encoding='utf-8')
if 'gEfiEventExitBootServicesGuid' not in txt:
    if '[Guids]' in txt:
        txt = txt.replace('[Guids]\n', '[Guids]\n  gEfiEventExitBootServicesGuid\n', 1)
    else:
        txt = txt.rstrip() + '\n\n[Guids]\n  gEfiEventExitBootServicesGuid\n'
    gop_inf.write_text(txt, encoding='utf-8')
    print('[OK] Patched O1GopDxe.inf')

# 8. build_dijun.sh: point ROOT to silicium_dijun_v7 and also export O1AndroidBoot.efi
bsh = root / 'build_dijun.sh'
txt = bsh.read_text(encoding='utf-8')
txt = txt.replace('ROOT=$HOME/silicium_dijun_v6', 'ROOT=$HOME/silicium_dijun_v7')
if 'O1AndroidBoot.efi' not in txt:
    txt = txt.replace(
        'EFI="$ROOT/Build/dijunPkg/DEBUG_CLANGDWARF/AARCH64/O1AcpiDxe.efi"',
        'EFI="$ROOT/Build/dijunPkg/DEBUG_CLANGDWARF/AARCH64/O1AcpiDxe.efi"\nANDEFI="$ROOT/Build/dijunPkg/DEBUG_CLANGDWARF/AARCH64/O1AndroidBoot.efi"'
    )
    txt = txt.replace(
        'cp "$EFI" "$OUT/O1AcpiDxe-dijun-${TAG}.efi"',
        'cp "$EFI" "$OUT/O1AcpiDxe-dijun-${TAG}.efi"\ncp "$ANDEFI" "$OUT/O1AndroidBoot-dijun-${TAG}.efi"'
    )
bsh.write_text(txt, encoding='utf-8')
print('[OK] Updated build_dijun.sh for v7')
PY

"$V7_TREE/build_dijun.sh" v7

mkdir -p /mnt/f/WOA/dijun_woa/src/uefi_v7/Platforms/Xiaomi /mnt/f/WOA/dijun_woa/src/uefi_v7/Silicon/Xring
cp -a "$V7_TREE/Platforms/Xiaomi/dijunPkg" /mnt/f/WOA/dijun_woa/src/uefi_v7/Platforms/Xiaomi/
cp -a "$V7_TREE/Silicon/Xring/O1Pkg" /mnt/f/WOA/dijun_woa/src/uefi_v7/Silicon/Xring/
"""


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> None:
    p = subprocess.run(["wsl", "-e", "bash", "-lc", WSL_SCRIPT])
    if p.returncode != 0:
        raise SystemExit(p.returncode)
    out = Path(r"F:\WOA\dijun_woa\out")
    img = out / "Mu-dijun-v7.img"
    fd = out / "SILICIUM_UEFI-dijun-v7.fd"
    acpi_efi = out / "O1AcpiDxe-dijun-v7.efi"
    and_efi = out / "O1AndroidBoot-dijun-v7.efi"
    for f in (img, fd, acpi_efi, and_efi):
        assert f.is_file(), f"Missing output artifact: {f}"
    assert img.stat().st_size == 4202496, f"Unexpected img size: {img.stat().st_size}"
    acpi_bytes = acpi_efi.read_bytes()
    assert b"XRNG3910" in acpi_bytes and b"XRNG6639" in acpi_bytes, "ACPI HIDs missing"
    and_bytes = and_efi.read_bytes()
    assert b"VNDRBOOT" in and_bytes and b"#BOOTCONFIG" in and_bytes, "O1AndroidBoot markers missing"
    print(f"[OK] Mu-dijun-v7.img         ({img.stat().st_size} B) sha256={sha256_file(img)}")
    print(f"[OK] SILICIUM_UEFI-dijun-v7.fd ({fd.stat().st_size} B) sha256={sha256_file(fd)}")
    print(f"[OK] O1AcpiDxe-dijun-v7.efi  ({acpi_efi.stat().st_size} B) sha256={sha256_file(acpi_efi)}")
    print(f"[OK] O1AndroidBoot-dijun-v7.efi ({and_efi.stat().st_size} B) sha256={sha256_file(and_efi)}")


if __name__ == "__main__":
    main()
