#!/system/bin/sh
# O1 UEFI Online Updater (pure POSIX sh, KernelSU / Android root)
# 功能：
#   - inspect : 识别当前机型、活动 Android 槽位与非活动 UEFI 槽位，输出 JSON
#   - check   : 查询 GitHub Release (ayyy7128/Mu-XringO1) 最新版，与当前 UEFI 槽 SHA-256 比对
#   - update  : 从最新 Release 拉取匹配当前机型的 Mu-<device>-*.img，经 6 重防黑砖校验后仅刷入非活动 UEFI 槽并回读核验
#
# 安全红线（代码级不可绕过）：
#   1. 仅允许白名单机型：jinghu / dijun / violin，且镜像文件名与当前机型严格匹配
#   2. 严格识别当前活动槽（必须为合法 Android 内核），硬禁止写入当前活动槽 boot_<active>
#   3. 仅允许写入非活动槽 boot_<other>，且必须先核实 boot_<other> 当前已是 O1 UEFI 镜像（ANDROID! + ARMd + _FVH + 1MB<=ksz<=8MB）
#   4. 严禁触碰 uefi_a/uefi_b、任何 sec_* 分区或 GPT
#   5. 下载文件必须通过 SHA256SUMS.txt 核验 + ANDROID!/ARMd/_FVH 魔数核验 + 容量检查
#   6. 刷入前备份旧 UEFI 到 /data/adb/o1_uefi_backup/，刷入后回读前 N 字节校验 SHA-256 100% 一致

set -u

CMD="${1:-inspect}"
[ $# -gt 0 ] && shift

REPO="ayyy7128/Mu-XringO1"
MIRROR_MODE="auto"
LOCAL_FILE=""
MOCK_DIR=""
TMP_DIR="/data/local/tmp/o1_uefi_upd_$$"
JOB_DIR="/data/local/tmp/o1_uefi_job"
BACKUP_DIR="/data/adb/o1_uefi_backup"
SELF_SCRIPT="$0"

log() { echo "[O1-UEFI-UPD] $*"; }
err() { echo "[O1-UEFI-UPD][ERR] $*" >&2; }

cleanup() {
  rm -rf "$TMP_DIR" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

usage() {
  echo "用法: $0 [inspect|check|update] [--mirror auto|direct|ghproxy|ghfast|<url>] [--file /path/Mu-xxx.img] [--mock-dir /tmp/mock]"
}

while [ $# -gt 0 ]; do
  case "$1" in
    --mirror|-m)
      shift
      MIRROR_MODE="${1:-auto}"
      ;;
    --file|-f)
      shift
      LOCAL_FILE="${1:-}"
      ;;
    --mock-dir)
      shift
      MOCK_DIR="${1:-}"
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

if [ -n "$MOCK_DIR" ]; then
  TMP_DIR="${MOCK_DIR}/tmp_upd_$$"
  JOB_DIR="${MOCK_DIR}/job"
  BACKUP_DIR="${MOCK_DIR}/backup"
fi

json_esc() {
  printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/\t/\\t/g' | tr -d '\r\n'
}

get_device_code() {
  if [ -n "$MOCK_DIR" ] && [ -f "${MOCK_DIR}/device" ]; then
    tr -d '\r\n ' < "${MOCK_DIR}/device"
    return 0
  fi
  getprop ro.product.device 2>/dev/null | tr -d '\r\n '
}

get_active_slot() {
  if [ -n "$MOCK_DIR" ] && [ -f "${MOCK_DIR}/slot" ]; then
    tr -d '\r\n ' < "${MOCK_DIR}/slot"
    return 0
  fi
  S="$(getprop ro.boot.slot_suffix 2>/dev/null | tr -d '\r\n ')"
  if [ -z "$S" ] && [ -r /proc/cmdline ]; then
    S="$(sed -n 's/.*androidboot\.slot_suffix=\([^ ]*\).*/\1/p' /proc/cmdline | head -n 1)"
  fi
  echo "$S"
}

get_other_slot() {
  case "$1" in
    _a) echo "_b" ;;
    _b) echo "_a" ;;
    *) echo "" ;;
  esac
}

is_supported_device() {
  case "$1" in
    jinghu|dijun|violin) return 0 ;;
    *) return 1 ;;
  esac
}

