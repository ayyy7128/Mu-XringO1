#!/system/bin/sh
# O1 多系统助手开机守护脚本（KernelSU service.sh）
# 每次启动 Android 自动校验当前启动槽 boot_<active> 与 ESP:\EFI\Android\boot.img 是否一致：
#   - 一致：只读校验后直接退出（零写入）
#   - 不一致（如跨版本 OTA 切槽更新、刷新内核/KSU）：自动替换为当前启动的合法 Android boot，防止切回 UEFI 后无法启动安卓
#   - 当前槽为 UEFI 镜像：安全跳过，绝不覆盖现有 ESP 备份

MODDIR="${0%/*}"
LOG_FILE="/data/adb/o1_esp_boot_sync.log"

log_boot() {
  NOW="$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo 'boot')"
  printf '[%s] %s\n' "$NOW" "$*" >> "$LOG_FILE" 2>/dev/null || true
}

(
  # 等待系统完成启动，确保块设备节点与系统属性就绪
  TRY=0
  while [ "$TRY" -lt 45 ]; do
    BC="$(getprop sys.boot_completed 2>/dev/null | tr -d '\r\n ')"
    [ "$BC" = "1" ] && break
    sleep 2
    TRY=$((TRY + 1))
  done
  sleep 2

  log_boot "=== 开机自动校验 Android boot 与 ESP 备份 ==="
  OUT="$(sh "${MODDIR}/sync_boot.sh" --if-changed 2>&1)"
  RC=$?
  printf '%s\n' "$OUT" | while IFS= read -r line; do
    [ -n "$line" ] && log_boot "$line"
  done
  log_boot "=== 开机自动校验结束 (rc=${RC}) ==="

  # 限制日志文件体积（保留最近 200 行）
  if [ -f "$LOG_FILE" ]; then
    tail -n 200 "$LOG_FILE" > "${LOG_FILE}.tmp" 2>/dev/null && mv -f "${LOG_FILE}.tmp" "$LOG_FILE" 2>/dev/null || true
  fi
) &
