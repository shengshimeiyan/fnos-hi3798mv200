#!/bin/bash
# fnOS TF 卡 rootfs 配置（rsync 完成后运行）
#
# ⚠️ 关键教训（2026-12-04 踩坑记录）：
#   fnOS 的服务依赖链很长，禁用错一个就会导致 Web 面板退化到登录页：
#
#   前端 → GET /sac/rpcproxy/v1/new-user-guide/status
#        → nginx location /sac/ → unix:/var/run/trim_sac_ext.socket
#        → trim_sac（需要一个 socket）
#        → trim_sac 启动时 ApplyPermission 要求 5 个 RPC 服务就绪：
#          com.trim.main / com.trim.sysinfo / com.trim.imagesrv
#          com.trim.filestor / com.trim.network
#        → 缺任何一个 → panic → socket 不存在 → 502
#        → 前端拿不到初始化状态 → 直接显示登录页（不进入初始化向导）
#
#   另外 trim_main 需要 sysinfo_service 提供语言配置，
#   拿不到会卡在 "failed to get system lang conf: Couldn't connect to server"
#
#   ⇒ 所有 trim_* / sysinfo_service / accountsrv / usersrv /
#     filestor_service / imagesrv / network_service / rpc_broker
#     必须保持启用！
set -euo pipefail

TFROOT=${TFROOT:-/mnt/tfroot}
ROOTFS_UUID="3cef772f-2378-488d-b648-afe895b114af"
BOOT_UUID="1B80-2EBF"
SWAP_UUID="7612a73f-e382-4456-8c82-8a299059c7d5"
DATA_UUID="0a4ee37d-ff6c-432b-80f3-32682410d334"

echo "══════════════════════════════════════════"
echo " fnOS rootfs 配置"
echo "══════════════════════════════════════════"

# ---- 1. fstab ----
echo ">>> 1. 写入 fstab"
cat > "$TFROOT/etc/fstab" <<EOF
# <file system>			<mount point>	<type>	<options>				<dump>	<pass>
UUID=${ROOTFS_UUID}		/		btrfs	defaults,noatime,compress=zstd:1	0	1
UUID=${BOOT_UUID}		/boot		vfat	defaults,noatime			0	2
UUID=${SWAP_UUID}		none		swap	sw					0	0
UUID=${DATA_UUID}		/vol1		btrfs	defaults,noatime,compress=zstd:1	0	2
tmpfs				/tmp		tmpfs	defaults,nosuid				0	0
EOF
echo "   ✅ fstab"

mkdir -p "$TFROOT/vol1"
echo "   ✅ /vol1 挂载点"

# ---- 2. 只禁用真正吃内存的服务（不在 fnOS 依赖链上）----
echo ">>> 2. 禁用高内存服务（保留全部 trim_* 依赖链）"
# 这些是重量级应用，禁用后不影响 Web 面板 / 初始化 / 基础文件服务
HEAVY="docker docker.socket containerd mediasrv ai_manager face_det \
       img2vec auto_thumbnailer dlcenter backup_service cloud_storage_dav \
       dsmgr libvirtd ovs-vswitchd nut-server nfs-server samba-ad-dc \
       dpdk trim_sharelink"
W="$TFROOT/etc/systemd/system/multi-user.target.wants"
S="$TFROOT/etc/systemd/system"
DISABLED=""
for s in $HEAVY; do
    removed=0
    for d in "$W" "$TFROOT/etc/systemd/system/timers.target.wants"; do
        if [ -L "$d/${s}.service" ]; then
            rm -f "$d/${s}.service"
            removed=1
        fi
    done
    if [ "$removed" = "1" ]; then
        DISABLED="$DISABLED $s"
    fi
done
echo "   已禁用:$DISABLED"

# ---- 3. 确保关键服务启用（幂等）----
echo ">>> 3. 确保 fnOS 依赖链完整"
CRITICAL="trim_main trim_nginx trim_http_cgi trim_tfa trim_init trim_connect \
          trim_sac trim_app_center trim_license trim_diskpowerd \
          trim_file_monitor trim_upload trim_raid_check trim_trashbind \
          sysinfo_service accountsrv usersrv filestor_service imagesrv \
          network_service rpc_broker"