find_boot_dev() {
  SL="$1"
  if [ -n "$MOCK_DIR" ]; then
    P="${MOCK_DIR}/boot${SL}.img"
    [ -e "$P" ] && { echo "$P"; return 0; }
    return 1
  fi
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

get_dev_size_bytes() {
  DEV="$1"
  if [ -f "$DEV" ]; then
    wc -c < "$DEV" 2>/dev/null | tr -d ' \n'
    return 0
  fi
  if command -v blockdev >/dev/null 2>&1; then
    SZ="$(blockdev --getsize64 "$DEV" 2>/dev/null || true)"
    [ -n "$SZ" ] && { echo "$SZ"; return 0; }
  fi
  REAL="$(readlink -f "$DEV" 2>/dev/null || echo "$DEV")"
  BASE="$(basename "$REAL")"
  if [ -r "/sys/class/block/${BASE}/size" ]; then
    SECS="$(tr -d ' \r\n' < "/sys/class/block/${BASE}/size")"
    if [ -n "$SECS" ]; then
      echo $((SECS * 512))
      return 0
    fi
  fi
  echo "0"
}

hash_first_bytes() {
  SRC="$1"
  NBYTES="$2"
  if [ -z "$NBYTES" ] || [ "$NBYTES" -le 0 ]; then
    echo ""
    return 1
  fi
  if [ $((NBYTES % 4096)) -eq 0 ]; then
    CNT=$((NBYTES / 4096))
    dd if="$SRC" bs=4096 count="$CNT" 2>/dev/null | sha256sum 2>/dev/null | awk '{print $1}'
  else
    head -c "$NBYTES" "$SRC" 2>/dev/null | sha256sum 2>/dev/null | awk '{print $1}'
  fi
}

# 分类 boot 镜像/分区：输出 "kind|hdr_ver|kernel_size|sig_size|eff_size"
# kind: android | uefi | unknown | unreadable
classify_boot_image() {
  TARGET="$1"
  mkdir -p "$TMP_DIR"
  HDR="${TMP_DIR}/probe_hdr.bin"
  rm -f "$HDR"
  dd if="$TARGET" of="$HDR" bs=4096 count=3 2>/dev/null || true
  if [ ! -s "$HDR" ]; then
    echo "unreadable|0|0|0|0"
    return 1
  fi
  MAGIC="$(dd if="$HDR" bs=1 count=8 2>/dev/null || true)"
  ARMD="$(dd if="$HDR" bs=1 skip=4152 count=4 2>/dev/null || true)"
  FVH="$(dd if="$HDR" bs=1 skip=8232 count=4 2>/dev/null || true)"
  KSZ="$(read_le32_file "$HDR" 8)"
  HVER="$(read_le32_file "$HDR" 40)"
  SIGSZ="$(read_le32_file "$HDR" 1580)"
  rm -f "$HDR"

  [ -z "$KSZ" ] && KSZ=0
  [ -z "$HVER" ] && HVER=0
  [ -z "$SIGSZ" ] && SIGSZ=0

  if [ "$MAGIC" != "ANDROID!" ] || [ "$HVER" -lt 3 ] || [ "$ARMD" != "ARMd" ]; then
    echo "unknown|${HVER}|${KSZ}|${SIGSZ}|0"
    return 0
  fi

  # 计算有效长度：4096(hdr) + 4096-aligned(kernel_size) + sig_size(仅当其为 4096)
  KALIGN=$(( ((KSZ + 4095) / 4096) * 4096 ))
  EFF=$((4096 + KALIGN))
  if [ "$SIGSZ" -eq 4096 ]; then
    EFF_WITH_SIG=$((EFF + 4096))
  else
    EFF_WITH_SIG="$EFF"
  fi

  # O1 UEFI 精确指纹：1 MiB <= kernel_size <= 8 MiB 且 offset 8232 为 EFI _FVH
  if [ "$KSZ" -ge 1048576 ] && [ "$KSZ" -le 8388608 ] && [ "$FVH" = "_FVH" ]; then
    echo "uefi|${HVER}|${KSZ}|${SIGSZ}|${EFF_WITH_SIG}"
    return 0
  fi

  # Android 内核：kernel_size >= 8 MiB 且非 _FVH
  if [ "$KSZ" -ge 8388608 ] && [ "$FVH" != "_FVH" ]; then
    echo "android|${HVER}|${KSZ}|${SIGSZ}|${EFF}"
    return 0
  fi

  echo "unknown|${HVER}|${KSZ}|${SIGSZ}|${EFF}"
  return 0
}

# 安全识别目标 UEFI 槽并填充全局变量
# 退出码 0 表示槽位安全可更新，非 0 表示阻断（REASON 说明原因）
inspect_slots() {
  DEV_CODE="$(get_device_code)"
  ACTIVE_SLOT="$(get_active_slot)"
  OTHER_SLOT="$(get_other_slot "$ACTIVE_SLOT")"
  BOOT_A_DEV="$(find_boot_dev "_a" || true)"
  BOOT_B_DEV="$(find_boot_dev "_b" || true)"

  SLOT_A_INFO="unreadable|0|0|0|0"
  SLOT_B_INFO="unreadable|0|0|0|0"
  [ -n "$BOOT_A_DEV" ] && SLOT_A_INFO="$(classify_boot_image "$BOOT_A_DEV")"
  [ -n "$BOOT_B_DEV" ] && SLOT_B_INFO="$(classify_boot_image "$BOOT_B_DEV")"

  SLOT_A_KIND="$(echo "$SLOT_A_INFO" | cut -d'|' -f1)"
  SLOT_B_KIND="$(echo "$SLOT_B_INFO" | cut -d'|' -f1)"

  ACTIVE_DEV=""
  OTHER_DEV=""
  ACTIVE_KIND="unreadable"
  OTHER_KIND="unreadable"
  OTHER_KSZ=0
  OTHER_EFF=0
  OTHER_PART_BYTES=0
  UEFI_SLOT=""
  UEFI_DEV=""
  UEFI_SHA_NOSIG=""
  UEFI_SHA_WITHSIG=""
  CAN_UPDATE=0
  REASON=""

  if [ "$ACTIVE_SLOT" = "_a" ]; then
    ACTIVE_DEV="$BOOT_A_DEV"
    OTHER_DEV="$BOOT_B_DEV"
    ACTIVE_KIND="$SLOT_A_KIND"
    OTHER_KIND="$SLOT_B_KIND"
    OTHER_KSZ="$(echo "$SLOT_B_INFO" | cut -d'|' -f3)"
    OTHER_EFF="$(echo "$SLOT_B_INFO" | cut -d'|' -f5)"
  elif [ "$ACTIVE_SLOT" = "_b" ]; then
    ACTIVE_DEV="$BOOT_B_DEV"
    OTHER_DEV="$BOOT_A_DEV"
    ACTIVE_KIND="$SLOT_B_KIND"
    OTHER_KIND="$SLOT_A_KIND"
    OTHER_KSZ="$(echo "$SLOT_A_INFO" | cut -d'|' -f3)"
    OTHER_EFF="$(echo "$SLOT_A_INFO" | cut -d'|' -f5)"
  fi

  if ! is_supported_device "$DEV_CODE"; then
    REASON="当前机型 '${DEV_CODE:-unknown}' 不在白名单 (jinghu/dijun/violin) 内，已禁止操作。"
    return 1
  fi
  if [ "$ACTIVE_SLOT" != "_a" ] && [ "$ACTIVE_SLOT" != "_b" ]; then
    REASON="无法识别当前活动槽位 (ro.boot.slot_suffix='${ACTIVE_SLOT}')。"
    return 1
  fi
  if [ -z "$ACTIVE_DEV" ] || [ -z "$OTHER_DEV" ]; then
    REASON="未找到 boot_a 或 boot_b 分区设备节点。"
    return 1
  fi

  ACTIVE_REAL="$(readlink -f "$ACTIVE_DEV" 2>/dev/null || echo "$ACTIVE_DEV")"
  OTHER_REAL="$(readlink -f "$OTHER_DEV" 2>/dev/null || echo "$OTHER_DEV")"
  if [ "$ACTIVE_REAL" = "$OTHER_REAL" ]; then
    REASON="安全拦截：非活动槽与活动槽指向同一块设备 (${OTHER_REAL})。"
    return 1
  fi
  # 严格禁止任何非 boot_<other> 敏感分区路径
  case "$OTHER_REAL" in
    *uefi*|*sec_*|*SEC_*|*xbl*|*abl*)
      REASON="安全拦截：目标路径命中受保护分区 (${OTHER_REAL})。"
      return 1
      ;;
  esac

  if [ "$ACTIVE_KIND" != "android" ]; then
    REASON="当前活动槽 boot${ACTIVE_SLOT} 不是合法 Android 内核 (${ACTIVE_KIND})，为防误刷已阻断。"
    return 1
  fi
  if [ "$OTHER_KIND" != "uefi" ]; then
    REASON="非活动槽 boot${OTHER_SLOT} 当前为 '${OTHER_KIND}' 而非 O1 UEFI（未检测到 _FVH 特征）；为防止覆盖原厂备用槽，仅允许更新已部署过 UEFI 的槽位。"
    return 1
  fi

  UEFI_SLOT="$OTHER_SLOT"
  UEFI_DEV="$OTHER_DEV"
  OTHER_PART_BYTES="$(get_dev_size_bytes "$OTHER_DEV")"
  if [ "$OTHER_KSZ" -gt 0 ]; then
    KALIGN=$(( ((OTHER_KSZ + 4095) / 4096) * 4096 ))
    NOSIG_SZ=$((4096 + KALIGN))
    WITHSIG_SZ=$((NOSIG_SZ + 4096))
    UEFI_SHA_NOSIG="$(hash_first_bytes "$OTHER_DEV" "$NOSIG_SZ")"
    if [ "$OTHER_PART_BYTES" -eq 0 ] || [ "$OTHER_PART_BYTES" -ge "$WITHSIG_SZ" ]; then
      UEFI_SHA_WITHSIG="$(hash_first_bytes "$OTHER_DEV" "$WITHSIG_SZ")"
    fi
  fi

  CAN_UPDATE=1
  REASON="已锁定非活动 UEFI 槽 boot${UEFI_SLOT}（当前 Android 活动槽 boot${ACTIVE_SLOT} 受保护）"
  return 0
}

