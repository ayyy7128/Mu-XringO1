#!/system/bin/sh
# O1 ESP Android Boot Sync (v2.4)
# 自动识别当前安卓槽位与 ESP 分区，将有效 Android boot_<slot> 同步到 ESP:\EFI\Android\boot.img
# 支持 --if-changed：每次开机校验当前启动槽 boot 与 ESP 备份是否一致，不一致则自动替换，一致则零写入退出。

set -u

TARGET_SLOT=""
CUSTOM_ESP=""
CUSTOM_BOOT=""
IF_CHANGED=0
MNT_DIR="/data/local/tmp/o1_esp_sync_mnt"
STATUS_FILE="/data/adb/o1_boot_sync_last.txt"
MOUNTED_BY_US=0

log() { printf '[O1-ESP-SYNC] %s\n' "$*"; }
err() { printf '[O1-ESP-SYNC][ERR] %s\n' "$*" >&2; }

write_status() {
  # 记录最近一次同步/校验结果，供 WebUI 展示
  [ -n "$STATUS_FILE" ] || return 0
  SDIR="$(dirname "$STATUS_FILE")"
  [ -d "$SDIR" ] || mkdir -p "$SDIR" 2>/dev/null || return 0
  NOW="$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo '')"
  printf 'time=%s\naction=%s\nslot=%s\nsha256=%s\nmsg=%s\n' \
    "$NOW" "$1" "$2" "$3" "$4" > "$STATUS_FILE" 2>/dev/null || true
}

cleanup() {
  if [ "$MOUNTED_BY_US" -eq 1 ]; then
    sync 2>/dev/null || true
    umount "$MNT_DIR" 2>/dev/null || true
  fi
  rmdir "$MNT_DIR" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

usage() {
  echo "用法: $0 [--slot a|b] [--esp /dev/block/...] [--if-changed]"
  echo "  不带参数时自动识别当前槽位与 ESP 分区并强制同步 boot.img"
  echo "  --if-changed  先比对当前启动槽 boot 与 ESP 备份 SHA-256，一致则跳过，不一致则自动替换"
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
    --boot-dev)
      shift
      CUSTOM_BOOT="${1:-}"
      ;;
    --status-file)
      shift
      STATUS_FILE="${1:-}"
      ;;
    --if-changed|--auto)
      IF_CHANGED=1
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
    write_status "failed" "${SLOT:-unknown}" "" "无法识别当前槽位"
    exit 1
  fi
fi
log "目标安卓槽位: ${SLOT}"

# 2. 定位 boot_<slot> 块设备
BOOT_DEV=""
if [ -n "$CUSTOM_BOOT" ]; then
  BOOT_DEV="$CUSTOM_BOOT"
else
  for p in \
    "/dev/block/by-name/boot${SLOT}" \
    "/dev/block/bootdevice/by-name/boot${SLOT}" \
    /dev/block/platform/*/by-name/"boot${SLOT}" \
    /dev/block/platform/*/*/by-name/"boot${SLOT}"; do
    if [ -e "$p" ]; then
      BOOT_DEV="$p"
      break
    fi
  done
fi
if [ -z "$BOOT_DEV" ] || [ ! -e "$BOOT_DEV" ]; then
  err "未找到 boot${SLOT} 分区设备。"
  write_status "failed" "$SLOT" "" "未找到 boot${SLOT} 分区设备"
  exit 1
fi
BOOT_REAL="$(readlink -f "$BOOT_DEV" 2>/dev/null || echo "$BOOT_DEV")"
log "源分区: ${BOOT_DEV} -> ${BOOT_REAL}"

# 3. 校验 boot_<slot> 是否为合法 Android ARM64 内核（防止误将 UEFI 镜像覆盖到 ESP）
TMP_BASE="/data/local/tmp"
[ -d "$TMP_BASE" ] && [ -w "$TMP_BASE" ] || TMP_BASE="/tmp"
TMP_HDR="${TMP_BASE}/o1_boot_hdr_$$.bin"
dd if="$BOOT_DEV" of="$TMP_HDR" bs=4096 count=2 2>/dev/null
if [ ! -s "$TMP_HDR" ]; then
  rm -f "$TMP_HDR"
  err "读取 ${BOOT_DEV} 头部失败（需要 root 权限）。"
  write_status "failed" "$SLOT" "" "读取 boot${SLOT} 头部失败"
  exit 1
fi

