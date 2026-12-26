#!/usr/bin/env python3
"""Xiaomi Pad 7S Pro (violin / O81A / XRING O1) UEFI build & packaging script.

Usage:
  python3 scripts/build_violin_uefi.py --silicium <path/to/Mu-Silicium> [--out <out_dir>]

Steps (executed in WSL on Windows, or directly on Linux):
  1. Overlay O1Pkg, violinPkg, BootShim, and violinPkg/AcpiTables/XrDsdtAml.c into Mu-Silicium
  2. Build BootShim with standard 64B ARM64 Linux Image header (REQUIRES_KERNEL_HEADER=1)
  3. Build violinPkg via EDK2 CLANGDWARF -> SILICIUM_UEFI.fd
  4. Pad BootShim to 4 KiB + FD and pack Android boot v4 image (Mu-violin-v1.img)
  5. Verify required/forbidden ACPI & multi-boot markers and SHA-256 digests
"""
from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

VERSION = "v80-os234-univ"
REPO_ROOT = Path(__file__).resolve().parents[1]

FD_BASE = "0x100000000"
FD_SIZE = "0x400000"
FD_BLOCKS = "0x400"
FD_SIZE_BYTES = 0x400000

# Markers verified inside compiled EFI binaries (prevents cross-board mixups)
FD_REQUIRED = (
    b"XRVL_V03", b"XRVL_F03", b"QCOM24A5",
    b"XRNG3653", b"XRNG0925", b"POG0", b"HAL0", b"BTN0", b"AUD0", b"RTCT",
)
FD_REQUIRED_UTF16 = ("Xiaomi Pad 7S Pro", "NT36536")
FD_FORBIDDEN = (b"XRNG9916", b"XRNG9917", b"XRJH" + b"_V78", b"PEN0")
FD_FORBIDDEN_UTF16 = ("Xiaomi Pad 7 Ultra",)
BDS_REQUIRED = (
    b"XIAOMI PAD 7S PRO - MULTI BOOT (BY AYYY)",
    b"1. WINDOWS 11 ARM64 (ESP)",
    b"2. ANDROID HYPEROS (AUTO SLOT)",
    b"3. ANDROID RECOVERY",
    b"4. LINUX",
    b"5. POWER OFF",
    b"LOADING ANDROID HYPEROS...",
    b"LOADING ANDROID RECOVERY...",
)
BDS_FORBIDDEN = (b"ANDROID DEBUG", b"WDT-PSTORE", b"VIEW PSTORE LOG", b"PSTORE LOG CAPTURED")


def to_posix_path(path: Path) -> str:
    p = path.resolve()
    if os.name == "nt":
        return f"/mnt/{p.drive.rstrip(':').lower()}" + p.as_posix().split(":", 1)[1]
    return p.as_posix()


def run_shell(script: str) -> None:
    cmd = ["wsl", "-e", "bash", "-lc", script] if os.name == "nt" else ["bash", "-lc", script]
    p = subprocess.run(cmd)
    if p.returncode != 0:
        raise SystemExit(f"Build failed with exit code {p.returncode}")


