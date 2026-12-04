#!/bin/bash
# fnOS 初始化/依赖链健康检查
# 用法: sudo ./check_health.sh    （在盒子上运行）
#
# 判定标准：
#   所有关键服务 active、三个 socket 存在、/sac/ 返回 401、失败单元 0
set -uo pipefail

RED=''; GRN=''; YLW=''; RST=''
if [ -t 1 ]; then
    RED=$'\033[31m'; GRN=$'\033[32m'; YLW=$'\033[33m'; RST=$'\033[0m'
fi

fail=0

echo "════════════════════════════════════════════════════"
echo " fnOS 依赖链健康检查"
echo "════════════════════════════════════════════════════"

echo
echo "[1/5] 关键服务"
for s in trim_main trim_nginx trim_http_cgi trim_tfa trim_init trim_connect \
         trim_sac trim_app_center trim_license trim_diskpowerd \
         trim_file_monitor trim_upload trim_raid_check trim_trashbind \
         sysinfo_service accountsrv usersrv filestor_service imagesrv \
         network_service rpc_broker postgresql; do
    st=$(systemctl is-active "$s" 2>&1)
    if [ "$st" = "active" ]; then
        printf '  %s✅%s %-22s %s\n' "$GRN" "$RST" "$s" "$st"
    else
        printf '  %s❌%s %-22s %s\n' "$RED" "$RST" "$s" "$st"
        fail=$((fail + 1))
    fi
done

echo
echo "[2/5] socket"
for f in /run/trim_cgi.socket /run/trim_srv.socket /var/run/trim_sac_ext.socket; do
    if [ -S "$f" ]; then
        printf '  %s✅%s %s\n' "$GRN" "$RST" "$f"
    else
        printf '  %s❌%s %s  缺失\n' "$RED" "$RST" "$f"
        fail=$((fail + 1))
    fi
done

echo
echo "[3/5] /sac/ 初始化状态接口"
code=$(curl -s -o /dev/null -w '%{http_code}' \
       http://127.0.0.1:5666/sac/rpcproxy/v1/new-user-guide/status 2>/dev/null)
case "$code" in
    502)
        printf '  %s❌%s HTTP %s  ← trim_sac 没起来（Web 面板会退回登录页）\n' \
            "$RED" "$RST" "$code"
        echo "     排查: journalctl -u trim_sac -n 30 --no-pager -o cat"
        fail=$((fail + 1))
        ;;
    401|200)
        printf '  %s✅%s HTTP %s  ← 后端正常\n' "$GRN" "$RST" "$code"
        ;;
    *)
        printf '  %s⚠️%s HTTP %s  （意外状态码）\n' "$YLW" "$RST" "$code"
        ;;
esac

echo
echo "[4/5] 失败单元"
nf=$(systemctl --failed --no-pager --plain 2>/dev/null | grep -c ' loaded failed ' || true)
if [ "$nf" -eq 0 ]; then
    printf '  %s✅%s 0 个失败单元\n' "$GRN" "$RST"
else
    printf '  %s⚠️%s %s 个失败单元\n' "$YLW" "$RST" "$nf"
    systemctl --failed --no-pager --plain 2>/dev/null | grep ' loaded failed ' | sed 's/^/     /'
    echo "     清理: systemctl reset-failed"
fi

echo
 echo "[5/5] 资源与 swap"
free -m | awk 'NR==2 {printf "  内存: %sMB 总 / %sMB 可用\n", $2, $7}'
findmnt -n -o SOURCE,FSTYPE,SIZE,AVAIL / | sed 's/^/  rootfs: /'

if zramctl 2>/dev/null | grep -q zram0; then
    printf '  %s✅%s zram: ' "$GRN" "$RST"
    zramctl --noheadings 2>/dev/null | awk '{print $1, $2, $3}'
else
    printf '  %s❌%s zram0 未配置（disksize=0，启动日志会报 zram 创建失败）\n' \
        "$RED" "$RST"
    echo "     修复: systemctl enable --now zram-setup"
    echo "           或重装时用 scripts/zram-setup + scripts/systemd/zram-setup.service"
    fail=$((fail + 1))
fi

swap_info=$(swapon --show 2>/dev/null)
if [ -n "$swap_info" ]; then
    printf '%s\n' "$swap_info" | tail -n +2 | sed 's/^/  swap: /'
else
    echo "  swap: (无)"
fi

echo
echo "════════════════════════════════════════════════════"
if [ "$fail" -eq 0 ]; then
    printf ' %s✅ 全部正常%s\n' "$GRN" "$RST"
else
    printf ' %s❌ 发现 %s 处问题，见上%s\n' "$RED" "$fail" "$RST"
fi
echo "════════════════════════════════════════════════════"

exit $([ "$fail" -eq 0 ] && echo 0 || echo 1)