MAGIC="$(dd if="$TMP_HDR" bs=1 count=8 2>/dev/null)"
ARMD="$(dd if="$TMP_HDR" bs=1 skip=4152 count=4 2>/dev/null)"
read_le32() {
  od -An -t u4 -j "$1" -N 4 "$TMP_HDR" 2>/dev/null | tr -d ' \n'
}
KERN_SZ="$(read_le32 8)"
HDR_VER="$(read_le32 40)"
rm -f "$TMP_HDR"

if [ "$MAGIC" != "ANDROID!" ] || [ -z "$HDR_VER" ] || [ "$HDR_VER" -lt 3 ] || [ -z "$KERN_SZ" ] || [ "$KERN_SZ" -lt 8388608 ] || [ "$ARMD" != "ARMd" ]; then
  if [ "$IF_CHANGED" -eq 1 ]; then
    log "当前槽位 boot${SLOT} 不是标准 Android 内核（疑似 UEFI 镜像，hdr_ver=${HDR_VER:-?}, kernel=${KERN_SZ:-?}），跳过自动替换并保留现有 ESP 备份。"
    write_status "skipped_uefi" "$SLOT" "" "当前槽 boot${SLOT} 为 UEFI，已保留现有 ESP 备份"
    exit 0
  fi
  if [ "$MAGIC" != "ANDROID!" ]; then
    err "源分区 ${BOOT_DEV} 不是有效的 ANDROID! 镜像，已中止以防破坏 ESP。"
  elif [ -z "$HDR_VER" ] || [ "$HDR_VER" -lt 3 ] || [ -z "$KERN_SZ" ] || [ "$KERN_SZ" -lt 8388608 ]; then
    err "源分区 ${BOOT_DEV} 疑似 UEFI 镜像而非 Android 内核 (hdr_ver=${HDR_VER:-?}, kernel_size=${KERN_SZ:-?})，已中止。"
  else
    err "源分区 ${BOOT_DEV} 缺少 ARM64 Image magic (ARMd)，已中止。"
  fi
  exit 1
fi
log "源镜像校验通过: ANDROID! v${HDR_VER}, kernel=${KERN_SZ} B, ARM64 OK"

SRC_SHA256="$(sha256sum "$BOOT_DEV" 2>/dev/null | awk '{print $1}')"
if [ -z "$SRC_SHA256" ]; then
  err "计算 ${BOOT_DEV} SHA-256 失败。"
  write_status "failed" "$SLOT" "" "计算 boot${SLOT} 校验和失败"
  exit 1
fi

# 4. 识别 ESP 分区（也支持直接传入已挂载目录路径便于离线测试）
ESP_IS_DIR=0
ESP_DEV=""
if [ -n "$CUSTOM_ESP" ]; then
  if [ -d "$CUSTOM_ESP" ]; then
    ESP_IS_DIR=1
    MNT_DIR="$CUSTOM_ESP"
    ESP_REAL="$CUSTOM_ESP"
  else
    ESP_DEV="$CUSTOM_ESP"
  fi
else
  for p in \
    /dev/block/by-name/esp \
    /dev/block/by-name/ESP \
    /dev/block/bootdevice/by-name/esp \
    /dev/block/bootdevice/by-name/ESP \
    /dev/block/platform/*/by-name/esp \
    /dev/block/platform/*/by-name/ESP; do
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

if [ "$ESP_IS_DIR" -eq 0 ]; then
  if [ -z "$ESP_DEV" ] || [ ! -e "$ESP_DEV" ]; then
    err "未找到 ESP 分区，请使用 --esp /dev/block/... 手动指定。"
    write_status "failed" "$SLOT" "" "未找到 ESP 分区"
    exit 1
  fi
  ESP_REAL="$(readlink -f "$ESP_DEV" 2>/dev/null || echo "$ESP_DEV")"
  log "目标 ESP: ${ESP_DEV} -> ${ESP_REAL}"
fi