# HTTP 下载工具封装（兼容 curl / wget / KernelSU & APatch & Magisk 内置 busybox wget）
http_get_file() {
  URL="$1"
  OUT="$2"
  TMO="${3:-10}"
  rm -f "$OUT"
  if command -v curl >/dev/null 2>&1; then
    CA_ARG=""
    if [ -d /apex/com.android.conscrypt/cacerts ]; then
      CA_ARG="--capath /apex/com.android.conscrypt/cacerts"
    elif [ -d /system/etc/security/cacerts ]; then
      CA_ARG="--capath /system/etc/security/cacerts"
    fi
    # shellcheck disable=SC2086
    if curl -fsSL $CA_ARG --connect-timeout "$TMO" --max-time $((TMO * 6)) -A "O1-KSU-UEFI-Updater/2.2" -o "$OUT" "$URL" 2>/dev/null; then
      return 0
    fi
  fi
  if command -v wget >/dev/null 2>&1; then
    if wget -q -T "$TMO" -U "O1-KSU-UEFI-Updater/2.2" -O "$OUT" "$URL" 2>/dev/null; then
      return 0
    fi
  fi
  for BB in /data/adb/ksu/bin/busybox /data/adb/ap/bin/busybox /data/adb/magisk/busybox; do
    if [ -x "$BB" ]; then
      if "$BB" wget -q -T "$TMO" -U "O1-KSU-UEFI-Updater/2.2" -O "$OUT" "$URL" 2>/dev/null; then
        return 0
      fi
      return 1
    fi
  done
  if command -v busybox >/dev/null 2>&1; then
    busybox wget -q -T "$TMO" -U "O1-KSU-UEFI-Updater/2.2" -O "$OUT" "$URL" 2>/dev/null
    return $?
  fi
  err "系统缺少 curl / wget / busybox wget，无法联网下载。"
  return 127
}

