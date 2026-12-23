#!/system/bin/sh
# O1 ESP Android Boot Sync
# 自动识别当前安卓槽位与 ESP 分区，将有效 Android boot_<slot> 同步到 ESP:\EFI\Android\boot.img

set -u

TARGET_SLOT=""
CUSTOM_ESP=""
MNT_DIR="/data/local/tmp/o1_esp_sync_mnt"
MOUNTED_BY_US=0

log() { echo "[O1-ESP-SYNC] $*"; }
err() { echo "[O1-ESP-SYNC][ERR] $*" >&2; }

cleanup() {
  if [ "$MOUNTED_BY_US" -eq 1 ]; then
    sync 2>/dev/null || true
    umount "$MNT_DIR" 2>/dev/null || true
  fi
  rmdir "$MNT_DIR" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

usage() {
  echo "用法: $0 [--slot a|b] [--esp /dev/block/...]"
  echo "  不带参数时自动识别当前槽位与 ESP 分区并同步 boot.img"
}

while [ $# -gt 0 ]; do
  case "$1" in
    --slot|-s)
      shift
      TARGET_SLOT="${1:-}"
      ;;
    --esp|-e)
      shift
      CUSTOM_ESP="${1:-}"
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      err "未知参数: $1"
      usage
      exit 1
      ;;
  esac
  shift
done

# 1. 识别当前槽位
if [ -n "$TARGET_SLOT" ]; then
  case "$TARGET_SLOT" in
    a|_a) SLOT="_a" ;;
    b|_b) SLOT="_b" ;;
    *) err "无效槽位: $TARGET_SLOT (仅支持 a 或 b)"; exit 1 ;;
  esac
else
  SLOT="$(getprop ro.boot.slot_suffix 2>/dev/null | tr -d '\r\n')"
  if [ -z "$SLOT" ] && [ -r /proc/cmdline ]; then
    SLOT="$(sed -n 's/.*androidboot\.slot_suffix=\([^ ]*\).*/\1/p' /proc/cmdline | head -n 1)"
  fi
  if [ "$SLOT" != "_a" ] && [ "$SLOT" != "_b" ]; then
    err "无法识别当前槽位 (ro.boot.slot_suffix='$SLOT')，请使用 --slot a 或 --slot b 手动指定。"
    exit 1
  fi
fi
log "目标安卓槽位: ${SLOT}"

# 2. 定位 boot_<slot> 块设备
BOOT_DEV=""
for p in   "/dev/block/by-name/boot${SLOT}"   "/dev/block/bootdevice/by-name/boot${SLOT}"   /dev/block/platform/*/by-name/"boot${SLOT}"   /dev/block/platform/*/*/by-name/"boot${SLOT}"; do
  if [ -e "$p" ]; then
    BOOT_DEV="$p"
    break
  fi
done
if [ -z "$BOOT_DEV" ]; then
  err "未找到 boot${SLOT} 分区设备。"
  exit 1
fi
BOOT_REAL="$(readlink -f "$BOOT_DEV" 2>/dev/null || echo "$BOOT_DEV")"
log "源分区: ${BOOT_DEV} -> ${BOOT_REAL}"

# 3. 校验 boot_<slot> 是否为合法 Android ARM64 内核（防止误将 UEFI 镜像覆盖到 ESP）
TMP_HDR="/data/local/tmp/o1_boot_hdr.bin"
dd if="$BOOT_DEV" of="$TMP_HDR" bs=4096 count=2 2>/dev/null
if [ ! -s "$TMP_HDR" ]; then
  rm -f "$TMP_HDR"
  err "读取 ${BOOT_DEV} 头部失败（需要 root 权限）。"
  exit 1
fi

MAGIC="$(dd if="$TMP_HDR" bs=1 count=8 2>/dev/null)"
ARMD="$(dd if="$TMP_HDR" bs=1 skip=4152 count=4 2>/dev/null)"
# 读取 little-endian uint32 的通用纯 shell/od 方法
read_le32() {
  od -An -t u4 -j "$1" -N 4 "$TMP_HDR" 2>/dev/null | tr -d ' \n'
}
KERN_SZ="$(read_le32 8)"
HDR_VER="$(read_le32 40)"
rm -f "$TMP_HDR"

if [ "$MAGIC" != "ANDROID!" ]; then
  err "源分区 ${BOOT_DEV} 不是有效的 ANDROID! 镜像，已中止以防破坏 ESP。"
  exit 1
