#!/system/bin/sh
# O1 ESP Firmware & Status Helper (pure POSIX sh, zero external dependencies)
# 配合 Windows 端 O1DriverUpdater 与 UEFI 菜单使用：
#   - status      : 输出设备、槽位、ESP Boot 同步状态、默认启动系统与待提取固件请求 JSON（供 WebUI 读取）
#   - extract     : 读取 ESP:\O1Firmware\request.list（| 分隔），按严格白名单只读提取本机原厂固件到 ESP:\O1Firmware\files\ 并生成 SHA-256 清单
#   - has-request : 若 ESP:\O1Firmware\request.list 存在返回 0，否则返回 1
#   - clear       : 清理 ESP:\O1Firmware\request.{json,list}
#   - get-default : 读取 ESP:\EFI\O1Boot\default.txt 当前默认系统
#   - set-default : 将默认系统 (win11|hyperos|linux|macos) 原子写入 ESP:\EFI\O1Boot\default.txt 并回读校验

set -u

CMD="${1:-status}"
[ $# -gt 0 ] && shift

CUSTOM_ESP=""
CUSTOM_MNT=""
CUSTOM_DEV=""
TARGET_OS=""
MNT_DIR="/data/local/tmp/o1_esp_fw_mnt"
MOUNTED_BY_US=0

log() { echo "[O1-FW-SYNC] $*"; }
err() { echo "[O1-FW-SYNC][ERR] $*" >&2; }

cleanup() {
  if [ "$MOUNTED_BY_US" -eq 1 ]; then
    sync 2>/dev/null || true
    umount "$MNT_DIR" 2>/dev/null || true
    rmdir "$MNT_DIR" 2>/dev/null || true
  fi
}
trap cleanup EXIT INT TERM

while [ $# -gt 0 ]; do
  case "$1" in
    --esp|-e)
      shift
      CUSTOM_ESP="${1:-}"
      ;;
    --mnt|-m)
      shift
      CUSTOM_MNT="${1:-}"
      ;;
    --device|-d)
      shift
      CUSTOM_DEV="${1:-}"
      ;;
    -h|--help)
      echo "用法: $0 [status|extract|has-request|clear|get-default|set-default <os>] [--esp /dev/block/...] [--mnt /path]"
      exit 0
      ;;
    *)
      if [ "$CMD" = "set-default" ] && [ -z "$TARGET_OS" ]; then
        TARGET_OS="$1"
      else
        err "未知参数: $1"
        exit 1
      fi
      ;;
  esac
  shift
done

json_esc() {
  printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/\t/\\t/g' | tr -d '\r\n'
}

find_esp_dev() {
  if [ -n "$CUSTOM_ESP" ]; then
    [ -e "$CUSTOM_ESP" ] && { echo "$CUSTOM_ESP"; return 0; }
    return 1
  fi
  for p in \
    /dev/block/by-name/esp \
    /dev/block/by-name/ESP \
    /dev/block/bootdevice/by-name/esp \
    /dev/block/bootdevice/by-name/ESP \
    /dev/block/platform/*/by-name/esp \
    /dev/block/platform/*/by-name/ESP; do
    if [ -e "$p" ]; then
      echo "$p"
      return 0
    fi
  done
  if command -v blkid >/dev/null 2>&1; then
    for dev in /dev/block/sd*; do
      [ -b "$dev" ] || continue
      INFO="$(blkid "$dev" 2>/dev/null || true)"
      echo "$INFO" | grep -qiE 'PARTLABEL="(esp|efi|efi system partition)"|LABEL="(esp|efi)"' && {
        echo "$dev"
        return 0
      }
    done
  fi
  return 1
}

mount_esp() {
  RW_MODE="${1:-ro}"
  if [ -n "$CUSTOM_MNT" ]; then
    MNT_DIR="$CUSTOM_MNT"
    MOUNTED_BY_US=0
    [ -d "$MNT_DIR" ] || return 1
    return 0
  fi
  ESP_DEV="$(find_esp_dev)" || return 1
  ESP_REAL="$(readlink -f "$ESP_DEV" 2>/dev/null || echo "$ESP_DEV")"
  EXISTING_MNT="$(awk -v d="$ESP_REAL" '$1 == d {print $2; exit}' /proc/mounts 2>/dev/null || true)"
  if [ -n "$EXISTING_MNT" ]; then
    MNT_DIR="$EXISTING_MNT"
    MOUNTED_BY_US=0
    return 0
  fi
  mkdir -p "$MNT_DIR"
  if ! mount -t vfat -o "$RW_MODE" "$ESP_REAL" "$MNT_DIR" 2>/dev/null; then
    if ! mount -o "$RW_MODE" "$ESP_REAL" "$MNT_DIR" 2>/dev/null; then
      return 1
    fi
  fi
  MOUNTED_BY_US=1
  return 0
}