mirror_prefix_list() {
  case "$MIRROR_MODE" in
    direct)
      echo "DIRECT"
      ;;
    ghproxy)
      echo "https://gh-proxy.com/"
      ;;
    ghfast)
      echo "https://ghfast.top/"
      ;;
    http://*|https://*)
      case "$MIRROR_MODE" in
        */) echo "$MIRROR_MODE" ;;
        *)  echo "${MIRROR_MODE}/" ;;
      esac
      ;;
    auto|*)
      echo "https://gh-proxy.com/"
      echo "https://ghfast.top/"
      echo "DIRECT"
      ;;
  esac
}

download_github_asset() {
  RAW_URL="$1"
  OUT_PATH="$2"
  TMO="${3:-10}"
  USED_MIRROR=""
  for PFX in $(mirror_prefix_list); do
    if [ "$PFX" = "DIRECT" ]; then
      TRY_URL="$RAW_URL"
    else
      TRY_URL="${PFX}${RAW_URL}"
    fi
    if http_get_file "$TRY_URL" "$OUT_PATH" "$TMO" && [ -s "$OUT_PATH" ]; then
      USED_MIRROR="$PFX"
      return 0
    fi
  done
  return 1
}

# 解析最新 Release：填充 REL_TAG, REL_ASSET, REL_SHA256, REL_SIZE, REL_URL, REL_MIRROR
fetch_latest_release_meta() {
  DEV="$1"
  mkdir -p "$TMP_DIR"
  REL_TAG=""
  REL_ASSET=""
  REL_SHA256=""
  REL_SIZE=0
  REL_URL=""
  REL_MIRROR=""

  # 离线沙盒模拟模式（供自动化单元测试）
  if [ -n "$MOCK_DIR" ] && [ -f "${MOCK_DIR}/release/SHA256SUMS.txt" ]; then
    REL_TAG="$(cat "${MOCK_DIR}/release/tag" 2>/dev/null | tr -d '\r\n' || echo 'v0.0.0-mock')"
    SUMS_FILE="${MOCK_DIR}/release/SHA256SUMS.txt"
    MATCH="$(grep -E "  Mu-${DEV}-[^ ]+\.img$" "$SUMS_FILE" | head -n 1 || true)"
    [ -z "$MATCH" ] && return 1
    REL_SHA256="$(echo "$MATCH" | awk '{print $1}')"
    REL_ASSET="$(echo "$MATCH" | awk '{print $2}')"
    REL_URL="file://${MOCK_DIR}/release/${REL_ASSET}"
    [ -f "${MOCK_DIR}/release/${REL_ASSET}" ] && REL_SIZE="$(wc -c < "${MOCK_DIR}/release/${REL_ASSET}" | tr -d ' ')"
    REL_MIRROR="MOCK"
    return 0
  fi

  # 策略 1：快速尝试 GitHub API（5s 超时）获取精确 tag，超时不阻塞直接走镜像拉 SHA256SUMS.txt
  API_JSON="${TMP_DIR}/release.json"
  if [ "$MIRROR_MODE" = "auto" ] || [ "$MIRROR_MODE" = "direct" ]; then
    if http_get_file "https://api.github.com/repos/${REPO}/releases/latest" "$API_JSON" 5 && [ -s "$API_JSON" ]; then
      REL_TAG="$(sed -n 's/.*"tag_name"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$API_JSON" | head -n 1)"
      REL_ASSET="$(tr ',' '\n' < "$API_JSON" | sed -n "s/.*\"name\"[[:space:]]*:[[:space:]]*\"\(Mu-${DEV}-[^\"]*\.img\)\".*/\1/p" | head -n 1)"
      REL_URL="$(tr ',' '\n' < "$API_JSON" | sed -n "s/.*\"browser_download_url\"[[:space:]]*:[[:space:]]*\"\(https:\/\/[^\"]*\/Mu-${DEV}-[^\"]*\.img\)\".*/\1/p" | head -n 1)"
    fi
  fi

  # 拉取权威 SHA256SUMS.txt（auto 模式优先国内加速镜像，通常 <1s 返回）
  SUMS_FILE="${TMP_DIR}/SHA256SUMS.txt"
  if [ -n "$REL_TAG" ]; then
    SUMS_RAW_URL="https://github.com/${REPO}/releases/download/${REL_TAG}/SHA256SUMS.txt"
  else
    SUMS_RAW_URL="https://github.com/${REPO}/releases/latest/download/SHA256SUMS.txt"
  fi
  if ! download_github_asset "$SUMS_RAW_URL" "$SUMS_FILE" 8; then
    err "无法获取最新 Release 的 SHA256SUMS.txt（请检查网络或切换镜像源）。"
    return 1
  fi
  REL_MIRROR="$USED_MIRROR"

  MATCH="$(grep -E "  Mu-${DEV}-[^ ]+\.img$" "$SUMS_FILE" | head -n 1 || true)"
  if [ -z "$MATCH" ]; then
    err "最新 Release 的 SHA256SUMS.txt 中未找到机型 ${DEV} 的镜像 (Mu-${DEV}-*.img)。"
    return 1
  fi
  REL_SHA256="$(echo "$MATCH" | awk '{print $1}' | tr 'A-Z' 'a-z')"
  SUMS_ASSET="$(echo "$MATCH" | awk '{print $2}')"
  [ -z "$REL_ASSET" ] && REL_ASSET="$SUMS_ASSET"
  if [ "$REL_ASSET" != "$SUMS_ASSET" ]; then
    REL_ASSET="$SUMS_ASSET"
  fi
  if [ -z "$REL_URL" ]; then
    if [ -n "$REL_TAG" ]; then
      REL_URL="https://github.com/${REPO}/releases/download/${REL_TAG}/${REL_ASSET}"
    else
      REL_URL="https://github.com/${REPO}/releases/latest/download/${REL_ASSET}"
    fi
  fi
  [ -z "$REL_TAG" ] && REL_TAG="latest"
  return 0
}