fi
if [ -z "$HDR_VER" ] || [ "$HDR_VER" -lt 3 ] || [ -z "$KERN_SZ" ] || [ "$KERN_SZ" -lt 8388608 ]; then
  err "源分区 ${BOOT_DEV} 疑似 UEFI 镜像而非 Android 内核 (hdr_ver=${HDR_VER:-?}, kernel_size=${KERN_SZ:-?})，已中止。"
  exit 1
fi
if [ "$ARMD" != "ARMd" ]; then
  err "源分区 ${BOOT_DEV} 缺少 ARM64 Image magic (ARMd)，已中止。"
  exit 1
fi
log "源镜像校验通过: ANDROID! v${HDR_VER}, kernel=${KERN_SZ} B, ARM64 OK"

# 4. 识别 ESP 分区
ESP_DEV=""
if [ -n "$CUSTOM_ESP" ]; then
  ESP_DEV="$CUSTOM_ESP"
else
  for p in     /dev/block/by-name/esp     /dev/block/by-name/ESP     /dev/block/bootdevice/by-name/esp     /dev/block/bootdevice/by-name/ESP     /dev/block/platform/*/by-name/esp     /dev/block/platform/*/by-name/ESP; do
    if [ -e "$p" ]; then
      ESP_DEV="$p"
      break
    fi
  done
  if [ -z "$ESP_DEV" ] && command -v blkid >/dev/null 2>&1; then
    for dev in /dev/block/sd*; do
      [ -b "$dev" ] || continue
      INFO="$(blkid "$dev" 2>/dev/null || true)"
      echo "$INFO" | grep -qiE 'PARTLABEL="(esp|efi|efi system partition)"|LABEL="(esp|efi)"' && {
        ESP_DEV="$dev"
        break
      }
    done
  fi
fi

if [ -z "$ESP_DEV" ] || [ ! -e "$ESP_DEV" ]; then
  err "未找到 ESP 分区，请使用 --esp /dev/block/... 手动指定。"
  exit 1
fi
ESP_REAL="$(readlink -f "$ESP_DEV" 2>/dev/null || echo "$ESP_DEV")"
log "目标 ESP: ${ESP_DEV} -> ${ESP_REAL}"

# 5. 挂载 ESP（若已挂载则复用，否则挂载到临时目录）
EXISTING_MNT="$(awk -v d="$ESP_REAL" '$1 == d {print $2; exit}' /proc/mounts 2>/dev/null || true)"
if [ -n "$EXISTING_MNT" ]; then
  MNT_DIR="$EXISTING_MNT"
  MOUNTED_BY_US=0
  log "复用已挂载 ESP 路径: ${MNT_DIR}"
else
  mkdir -p "$MNT_DIR"
  if ! mount -t vfat -o rw "$ESP_REAL" "$MNT_DIR" 2>/dev/null; then
    if ! mount -o rw "$ESP_REAL" "$MNT_DIR" 2>/dev/null; then
      err "挂载 ESP (${ESP_REAL}) 失败。"
      exit 1
    fi
  fi
  MOUNTED_BY_US=1
  log "已挂载 ESP 到: ${MNT_DIR}"
fi

# 6. 原子写入 \EFI\Androidoot.img
OUT_DIR="${MNT_DIR}/EFI/Android"
OUT_TMP="${OUT_DIR}/.boot.img.tmp"
OUT_IMG="${OUT_DIR}/boot.img"

mkdir -p "$OUT_DIR" || { err "创建目录 ${OUT_DIR} 失败"; exit 1; }
log "正在写入 ${OUT_IMG} ..."
if ! dd if="$BOOT_DEV" of="$OUT_TMP" bs=1048576 2>/dev/null; then
  rm -f "$OUT_TMP"
  err "写入 ${OUT_TMP} 失败（请检查 ESP 剩余空间）。"
  exit 1
fi

TMP_MAGIC="$(dd if="$OUT_TMP" bs=1 count=8 2>/dev/null)"
if [ "$TMP_MAGIC" != "ANDROID!" ]; then
  rm -f "$OUT_TMP"
  err "写入后校验失败，已回滚。"
  exit 1
fi

mv -f "$OUT_TMP" "$OUT_IMG"
sync

SIZE_B="$(wc -c < "$OUT_IMG" 2>/dev/null | tr -d ' ')"
SHA256="$(sha256sum "$OUT_IMG" 2>/dev/null | awk '{print $1}')"
log "同步成功!"
log "  文件: ${OUT_IMG}"
log "  大小: ${SIZE_B} bytes"
log "  SHA256: ${SHA256:-N/A}"
exit 0