is_allowed_android_path() {
  P="$1"
  [ -z "$P" ] && return 1
  case "$P" in
    /vendor/firmware/*|/odm/firmware/*|/mnt/vendor/nvdata/*|/mnt/vendor/persist/*|/system/vendor/firmware/*) ;;
    *) return 1 ;;
  esac
  case "$P" in
    *..*|*';'*|*'&'*|*'|'*|*'$'*|*'`'*|*"'"*|*'"'*|*"\\"*|*'('*|*')'*|*'<'*|*'>'*|*' '*) return 1 ;;
  esac
  return 0
}

is_allowed_win_dest() {
  D="$1"
  [ -z "$D" ] && return 1
  case "$D" in
    Windows/System32/drivers/*|Windows/O1Drivers/*) ;;
    *) return 1 ;;
  esac
  case "$D" in
    /*|*:*|*/|*..*|*';'*|*'&'*|*'|'*|*'$'*|*'`'*|*"'"*|*'"'*|*"\\"*|*'('*|*')'*|*'<'*|*'>'*) return 1 ;;
  esac
  BASE="$(basename "$D" | tr 'A-Z' 'a-z')"
  [ "$BASE" = "storufs.sys" ] && return 1
  return 0
}

get_active_slot() {
  S="$(getprop ro.boot.slot_suffix 2>/dev/null | tr -d '\r\n')"
  if [ -z "$S" ] && [ -r /proc/cmdline ]; then
    S="$(sed -n 's/.*androidboot\.slot_suffix=\([^ ]*\).*/\1/p' /proc/cmdline | head -n 1)"
  fi
  echo "$S"
}

find_boot_dev() {
  SL="$1"
  for p in \
    "/dev/block/by-name/boot${SL}" \
    "/dev/block/bootdevice/by-name/boot${SL}" \
    /dev/block/platform/*/by-name/"boot${SL}" \
    /dev/block/platform/*/*/by-name/"boot${SL}"; do
    if [ -e "$p" ]; then
      echo "$p"
      return 0
    fi
  done
  return 1
}

read_le32_file() {
  od -An -t u4 -j "$2" -N 4 "$1" 2>/dev/null | tr -d ' \n'
}

get_device_code_fw() {
  if [ -n "$CUSTOM_DEV" ]; then
    echo "$CUSTOM_DEV"
  else
    getprop ro.product.device 2>/dev/null | tr -d '\r\n '
  fi
}

normalize_default_os() {
  RAW="$(printf '%s' "${1:-}" | tr 'A-Z' 'a-z' | tr -d ' \t\r\n')"
  case "$RAW" in
    win11|windows) echo "win11" ;;
    hyperos|android) echo "hyperos" ;;
    linux) echo "linux" ;;
    macos|darwin) echo "macos" ;;
    *) echo "" ;;
  esac
}

is_os_supported_for_device() {
  OS_TOK="$1"
  DEV="$2"
  case "$OS_TOK" in
    win11|hyperos|macos) return 0 ;;
    linux)
      [ "$DEV" = "jinghu" ] && return 0
      return 1
      ;;
    *) return 1 ;;
  esac
}

supported_os_json() {
  case "$1" in
    jinghu) echo '["win11","hyperos","linux","macos"]' ;;
    *)      echo '["win11","hyperos","macos"]' ;;
  esac
}

read_default_os_from_mnt() {
  CFG="${MNT_DIR}/EFI/O1Boot/default.txt"
  DEV="$1"
  DEFAULT_OS="win11"
  DEFAULT_OS_CUSTOM=0
  if [ -f "$CFG" ]; then
    RAW_TOK="$(head -n 1 "$CFG" 2>/dev/null || true)"
    NORM="$(normalize_default_os "$RAW_TOK")"
    if [ -n "$NORM" ] && is_os_supported_for_device "$NORM" "$DEV"; then
      DEFAULT_OS="$NORM"
      DEFAULT_OS_CUSTOM=1
    fi
  fi
}