cmd_inspect() {
  inspect_slots || true
  printf '{"device":"%s","active_slot":"%s","other_slot":"%s","slot_a_kind":"%s","slot_b_kind":"%s","uefi_slot":"%s","uefi_dev":"%s","uefi_part_bytes":%s,"uefi_eff_bytes":%s,"uefi_sha256":"%s","uefi_sha256_sig":"%s","can_update":%s,"reason":"%s"}\n' \
    "$(json_esc "$DEV_CODE")" \
    "$(json_esc "$ACTIVE_SLOT")" \
    "$(json_esc "$OTHER_SLOT")" \
    "$(json_esc "$SLOT_A_KIND")" \
    "$(json_esc "$SLOT_B_KIND")" \
    "$(json_esc "$UEFI_SLOT")" \
    "$(json_esc "$UEFI_DEV")" \
    "${OTHER_PART_BYTES:-0}" \
    "${OTHER_EFF:-0}" \
    "$(json_esc "$UEFI_SHA_NOSIG")" \
    "$(json_esc "$UEFI_SHA_WITHSIG")" \
    "$([ "$CAN_UPDATE" -eq 1 ] && echo true || echo false)" \
    "$(json_esc "$REASON")"
}

cmd_check() {
  inspect_slots || true
  if ! is_supported_device "$DEV_CODE"; then
    printf '{"ok":false,"device":"%s","can_update":false,"reason":"%s"}\n' \
      "$(json_esc "$DEV_CODE")" "$(json_esc "$REASON")"
    exit 1
  fi
  if ! fetch_latest_release_meta "$DEV_CODE"; then
    printf '{"ok":false,"device":"%s","active_slot":"%s","uefi_slot":"%s","can_update":%s,"reason":"拉取 GitHub Release 信息失败，请检查网络或切换镜像"}\n' \
      "$(json_esc "$DEV_CODE")" "$(json_esc "$ACTIVE_SLOT")" "$(json_esc "$UEFI_SLOT")" \
      "$([ "$CAN_UPDATE" -eq 1 ] && echo true || echo false)"
    exit 1
  fi

  UP_TO_DATE=0
  if [ "$CAN_UPDATE" -eq 1 ] && [ -n "$REL_SHA256" ]; then
    if [ "$REL_SHA256" = "$UEFI_SHA_NOSIG" ] || [ "$REL_SHA256" = "$UEFI_SHA_WITHSIG" ]; then
      UP_TO_DATE=1
    elif [ "$REL_SIZE" -gt 0 ] && [ -n "$UEFI_DEV" ]; then
      CUR_EXACT="$(hash_first_bytes "$UEFI_DEV" "$REL_SIZE")"
      [ "$CUR_EXACT" = "$REL_SHA256" ] && UP_TO_DATE=1
    fi
  fi

  printf '{"ok":true,"device":"%s","active_slot":"%s","uefi_slot":"%s","uefi_dev":"%s","can_update":%s,"reason":"%s","tag":"%s","asset_name":"%s","remote_sha256":"%s","local_sha256":"%s","local_sha256_sig":"%s","up_to_date":%s,"mirror":"%s","download_url":"%s"}\n' \
    "$(json_esc "$DEV_CODE")" \
    "$(json_esc "$ACTIVE_SLOT")" \
    "$(json_esc "$UEFI_SLOT")" \
    "$(json_esc "$UEFI_DEV")" \
    "$([ "$CAN_UPDATE" -eq 1 ] && echo true || echo false)" \
    "$(json_esc "$REASON")" \
    "$(json_esc "$REL_TAG")" \
    "$(json_esc "$REL_ASSET")" \
    "$(json_esc "$REL_SHA256")" \
    "$(json_esc "$UEFI_SHA_NOSIG")" \
    "$(json_esc "$UEFI_SHA_WITHSIG")" \
    "$([ "$UP_TO_DATE" -eq 1 ] && echo true || echo false)" \
    "$(json_esc "$REL_MIRROR")" \
    "$(json_esc "$REL_URL")"
}

