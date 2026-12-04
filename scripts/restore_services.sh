#!/bin/bash
# 恢复被误禁用的 fnOS 核心服务
# 已知可用状态（porting-log §18）需要 active：
#   trim_main / trim_nginx / trim_http_cgi / trim_tfa / sysinfo_service
#   accountsrv / usersrv / postgresql / ssh
set -euo pipefail

R=/mnt/tf
WANTS="$R/etc/systemd/system/multi-user.target.wants"
SYSD="$R/usr/lib/systemd/system"

[ -d "$WANTS" ] || { echo "❌ $WANTS 不存在（TF 卡挂载了吗？）"; exit 1; }

echo "════════════════════════════════════════════════════"
echo " 恢复被误禁的服务"
echo "════════════════════════════════════════════════════"

# 这些是 fnOS 初始化和 Web 面板的必需服务
RESTORE="trim_http_cgi trim_tfa accountsrv usersrv sysinfo_service \
         eventlogger_service trim_file_monitor trim_upload"

for s in $RESTORE; do
    unit="$SYSD/${s}.service"
    [ -f "$unit" ] || unit="$R/lib/systemd/system/${s}.service"
    if [ ! -f "$unit" ]; then
        echo "  ⚠️  $s: 单元文件不存在，跳过"
        continue
    fi
    if [ -L "$WANTS/${s}.service" ]; then
        echo "  ✅ $s: 已启用"
    else
        ln -sf "/lib/systemd/system/${s}.service" "$WANTS/${s}.service"
        echo "  🔧 $s: 已恢复启用"
    fi
done

echo
echo "════════════════════════════════════════════════════"
echo " 当前 multi-user.target.wants 里的服务"
echo "════════════════════════════════════════════════════"
ls "$WANTS" 2>/dev/null | grep -E "^(trim_|accountsrv|usersrv|sysinfo|eventlogger|postgresql|ssh)" | sed 's/^/  /'

echo
echo "════════════════════════════════════════════════════"
echo " 检查关键单元是否存在"
echo "════════════════════════════════════════════════════"
for s in trim_main trim_nginx trim_http_cgi sysinfo_service accountsrv usersrv postgresql@15-main; do
    if [ -f "$SYSD/${s}.service" ] || ls "$R"/usr/lib/systemd/system/${s}.service >/dev/null 2>&1; then
        echo "  ✅ $s.service"
    else
        echo "  ❌ $s.service 缺失"
    fi
done