cmd_status() {
  DEV_CODE="$(get_device_code_fw)"
  DEV_MODEL="$(getprop ro.product.model 2>/dev/null | tr -d '\r\n')"
  SLOT="$(get_active_slot)"
  ESP_FOUND=0
  ESP_NODE=""
  BOOT_STATE="unknown"
  BOOT_MSG=""
  ESP_BOOT_SHA=""
  ACTIVE_BOOT_SHA=""
  ACTIVE_IS_ANDROID=0
  DEFAULT_OS="win11"
  DEFAULT_OS_CUSTOM=0
  SUP_OS_JSON="$(supported_os_json "$DEV_CODE")"

  if [ -n "$CUSTOM_MNT" ]; then
    ESP_FOUND=1
    ESP_NODE="$CUSTOM_MNT"
    mount_esp ro || ESP_FOUND=0
  else
    if ESP_NODE="$(find_esp_dev)"; then
      ESP_NODE="$(readlink -f "$ESP_NODE" 2>/dev/null || echo "$ESP_NODE")"
      if mount_esp ro; then
        ESP_FOUND=1
      fi
    fi
  fi

  if [ "$SLOT" = "_a" ] || [ "$SLOT" = "_b" ]; then
    if BDEV="$(find_boot_dev "$SLOT")"; then
      TMP_HDR="/data/local/tmp/o1_st_hdr.bin"
      dd if="$BDEV" of="$TMP_HDR" bs=4096 count=2 2>/dev/null || true
      if [ -s "$TMP_HDR" ]; then
        MAGIC="$(dd if="$TMP_HDR" bs=1 count=8 2>/dev/null || true)"
        ARMD="$(dd if="$TMP_HDR" bs=1 skip=4152 count=4 2>/dev/null || true)"
        KSZ="$(read_le32_file "$TMP_HDR" 8)"
        HVER="$(read_le32_file "$TMP_HDR" 40)"
        if [ "$MAGIC" = "ANDROID!" ] && [ "$ARMD" = "ARMd" ] && [ -n "$HVER" ] && [ "$HVER" -ge 3 ] && [ -n "$KSZ" ] && [ "$KSZ" -ge 8388608 ]; then
          ACTIVE_IS_ANDROID=1
          ACTIVE_BOOT_SHA="$(sha256sum "$BDEV" 2>/dev/null | awk '{print $1}')"
        fi
      fi
      rm -f "$TMP_HDR"
    fi
  fi

  REQ_JSON="null"
  DONE_JSON="null"
  if [ "$ESP_FOUND" -eq 1 ]; then
    ESP_IMG="${MNT_DIR}/EFI/Android/boot.img"
    if [ -f "$ESP_IMG" ]; then
      ESP_BOOT_SHA="$(sha256sum "$ESP_IMG" 2>/dev/null | awk '{print $1}')"
      if [ "$ACTIVE_IS_ANDROID" -eq 1 ]; then
        if [ -n "$ACTIVE_BOOT_SHA" ] && [ "$ESP_BOOT_SHA" = "$ACTIVE_BOOT_SHA" ]; then
          BOOT_STATE="synced"
          BOOT_MSG="ESP boot.img 与当前活动槽 boot${SLOT} 完全一致"
        else
          BOOT_STATE="outdated"
          BOOT_MSG="ESP boot.img 与当前活动槽 boot${SLOT} 不一致，建议立即同步"
        fi
      else
        BOOT_STATE="uefi_slot"
        BOOT_MSG="当前槽位 boot${SLOT} 为 UEFI，已保留现有 ESP boot.img"
      fi
    else
      BOOT_STATE="missing"
      BOOT_MSG="ESP 中尚未找到 \\EFI\\Android\\boot.img"
    fi

    if [ -f "${MNT_DIR}/O1Firmware/request.json" ]; then
      REQ_JSON="$(cat "${MNT_DIR}/O1Firmware/request.json" 2>/dev/null || echo null)"
      [ -z "$REQ_JSON" ] && REQ_JSON="null"
    fi
    if [ -f "${MNT_DIR}/O1Firmware/done.json" ]; then
      DONE_JSON="$(cat "${MNT_DIR}/O1Firmware/done.json" 2>/dev/null || echo null)"
      [ -z "$DONE_JSON" ] && DONE_JSON="null"
    fi
    read_default_os_from_mnt "$DEV_CODE"
  else
    BOOT_STATE="no_esp"
    BOOT_MSG="未检测到可挂载的 ESP 分区"
  fi

  AUTO_SYNC_TIME=""
  AUTO_SYNC_MSG=""
  if [ -f "/data/adb/o1_boot_sync_last.txt" ]; then
    AUTO_SYNC_TIME="$(sed -n 's/^time=//p' /data/adb/o1_boot_sync_last.txt 2>/dev/null | head -n 1 | tr -d '\r\n')"
    AUTO_SYNC_MSG="$(sed -n 's/^msg=//p' /data/adb/o1_boot_sync_last.txt 2>/dev/null | head -n 1 | tr -d '\r\n')"
  fi

  printf '{"device":"%s","model":"%s","slot":"%s","esp_found":%s,"esp_dev":"%s","boot_state":"%s","boot_msg":"%s","active_is_android":%s,"active_boot_sha256":"%s","esp_boot_sha256":"%s","auto_sync_time":"%s","auto_sync_msg":"%s","default_os":"%s","default_os_custom":%s,"supported_os":%s,"request":%s,"done":%s}\n' \
    "$(json_esc "$DEV_CODE")" \
    "$(json_esc "$DEV_MODEL")" \
    "$(json_esc "$SLOT")" \
    "$([ "$ESP_FOUND" -eq 1 ] && echo true || echo false)" \
    "$(json_esc "$ESP_NODE")" \
    "$(json_esc "$BOOT_STATE")" \
    "$(json_esc "$BOOT_MSG")" \
    "$([ "$ACTIVE_IS_ANDROID" -eq 1 ] && echo true || echo false)" \
    "$(json_esc "$ACTIVE_BOOT_SHA")" \
    "$(json_esc "$ESP_BOOT_SHA")" \
    "$(json_esc "$AUTO_SYNC_TIME")" \
    "$(json_esc "$AUTO_SYNC_MSG")" \
    "$(json_esc "$DEFAULT_OS")" \
    "$([ "$DEFAULT_OS_CUSTOM" -eq 1 ] && echo true || echo false)" \
    "$SUP_OS_JSON" \
    "$REQ_JSON" \
    "$DONE_JSON"
}