MISSING=""
for s in $CRITICAL; do
    if [ -f "$S/${s}.service" ] && [ ! -L "$W/${s}.service" ]; then
        ln -sf "/etc/systemd/system/${s}.service" "$W/${s}.service"
        MISSING="$MISSING $s"
    fi
done
echo "   补启用:$MISSING"

# ---- 3.5 安装 zram swap ----
# 本板没有 systemd-zram-generator（/usr/lib/systemd/system-generators 里没有 zram
# 生成器），而 zram-tools 的 zramswap.service 单元文件也缺失，所以之前
# /sys/block/zram0/disksize 一直是 0 —— 启动日志里会看到 zram 创建失败。
# 内核 CONFIG_ZRAM=y，zram0 设备本身存在，只需要写 disksize + swapon。
echo ">>> 3.5 安装 zram swap（自带 unit，不依赖 zram-tools / zram-generator）"
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
if [ -f "$SCRIPT_DIR/zram-setup" ] && [ -f "$SCRIPT_DIR/systemd/zram-setup.service" ]; then
    mkdir -p "$TFROOT/usr/local/sbin" "$TFROOT/etc/systemd/system"
    install -m 755 "$SCRIPT_DIR/zram-setup" "$TFROOT/usr/local/sbin/zram-setup"
    install -m 644 "$SCRIPT_DIR/systemd/zram-setup.service" \
             "$TFROOT/etc/systemd/system/zram-setup.service"
    ln -sf /etc/systemd/system/zram-setup.service \
           "$TFROOT/etc/systemd/system/multi-user.target.wants/zram-setup.service"
    echo "   ✅ zram-setup 已安装并启用（lz4, 50% RAM, prio 100）"

    # 干掉可能存在的 zram-generator 配置（生成器没装，写它是死配置）
    rm -rf "$TFROOT/etc/systemd/zram-generator.conf.d"
    # 屏蔽 zramswap，避免以后装 zram-tools 时重复建 zram 设备
    ln -sf /dev/null "$TFROOT/etc/systemd/system/zramswap.service"
else
    echo "   ⚠️  缺少 zram-setup / zram-setup.service，跳过 zram"
fi

# ---- 4. 清理不存在的模块加载项 ----
echo ">>> 4. 清理 modules-load.d（我们没有 msr/nft_fullcone/zfs）"
for f in modules.conf trim-fullconenat-nft.conf trim-zfs.conf; do
    if [ -f "$TFROOT/etc/modules-load.d/$f" ]; then
        mv "$TFROOT/etc/modules-load.d/$f" "$TFROOT/etc/modules-load.d/$f.disabled"
        echo "   禁用 $f"
    fi
done

# ---- 5. 屏蔽原厂 LED/GPIO 服务 ----
echo ">>> 5. 屏蔽原厂硬件服务（本板不支持）"
for s in led-set set_gpio-init; do
    if [ -f "$TFROOT/usr/lib/systemd/system/${s}.service" ] || \
       [ -f "$TFROOT/etc/systemd/system/${s}.service" ]; then
        ln -sf /dev/null "$TFROOT/etc/systemd/system/${s}.service"
        echo "   mask $s"
    fi
done

# ---- 6. default target ----
if [ -L "$TFROOT/etc/systemd/system/default.target" ]; then
    ln -sf /lib/systemd/system/multi-user.target "$TFROOT/etc/systemd/system/default.target"
    echo "   ✅ default.target = multi-user"
fi

# ---- 7. 验证 ----
echo ">>> 6. 验证依赖链"
for s in trim_main trim_sac trim_http_cgi trim_tfa sysinfo_service \
         accountsrv usersrv filestor_service imagesrv; do
    if [ -L "$W/${s}.service" ]; then
        echo "   ✅ $s"
    else
        echo "   ❌ $s 未启用 ← 会导致 Web 面板 502"
    fi
done

echo
echo "══════════════════════════════════════════"
echo " 配置完成"
echo "══════════════════════════════════════════"
echo "启用服务数: $(ls "$W" 2>/dev/null | wc -l)"