def build_script(ws_dir: Path, out_dir: Path) -> str:
    return f"""
set -euo pipefail
REPO='{to_posix_path(REPO_ROOT)}'
WS='{to_posix_path(ws_dir)}'
OUT='{to_posix_path(out_dir)}'
FD="$WS/Build/violinPkg/DEBUG_CLANGDWARF/FV/SILICIUM_UEFI.fd"
KERNEL="/tmp/violin-{VERSION}-kernel.bin"
IMG="/tmp/Mu-violin-{VERSION}.img"

echo "[1/6] Checking Mu-Silicium workspace and toolchain..."
[ -d "$WS/Mu_Basecore" ] || {{ echo "FATAL: missing $WS/Mu_Basecore" >&2; exit 1; }}
[ -x "$WS/Mu_Basecore/BaseTools/Source/C/bin/GenFv" ] || {{ echo "FATAL: BaseTools not compiled" >&2; exit 1; }}
command -v clang >/dev/null || {{ echo "FATAL: clang not found" >&2; exit 1; }}
grep -q O1_MULTIBOOT_DIRECT_MENU "$WS/Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c" || {{
  echo "FATAL: BootManager.c missing O1_MULTIBOOT_DIRECT_MENU patch" >&2; exit 1; }}
mkdir -p "$OUT"

echo "[2/6] Syncing O1Pkg / violinPkg / BootShim into Mu-Silicium..."
rm -rf "$WS/Silicon/Xring/O1Pkg" "$WS/Platforms/Xiaomi/violinPkg"
mkdir -p "$WS/Silicon/Xring" "$WS/Platforms/Xiaomi"
cp -a "$REPO/Silicon/Xring/O1Pkg" "$WS/Silicon/Xring/"
cp -a "$REPO/Platforms/Xiaomi/violinPkg" "$WS/Platforms/Xiaomi/"
cp -f "$REPO/Platforms/Xiaomi/violinPkg/AcpiTables/XrDsdtAml.c" "$WS/Silicon/Xring/O1Pkg/Drivers/O1AcpiDxe/XrDsdtAml.c"
cp -f "$REPO/BootShim/BootShim.S" "$WS/BootShim/BootShim.S"
cp -f "$REPO/BootShim/Makefile" "$WS/BootShim/Makefile"

echo "[3/6] Building O1 BootShim (ARM64 Image header)..."
( cd "$WS/BootShim" && rm -f BootShim.elf BootShim.bin && \\
  make REQUIRES_KERNEL_HEADER=1 FD_BASE={FD_BASE} FD_SIZE={FD_SIZE} )
test -s "$WS/BootShim/BootShim.bin"

echo "[4/6] Building violinPkg UEFI (CLANGDWARF DEBUG)..."
if [ ! -f "$WS/Conf/target.txt" ]; then
  mkdir -p "$WS/Conf"
  cp -f "$WS/Mu_Basecore/BaseTools/Conf/target.template" "$WS/Conf/target.txt"
  cp -f "$WS/Mu_Basecore/BaseTools/Conf/build_rule.template" "$WS/Conf/build_rule.txt"
  cp -f "$WS/Mu_Basecore/BaseTools/Conf/tools_def.template" "$WS/Conf/tools_def.txt"
fi
cd "$WS"
export WORKSPACE="$WS"
export EDK_TOOLS_PATH="$WS/Mu_Basecore/BaseTools"
export PACKAGES_PATH="$WS:$WS/Mu_Basecore:$WS/Silicon/Xring:$WS/Silicon/Silicium:$WS/Common/Mu:$WS/Common/Mu_OEM_Sample:$WS/Platforms:$WS/Platforms/Xiaomi"
export PATH="$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/C/bin:$PATH"
export PYTHON_COMMAND=python3
export CLANG_BIN=/usr/bin/
export CLANG_HOST_BIN=/usr/bin/
build -p Platforms/Xiaomi/violinPkg/violin.dsc -a AARCH64 -t CLANGDWARF -b DEBUG \\
  -D ENABLE_SECUREBOOT=0 -D FD_BASE={FD_BASE} -D FD_SIZE={FD_SIZE} -D FD_BLOCKS={FD_BLOCKS} \\
  2>&1 | tee "$OUT/build-violin.log" | tail -40
test -f "$FD"

echo "[5/6] Packing Mu-violin-{VERSION}.img..."
EFI="$WS/Build/violinPkg/DEBUG_CLANGDWARF/AARCH64/O1AcpiDxe.efi"
ANDEFI="$WS/Build/violinPkg/DEBUG_CLANGDWARF/AARCH64/O1AndroidBoot.efi"
BDS="$WS/Build/violinPkg/DEBUG_CLANGDWARF/AARCH64/BdsDxe.efi"
test -f "$EFI" && test -f "$ANDEFI" && test -f "$BDS"
python3 - "$WS/BootShim/BootShim.bin" "$FD" "$KERNEL" <<'PY'
import sys
from pathlib import Path
shim, fd = (Path(p).read_bytes() for p in sys.argv[1:3])
out = Path(sys.argv[3])
assert shim[:2] == b"MZ" and shim[0x38:0x3c] == b"ARMd", "BootShim missing ARM64 Image header"
assert len(shim) <= 4096 and len(fd) == 0x400000
out.write_bytes(shim + bytes(4096 - len(shim)) + fd)
PY
python3 "$WS/Resources/Scripts/mkbootimg.py" --kernel "$KERNEL" -o "$IMG" --header_version 4
python3 - "$KERNEL" "$IMG" <<'PY'
import os, sys
kernel, image = sys.argv[1], sys.argv[2]
ks = os.path.getsize(kernel)
size = 4096 + ((ks + 4095) // 4096) * 4096
with open(image, "r+b") as f:
    f.truncate(size)
print(f"kernel={{ks}} image={{os.path.getsize(image)}} target={{size}}")
PY

echo "[6/6] Copying artifacts and SHA256SUMS..."
cp -f "$IMG" "$OUT/Mu-violin-{VERSION}.img"
cp -f "$FD" "$OUT/SILICIUM_UEFI-violin-{VERSION}.fd"
cp -f "$EFI" "$OUT/O1AcpiDxe-violin-{VERSION}.efi"
cp -f "$ANDEFI" "$OUT/O1AndroidBoot-violin-{VERSION}.efi"
cp -f "$BDS" "$OUT/BdsDxe-violin-{VERSION}.efi"
cp -f "$WS/BootShim/BootShim.bin" "$OUT/BootShim-violin.bin"
( cd "$OUT" && sha256sum "Mu-violin-{VERSION}.img" "SILICIUM_UEFI-violin-{VERSION}.fd" \\
  "O1AcpiDxe-violin-{VERSION}.efi" "O1AndroidBoot-violin-{VERSION}.efi" "BdsDxe-violin-{VERSION}.efi" \\
  "BootShim-violin.bin" > SHA256SUMS.txt && cat SHA256SUMS.txt )
rm -f "$KERNEL"
"""