cmd_get_default() {
  DEV_CODE="$(get_device_code_fw)"
  if ! mount_esp ro; then
    err "无法挂载 ESP 分区"
    exit 1
  fi
  read_default_os_from_mnt "$DEV_CODE"
  echo "$DEFAULT_OS"
  exit 0
}

cmd_set_default() {
  DEV_CODE="$(get_device_code_fw)"
  NORM="$(normalize_default_os "$TARGET_OS")"
  if [ -z "$NORM" ]; then
    err "无效默认系统: '${TARGET_OS}'（支持: win11 / hyperos / linux / macos）"
    exit 1
  fi
  if ! is_os_supported_for_device "$NORM" "$DEV_CODE"; then
    err "当前机型 '${DEV_CODE:-unknown}' 不支持将 '${NORM}' 设为默认启动系统。"
    exit 1
  fi
  if ! mount_esp rw; then
    err "无法读写挂载 ESP 分区"
    exit 1
  fi
  CFG_DIR="${MNT_DIR}/EFI/O1Boot"
  CFG_TMP="${CFG_DIR}/.default.txt.tmp"
  CFG_FILE="${CFG_DIR}/default.txt"
  mkdir -p "$CFG_DIR" || { err "创建目录失败: $CFG_DIR"; exit 1; }
  printf '%s\n' "$NORM" > "$CFG_TMP" || { rm -f "$CFG_TMP"; err "写入失败: $CFG_TMP"; exit 1; }
  mv -f "$CFG_TMP" "$CFG_FILE" || { rm -f "$CFG_TMP"; err "替换失败: $CFG_FILE"; exit 1; }
  sync
  RB="$(head -n 1 "$CFG_FILE" 2>/dev/null | tr -d ' \t\r\n')"
  if [ "$RB" != "$NORM" ]; then
    err "回读校验失败：期望 '${NORM}' 实际 '${RB}'"
    exit 1
  fi
  log "✓ 已将 UEFI 默认启动系统设为: ${NORM} (ESP:\\EFI\\O1Boot\\default.txt)"
  exit 0
}

cmd_has_request() {
  mount_esp ro || exit 1
  [ -s "${MNT_DIR}/O1Firmware/request.list" ] && exit 0
  exit 1
}