mount_esp_mode() {
  MODE="$1"
  [ "$ESP_IS_DIR" -eq 1 ] && return 0
  if [ "$MOUNTED_BY_US" -eq 1 ]; then
    umount "$MNT_DIR" 2>/dev/null || true
    MOUNTED_BY_US=0
  fi
  EXISTING_MNT="$(awk -v d="$ESP_REAL" '$1 == d {print $2; exit}' /proc/mounts 2>/dev/null || true)"
  if [ -n "$EXISTING_MNT" ]; then
    MNT_DIR="$EXISTING_MNT"
    MOUNTED_BY_US=0
    log "复用已挂载 ESP 路径: ${MNT_DIR}"
    return 0
  fi
  mkdir -p "$MNT_DIR"
  if ! mount -t vfat -o "$MODE" "$ESP_REAL" "$MNT_DIR" 2>/dev/null; then
    if ! mount -o "$MODE" "$ESP_REAL" "$MNT_DIR" 2>/dev/null; then
      err "以 ${MODE} 挂载 ESP (${ESP_REAL}) 失败。"
      return 1
    fi
  fi
  MOUNTED_BY_US=1
  log "已挂载 ESP (${MODE}) 到: ${MNT_DIR}"
  return 0
}

# 5. --if-changed 模式：先以只读方式比对 ESP 备份，一致则零写入直接退出
if [ "$IF_CHANGED" -eq 1 ]; then
  if ! mount_esp_mode ro; then
    write_status "failed" "$SLOT" "" "挂载 ESP 只读失败"
    exit 1
  fi
  OUT_IMG="${MNT_DIR}/EFI/Android/boot.img"
  if [ -f "$OUT_IMG" ]; then
    ESP_SHA256="$(sha256sum "$OUT_IMG" 2>/dev/null | awk '{print $1}')"
    if [ -n "$ESP_SHA256" ] && [ "$ESP_SHA256" = "$SRC_SHA256" ]; then
      log "开机校验一致: ESP boot.img 与当前启动槽 boot${SLOT} 完全一致 (${SRC_SHA256})，无需替换。"
      write_status "unchanged" "$SLOT" "$SRC_SHA256" "开机校验一致：ESP boot.img 与 boot${SLOT} 一致"
      exit 0
    fi
    log "检测到 boot 变更: boot${SLOT} (${SRC_SHA256}) != ESP 备份 (${ESP_SHA256:-missing})，准备自动替换..."
  else
    log "ESP 中尚无 \\EFI\\Android\\boot.img，准备自动写入当前启动槽 boot${SLOT}..."
  fi
fi

# 6. 挂载 ESP 为读写并原子写入 \EFI\Android\boot.img
if ! mount_esp_mode rw; then
  write_status "failed" "$SLOT" "" "挂载 ESP 读写失败"
  exit 1
fi

OUT_DIR="${MNT_DIR}/EFI/Android"
OUT_TMP="${OUT_DIR}/.boot.img.tmp"
OUT_IMG="${OUT_DIR}/boot.img"

mkdir -p "$OUT_DIR" || { err "创建目录 ${OUT_DIR} 失败"; write_status "failed" "$SLOT" "" "创建 EFI/Android 目录失败"; exit 1; }
log "正在写入 ${OUT_IMG} ..."
if ! dd if="$BOOT_DEV" of="$OUT_TMP" bs=1048576 2>/dev/null; then
  rm -f "$OUT_TMP"
  err "写入 ${OUT_TMP} 失败（请检查 ESP 剩余空间）。"
  write_status "failed" "$SLOT" "" "写入 ESP 失败（请检查剩余空间）"
  exit 1
fi

TMP_MAGIC="$(dd if="$OUT_TMP" bs=1 count=8 2>/dev/null)"
TMP_SHA256="$(sha256sum "$OUT_TMP" 2>/dev/null | awk '{print $1}')"
if [ "$TMP_MAGIC" != "ANDROID!" ] || [ "$TMP_SHA256" != "$SRC_SHA256" ]; then
  rm -f "$OUT_TMP"
  err "写入后校验失败 (tmp=${TMP_SHA256:-?} != src=${SRC_SHA256})，已回滚。"
  write_status "failed" "$SLOT" "" "写入后 SHA-256 校验失败，已回滚"
  exit 1
fi

mv -f "$OUT_TMP" "$OUT_IMG"
sync

SIZE_B="$(wc -c < "$OUT_IMG" 2>/dev/null | tr -d ' ')"
if [ "$IF_CHANGED" -eq 1 ]; then
  write_status "updated" "$SLOT" "$TMP_SHA256" "开机检测到变更，已自动替换为 boot${SLOT}"
  log "自动替换成功! (boot${SLOT} -> ${OUT_IMG})"
else
  write_status "synced" "$SLOT" "$TMP_SHA256" "已手动同步 boot${SLOT} 到 ESP"
  log "同步成功!"
fi
log "  文件: ${OUT_IMG}"
log "  大小: ${SIZE_B} bytes"
log "  SHA256: ${TMP_SHA256:-N/A}"
exit 0
