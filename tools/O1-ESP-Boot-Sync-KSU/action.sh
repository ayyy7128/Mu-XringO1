#!/system/bin/sh
# KernelSU Manager 操作按钮：一键手动同步当前槽位 boot 到 ESP
MODDIR="${0%/*}"
exec sh "$MODDIR/sync_boot.sh"