cmd_update() {
  if ! inspect_slots; then
    err "$REASON"
    exit 10
  fi
  log "设备=${DEV_CODE} | 当前 Android 活动槽=boot${ACTIVE_SLOT}（只读保护）| 目标 UEFI 槽=boot${UEFI_SLOT} (${UEFI_DEV})"

  mkdir -p "$TMP_DIR"
  DL_IMG="${TMP_DIR}/uefi_new.img"
  EXPECTED_SHA=""

  if [ -n "$LOCAL_FILE" ]; then
    if [ ! -f "$LOCAL_FILE" ]; then
      err "本地镜像不存在: $LOCAL_FILE"
      exit 11
    fi
    BASE_FN="$(basename "$LOCAL_FILE")"
    case "$BASE_FN" in
      Mu-${DEV_CODE}-*.img) ;;
      *)
        err "安全拦截：镜像文件名 '${BASE_FN}' 与当前机型 '${DEV_CODE}' 不匹配（必须为 Mu-${DEV_CODE}-*.img）！"
        exit 12
        ;;
    esac
    cp -f "$LOCAL_FILE" "$DL_IMG"
    EXPECTED_SHA="$(sha256sum "$DL_IMG" 2>/dev/null | awk '{print $1}')"
    log "使用本地镜像: ${BASE_FN} (sha256=${EXPECTED_SHA})"
  else
    log "正在获取 ${REPO} 最新 Release 元数据 (mirror=${MIRROR_MODE})..."
    if ! fetch_latest_release_meta "$DEV_CODE"; then
      exit 13
    fi
    log "最新 Release: ${REL_TAG} -> ${REL_ASSET}"
    log "权威 SHA-256: ${REL_SHA256}"

    if [ "$REL_SHA256" = "$UEFI_SHA_NOSIG" ] || [ "$REL_SHA256" = "$UEFI_SHA_WITHSIG" ]; then
      log "✓ 当前 boot${UEFI_SLOT} 已是最新版本 (${REL_ASSET})，无需重复刷入。"
      exit 0
    fi

    if [ -n "$MOCK_DIR" ] && [ -f "${MOCK_DIR}/release/${REL_ASSET}" ]; then
      cp -f "${MOCK_DIR}/release/${REL_ASSET}" "$DL_IMG"
    else
      log "正在下载 ${REL_ASSET} ..."
      if ! download_github_asset "$REL_URL" "$DL_IMG" 25; then
        err "下载镜像失败: ${REL_URL}"
        exit 14
      fi
      log "下载完成（通道: ${USED_MIRROR}）"
    fi
    EXPECTED_SHA="$REL_SHA256"
  fi

  # 门禁 5a：SHA-256 校验
  DL_SHA="$(sha256sum "$DL_IMG" 2>/dev/null | awk '{print $1}' | tr 'A-Z' 'a-z')"
  DL_BYTES="$(wc -c < "$DL_IMG" 2>/dev/null | tr -d ' \n')"
  if [ -z "$DL_SHA" ] || [ "$DL_SHA" != "$EXPECTED_SHA" ]; then
    err "安全拦截：下载镜像 SHA-256 校验不匹配！期望=${EXPECTED_SHA} 实际=${DL_SHA}"
    exit 15
  fi
  log "✓ SHA-256 校验通过 (${DL_BYTES} B)"

  # 门禁 5b：镜像二进制结构校验（必须是合法 O1 UEFI：ANDROID! + hdr>=3 + ARMd + _FVH + 1MB<=ksz<=8MB）
  IMG_INFO="$(classify_boot_image "$DL_IMG")"
  IMG_KIND="$(echo "$IMG_INFO" | cut -d'|' -f1)"
  IMG_HVER="$(echo "$IMG_INFO" | cut -d'|' -f2)"
  IMG_KSZ="$(echo "$IMG_INFO" | cut -d'|' -f3)"
  if [ "$IMG_KIND" != "uefi" ]; then
    err "安全拦截：下载的文件不是合法的 O1 UEFI 镜像 (kind=${IMG_KIND}, hdr_ver=${IMG_HVER}, ksz=${IMG_KSZ})，已中止刷入！"
    exit 16
  fi
  log "✓ UEFI 二进制结构校验通过: ANDROID! v${IMG_HVER}, kernel=${IMG_KSZ} B, ARMd + _FVH ✓"

  # 门禁 5c：容量校验
  if [ "$OTHER_PART_BYTES" -gt 0 ] && [ "$DL_BYTES" -gt "$OTHER_PART_BYTES" ]; then
    err "安全拦截：镜像大小 (${DL_BYTES} B) 超过目标分区 boot${UEFI_SLOT} 容量 (${OTHER_PART_BYTES} B)！"
    exit 17
  fi

  # 门禁 6a：刷入前先备份当前 UEFI 槽前 8 MiB（涵盖完整 4 MiB UEFI 镜像）
  mkdir -p "$BACKUP_DIR" 2>/dev/null || true
  BAK_FILE="${BACKUP_DIR}/boot${UEFI_SLOT}_prev.img"
  BAK_LEN="${OTHER_EFF:-4206592}"
  [ "$BAK_LEN" -lt 4202496 ] && BAK_LEN=4206592
  if [ "$OTHER_PART_BYTES" -gt 0 ] && [ "$BAK_LEN" -gt "$OTHER_PART_BYTES" ]; then
    BAK_LEN="$OTHER_PART_BYTES"
  fi
  if dd if="$UEFI_DEV" of="$BAK_FILE" bs=4096 count=$(( (BAK_LEN + 4095) / 4096 )) 2>/dev/null; then
    log "✓ 已备份旧 UEFI 槽至 ${BAK_FILE}"
  else
    log "⚠ 备份旧 UEFI 到 ${BAK_FILE} 失败（不影响刷入校验）"
  fi

  # 门禁 6b：仅写入非活动槽 boot_<UEFI_SLOT>
  log "正在写入 boot${UEFI_SLOT} (${UEFI_DEV}) ..."
  if ! dd if="$DL_IMG" of="$UEFI_DEV" bs=4096 conv=notrunc 2>/dev/null; then
    if ! dd if="$DL_IMG" of="$UEFI_DEV" bs=4096 2>/dev/null; then
      err "写入 ${UEFI_DEV} 失败！"
      exit 18
    fi
  fi
  sync

  # 门禁 6c：回读校验前 DL_BYTES 字节 SHA-256 必须与源文件 100% 一致
  READBACK_SHA="$(hash_first_bytes "$UEFI_DEV" "$DL_BYTES")"
  if [ -z "$READBACK_SHA" ] || [ "$READBACK_SHA" != "$DL_SHA" ]; then
    err "严重警告：回读校验失败！期望=${DL_SHA} 回读=${READBACK_SHA}（请勿重启，建议重试或恢复备份 ${BAK_FILE}）"
    exit 19
  fi

  log "✓ UEFI 更新成功！回读 SHA-256 100% 一致: ${READBACK_SHA}"
  log "  目标槽位: boot${UEFI_SLOT}（当前 Android 活动槽 boot${ACTIVE_SLOT} 未受任何改动）"
  exit 0
}