def verify(out_dir: Path) -> None:
    img = out_dir / f"Mu-violin-{VERSION}.img"
    fd = out_dir / f"SILICIUM_UEFI-violin-{VERSION}.fd"
    efi = out_dir / f"O1AcpiDxe-violin-{VERSION}.efi"
    and_efi = out_dir / f"O1AndroidBoot-violin-{VERSION}.efi"
    bds = out_dir / f"BdsDxe-violin-{VERSION}.efi"
    shim = out_dir / "BootShim-violin.bin"
    for f in (img, fd, efi, and_efi, bds, shim):
        assert f.is_file(), f"Missing artifact {f}"

    fd_bytes = fd.read_bytes()
    assert len(fd_bytes) == FD_SIZE_BYTES, f"Bad FD size: {len(fd_bytes)}"
    shim_bytes = shim.read_bytes()
    assert 0 < len(shim_bytes) <= 4096, f"Bad BootShim size: {len(shim_bytes)}"
    assert shim_bytes[:2] == b"MZ" and shim_bytes[0x38:0x3C] == b"ARMd", "BootShim missing ARM64 Image header"
    expected_kernel = 4096 + FD_SIZE_BYTES
    expected_img = 4096 + ((expected_kernel + 4095) // 4096) * 4096
    assert img.stat().st_size == expected_img, f"Bad image size: {img.stat().st_size} != {expected_img}"
    img_bytes = img.read_bytes()
    assert img_bytes[:8] == b"ANDROID!", "Bad boot image magic"
    kernel_size = int.from_bytes(img_bytes[8:12], "little")
    assert kernel_size == expected_kernel, f"Bad kernel_size: {kernel_size} != {expected_kernel}"

    assert fd_bytes[0x28:0x2C] == b"_FVH", "FD missing FV header"
    efi_bytes = efi.read_bytes()
    for m in FD_REQUIRED:
        assert m in efi_bytes, f"O1AcpiDxe.efi missing {m!r}"
    for m in FD_FORBIDDEN:
        assert m not in efi_bytes, f"O1AcpiDxe.efi contains forbidden {m!r}"
    for m in FD_REQUIRED_UTF16:
        assert m.encode("utf-16le") in efi_bytes, f"O1AcpiDxe.efi missing UTF-16 {m!r}"
    for m in FD_FORBIDDEN_UTF16:
        assert m.encode("utf-16le") not in efi_bytes, f"O1AcpiDxe.efi contains forbidden UTF-16 {m!r}"

    bds_bytes = bds.read_bytes()
    for m in BDS_REQUIRED:
        assert m in bds_bytes, f"BdsDxe missing menu marker {m!r}"
    for m in BDS_FORBIDDEN:
        assert m not in bds_bytes, f"BdsDxe leaks debug marker {m!r}"

    and_bytes = and_efi.read_bytes()
    for m in (b"VNDRBOOT", b"#BOOTCONFIG", b"androidboot.slot_suffix"):
        assert m in and_bytes, f"O1AndroidBoot missing {m!r}"

    print(f"[VERIFIED] BootShim {len(shim_bytes)} B / FD {len(fd_bytes)} B / img {img.stat().st_size} B")
    for f in (img, fd, efi, and_efi, bds, shim):
        print(f"[VERIFIED] {f.name} ({f.stat().st_size} B) sha256={hashlib.sha256(f.read_bytes()).hexdigest()}")


def main() -> None:
    ap = argparse.ArgumentParser(description="Build Xiaomi Pad 7S Pro (violin) UEFI image")
    ap.add_argument(
        "--silicium",
        type=Path,
        default=Path(os.environ.get("SILICIUM_DIR", REPO_ROOT.parent / "Mu-Silicium")),
        help="Path to Project Silicium (Mu-Silicium) workspace",
    )
    ap.add_argument(
        "--out",
        type=Path,
        default=Path(os.environ.get("OUT_DIR", REPO_ROOT / "out" / "violin")),
        help="Output directory for built artifacts",
    )
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    run_shell(build_script(args.silicium, args.out))
    verify(args.out)


if __name__ == "__main__":
    main()