cmd_clear() {
  mount_esp rw || { err "无法读写挂载 ESP"; exit 1; }
  rm -f "${MNT_DIR}/O1Firmware/request.json" "${MNT_DIR}/O1Firmware/request.list"
  sync
  log "已清理 ESP:\\O1Firmware\\ 下的待处理请求。"
}

cmd_extract() {
  mount_esp rw || { err "无法读写挂载 ESP 分区"; exit 1; }
  FW_ROOT="${MNT_DIR}/O1Firmware"
  REQ_LIST="${FW_ROOT}/request.list"
  if [ ! -s "$REQ_LIST" ]; then
    err "未在 ESP:\\O1Firmware\\request.list 找到固件提取请求。请先在 Windows 端运行「O1 驱动更新工具」发起请求。"
    exit 2
  fi

  FILES_ROOT="${FW_ROOT}/files"
  mkdir -p "$FILES_ROOT" || { err "创建目录失败: $FILES_ROOT"; exit 1; }
  DONE_LIST="${FW_ROOT}/done.list"
  DONE_JSON="${FW_ROOT}/done.json"
  TMP_LIST="${FW_ROOT}/.done.list.tmp"
  TMP_JSON="${FW_ROOT}/.done.json.tmp"
  printf '# o1_firmware_done_v1\n' > "$TMP_LIST"

  DEV_CODE="$(getprop ro.product.device 2>/dev/null | tr -d '\r\n')"
  NOW_STR="$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo '')"
  OK_CNT=0
  MISS_CNT=0
  REJ_CNT=0
  ITEMS_JSON=""

  while IFS='|' read -r FID ASRC AGLOBS WDEST OPT _REST; do
    # 去掉可能的 CR
    FID="$(printf '%s' "$FID" | tr -d '\r')"
    ASRC="$(printf '%s' "$ASRC" | tr -d '\r')"
    AGLOBS="$(printf '%s' "$AGLOBS" | tr -d '\r')"
    WDEST="$(printf '%s' "$WDEST" | tr -d '\r')"
    OPT="$(printf '%s' "$OPT" | tr -d '\r')"

    [ -z "$FID" ] && continue
    case "$FID" in \#*) continue ;; esac

    if ! is_allowed_win_dest "$WDEST"; then
      err "安全拦截：非法目标路径 win_dest=${WDEST}"
      REJ_CNT=$((REJ_CNT + 1))
      printf '%s|REJECTED|%s|%s|0|\n' "$FID" "$ASRC" "$WDEST" >> "$TMP_LIST"
      ENTRY="{\"id\":\"$(json_esc "$FID")\",\"status\":\"REJECTED\",\"android_src\":\"$(json_esc "$ASRC")\",\"win_dest\":\"$(json_esc "$WDEST")\",\"bytes\":0,\"sha256\":\"\"}"
      ITEMS_JSON="${ITEMS_JSON}${ITEMS_JSON:+,}${ENTRY}"
      continue
    fi

    FOUND_SRC=""
    if [ -n "$ASRC" ]; then
      if is_allowed_android_path "$ASRC"; then
        if [ -f "$ASRC" ] && [ -r "$ASRC" ]; then
          FOUND_SRC="$ASRC"
        fi
      else
        err "安全拦截：非法来源路径 android_src=${ASRC}"
        REJ_CNT=$((REJ_CNT + 1))
        printf '%s|REJECTED|%s|%s|0|\n' "$FID" "$ASRC" "$WDEST" >> "$TMP_LIST"
        ENTRY="{\"id\":\"$(json_esc "$FID")\",\"status\":\"REJECTED\",\"android_src\":\"$(json_esc "$ASRC")\",\"win_dest\":\"$(json_esc "$WDEST")\",\"bytes\":0,\"sha256\":\"\"}"
        ITEMS_JSON="${ITEMS_JSON}${ITEMS_JSON:+,}${ENTRY}"
        continue
      fi
    fi

    if [ -z "$FOUND_SRC" ] && [ -n "$AGLOBS" ]; then
      OLD_IFS="$IFS"
      IFS=','
      for GPAT in $AGLOBS; do
        [ -z "$GPAT" ] && continue
        if ! is_allowed_android_path "$GPAT"; then
          err "跳过非法 glob: $GPAT"
          continue
        fi
        # shellcheck disable=SC2086
        for CAND in $GPAT; do
          if [ -f "$CAND" ] && [ -r "$CAND" ]; then
            FOUND_SRC="$CAND"
            break
          fi
        done
        [ -n "$FOUND_SRC" ] && break
      done
      IFS="$OLD_IFS"
    fi

    if [ -z "$FOUND_SRC" ]; then
      MISS_CNT=$((MISS_CNT + 1))
      log "⚠ 未找到本机固件 [${FID}]: ${ASRC:-$AGLOBS}"
      printf '%s|MISSING|%s|%s|0|\n' "$FID" "${ASRC:-$AGLOBS}" "$WDEST" >> "$TMP_LIST"
      ENTRY="{\"id\":\"$(json_esc "$FID")\",\"status\":\"MISSING\",\"android_src\":\"$(json_esc "${ASRC:-$AGLOBS}")\",\"win_dest\":\"$(json_esc "$WDEST")\",\"bytes\":0,\"sha256\":\"\"}"
      ITEMS_JSON="${ITEMS_JSON}${ITEMS_JSON:+,}${ENTRY}"
      continue
    fi

    DST_PATH="${FILES_ROOT}/${WDEST}"
    DST_DIR="$(dirname "$DST_PATH")"
    mkdir -p "$DST_DIR" || { err "创建目录失败: $DST_DIR"; exit 1; }
    if ! cp -f "$FOUND_SRC" "$DST_PATH"; then
      err "复制失败: ${FOUND_SRC} -> ${DST_PATH}"
      exit 1
    fi
    SRC_SHA="$(sha256sum "$FOUND_SRC" 2>/dev/null | awk '{print $1}')"
    DST_SHA="$(sha256sum "$DST_PATH" 2>/dev/null | awk '{print $1}')"
    DST_SZ="$(wc -c < "$DST_PATH" 2>/dev/null | tr -d ' ')"
    if [ -z "$DST_SHA" ] || [ "$SRC_SHA" != "$DST_SHA" ]; then
      rm -f "$DST_PATH"
      err "回读校验失败: ${FOUND_SRC} (${SRC_SHA}) != ${DST_PATH} (${DST_SHA})"
      exit 1
    fi
    OK_CNT=$((OK_CNT + 1))
    log "✓ 已提取 [${FID}]: ${FOUND_SRC} -> ESP:\\O1Firmware\\files\\${WDEST} (${DST_SZ} B, sha256=${DST_SHA})"
    printf '%s|OK|%s|%s|%s|%s\n' "$FID" "$FOUND_SRC" "$WDEST" "$DST_SZ" "$DST_SHA" >> "$TMP_LIST"
    ENTRY="{\"id\":\"$(json_esc "$FID")\",\"status\":\"OK\",\"android_src\":\"$(json_esc "$FOUND_SRC")\",\"win_dest\":\"$(json_esc "$WDEST")\",\"bytes\":${DST_SZ:-0},\"sha256\":\"$(json_esc "$DST_SHA")\"}"
    ITEMS_JSON="${ITEMS_JSON}${ITEMS_JSON:+,}${ENTRY}"
  done < "$REQ_LIST"

  printf '{"schema":"o1_firmware_done_v1","device":"%s","extracted_at":"%s","ok_count":%d,"missing_count":%d,"rejected_count":%d,"items":[%s]}\n' \
    "$(json_esc "$DEV_CODE")" \
    "$(json_esc "$NOW_STR")" \
    "$OK_CNT" "$MISS_CNT" "$REJ_CNT" "$ITEMS_JSON" > "$TMP_JSON"

  mv -f "$TMP_LIST" "$DONE_LIST"
  mv -f "$TMP_JSON" "$DONE_JSON"
  sync
  log "提取汇总：成功 ${OK_CNT} 项，缺失 ${MISS_CNT} 项，拦截 ${REJ_CNT} 项。"
  log "现在可以重启进入 Windows，打开「O1 驱动更新工具」自动吸收固件并完成驱动安装！"
  [ "$REJ_CNT" -gt 0 ] && exit 3
  exit 0
}

case "$CMD" in
  status)      cmd_status ;;
  extract)     cmd_extract ;;
  has-request) cmd_has_request ;;
  clear)       cmd_clear ;;
  get-default) cmd_get_default ;;
  set-default) cmd_set_default ;;
  *) err "未知子命令: $CMD（支持 status / extract / has-request / clear / get-default / set-default）"; exit 1 ;;
esac