# 非阻塞后台任务启动（供 WebUI 调用，彻底避免 ksu.exec 阻塞页面滑动）
cmd_start_bg() {
  SUBCMD="$1"
  mkdir -p "$JOB_DIR"
  if [ -f "${JOB_DIR}/pid" ]; then
    OLD_PID="$(cat "${JOB_DIR}/pid" 2>/dev/null || true)"
    if [ -n "$OLD_PID" ] && kill -0 "$OLD_PID" 2>/dev/null; then
      printf '{"started":false,"running":true,"job":"%s"}\n' "$(cat "${JOB_DIR}/kind" 2>/dev/null || echo unknown)"
      exit 0
    fi
  fi
  rm -f "${JOB_DIR}/rc" "${JOB_DIR}/out" "${JOB_DIR}/pid"
  printf '%s\n' "$SUBCMD" > "${JOB_DIR}/kind"
  : > "${JOB_DIR}/out"

  # 严格重定向 </dev/null >/dev/null 2>&1 确保立刻脱离 ksu.exec 管道，绝不卡住 WebView
  (
    sh "$SELF_SCRIPT" "$SUBCMD" --mirror "$MIRROR_MODE" ${MOCK_DIR:+--mock-dir "$MOCK_DIR"} > "${JOB_DIR}/out" 2>&1
    RC=$?
    printf '%d\n' "$RC" > "${JOB_DIR}/rc"
    rm -f "${JOB_DIR}/pid"
  ) </dev/null >/dev/null 2>&1 &
  BG_PID=$!
  printf '%d\n' "$BG_PID" > "${JOB_DIR}/pid"
  printf '{"started":true,"running":true,"job":"%s","pid":%d}\n' "$SUBCMD" "$BG_PID"
  exit 0
}

