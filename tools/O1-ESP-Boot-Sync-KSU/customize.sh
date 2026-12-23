#!/system/bin/sh
SKIPUNZIP=0

ui_print "========================================"
ui_print "  O1 ESP Android Boot Sync (KSU)"
ui_print "========================================"

set_perm "$MODPATH/sync_boot.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755
set_perm "$MODPATH/system/bin/o1-sync-boot" 0 0 0755

ui_print "- 正在自动识别当前槽位并同步 boot 到 ESP..."
if sh "$MODPATH/sync_boot.sh"; then
  ui_print "- 首次同步完成！"
else
  ui_print "! 首次自动同步失败（可能当前槽位为 UEFI 或未找到 ESP）"
  ui_print "! 安装将继续保留，后续可点 KSU「操作」按钮或运行 o1-sync-boot 手动同步。"
fi