cmd_poll_job() {
  if [ ! -d "$JOB_DIR" ]; then
    echo "STATE=idle JOB=none RC=0"
    exit 0
  fi
  KIND="$(cat "${JOB_DIR}/kind" 2>/dev/null | tr -d '\r\n' || echo none)"
  if [ -f "${JOB_DIR}/rc" ]; then
    RC="$(cat "${JOB_DIR}/rc" 2>/dev/null | tr -d '\r\n' || echo 1)"
    echo "STATE=done JOB=${KIND} RC=${RC}"
  elif [ -f "${JOB_DIR}/pid" ]; then
    PID="$(cat "${JOB_DIR}/pid" 2>/dev/null | tr -d '\r\n' || true)"
    if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
      echo "STATE=running JOB=${KIND} RC=-1"
    else
      echo "STATE=done JOB=${KIND} RC=1"
    fi
  else
    echo "STATE=idle JOB=${KIND} RC=0"
  fi
  if [ -f "${JOB_DIR}/out" ]; then
    cat "${JOB_DIR}/out"
  fi
  exit 0
}

case "$CMD" in
  inspect)      cmd_inspect ;;
  check)        cmd_check ;;
  update)       cmd_update ;;
  start-check)  cmd_start_bg check ;;
  start-update) cmd_start_bg update ;;
  poll-job)     cmd_poll_job ;;
  *)            err "未知子命令: $CMD（支持 inspect / check / update / start-check / start-update / poll-job）"; exit 1 ;;
esac
