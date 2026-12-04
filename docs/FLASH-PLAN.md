# fnOS on EC6109U (Hi3798MV200) — 刷机方案

## 硬件与软件基线

| 项目 | 值 |
|---|---|
| 盒子 | 华为 EC6109U / Hi3798MV200 |
| eMMC | 3.7 GiB（p1-p9） |
| TF 卡 | 28.97 GiB |
| 内核 | Linux 7.4.0-rc4（自定义 mainline） |
| 内核分区 | p6 = 40 MiB |

## 分区规划

### eMMC（mmcblk0）— 保持不变

```
p1   1M    boot
p2   1M    bootargs
p3   4M    baseparam
p4   4M    pqparam
p5   4M    logo
p6  40M    kernel     ← 刷入 fnOS 内核
p7  64M    busybox
p8 512M    backup
p9 3.1G    ubuntu     ← Debian 11（保留作救援）
```

### TF 卡（mmcblk1）

```
p1  512M   BOOT   fat32   UUID=1B80-2EBF
p2    6G   rootfs btrfs   UUID=3cef772f-2378-488d-b648-afe895b114af
p3    4G   swap   linux   UUID=7612a73f-e382-4456-8c82-8a299059c7d5
p4 18.5G   data   btrfs   UUID=0a4ee37d-ff6c-432b-80f3-32682410d334  → /vol1
```

## bootargs 关键改动

```
root=UUID=3cef772f-2378-488d-b648-afe895b114af rootfstype=btrfs rootwait
```

用 **btrfs UUID** 而非 PARTUUID/设备路径：
- 插拔顺序变化不影响（TF 卡可能变 mmcblk1 或 mmcblk2）
- 格式化时指定 UUID，编译内核时即可确定

## 内核 config 改动（相对 v1 可用版本）

| 选项 | 原值 | 新值 | 原因 |
|---|---|---|---|
| `CONFIG_TUN` | m（无模块） | y | Docker / Tailscale / VPN 必需 |
| `CONFIG_PSAMPLE` | m | y | OpenVSwitch 依赖 |
| `CONFIG_OPENVSWITCH` | 未设 | y | fnOS 虚拟网络 |
| `CONFIG_VXLAN` | 未设 | y | Docker overlay 网络 |
| `CONFIG_WIREGUARD` | 未设 | y | VPN |
| `CONFIG_IP_SET` | 未设 | y | nftables 集合 |
| `CONFIG_NFT_FIB` | 未设 | y | 策略路由 |
| `CONFIG_VSOCKETS` | m | y | 容器通信 |
| `CONFIG_NET_9P` | m | y | 共享文件系统 |
| `CONFIG_IP_NF_MANGLE` | m | y | NAT |
| `CONFIG_NETFILTER_XT_MATCH_L2TP/SCTP` | m | y | VPN |

Image 大小：29.9 MB → 30.65 MB（上限 33.04 MB，余量 2.28 MB）

## 已确认的内建驱动（=y，无需模块）

```
USB:      EHCI_HCD / OHCI_HCD / XHCI_HCD
MMC:      MMC_DW
网络:     HISI_FEMAC / MT7601U / CFG80211 / BT_HCIUART
PHY:      PHY_HISI_INNO_USB2
显示:     DRM_LIMA / DRM_SIMPLEDRM / FRAMEBUFFER_CONSOLE
温度:     HI3798_THERMAL
文件系统: BTRFS_FS / EXT4_FS / VFAT_FS / OVERLAY_FS / ZRAM
```

**关键**：`BTRFS_FS=y` 是 fnOS rootfs 的硬性要求。

## 显示方案

绕开 VDP 驱动（寄存器不可写，会产生中断风暴）：

```
&vdp  { status = "disabled"; }
&hdmi { status = "disabled"; }
```

改用 `simple-framebuffer` + `simpledrm` 接管 bootloader 已建立的扫描输出：

```
framebuffer@3f69d000 {
    compatible = "simple-framebuffer";
    memory-region = <&framebuffer_region>;
};
```

Mali-450 GPU 独立工作（lima 驱动，renderD128）。

## rootfs 调整

1. **fstab**：rootfs + boot + swap 分区 + `/vol1` 数据卷
2. **禁用服务**（1GB 内存跑不动全套）：
   `trim_app_center` `trim_sac` `trim_sharelink` `mediasrv` `imagesrv`
   `ai_manager` `face_det` `img2vec` `auto_thumbnailer` `dockermgr`
   `libvirtd` `ovs-vswitchd` `nut-server` `nfs-server` `samba-ad-dc`
3. **zram**：512MB（压缩比 3:1，等效 1.5GB swap，比 swapfile 快 10 倍）
4. **default.target = multi-user**（不启动图形界面）

## 恢复路径

### 如果 fnOS 起不来

1. **串口（TTL）**：115200 8N1，可看 U-Boot 和内核日志
2. **改回 eMMC Debian**：重刷 p6 为 `backup/p6_kernel_working_1204_1934.img`
   （bootargs 是 `root=/dev/mmcblk0p9`，启动 eMMC p9 的 Debian 11）
3. **原厂 recovery**：U 盘刷 `usbflash-debian11.zip`

### 备份位置

```
/home/guigui/fnos-ec6109u/backup/
  p6_kernel_working_1204_1934.img   40MB  你的可用内核（完整 p6）
  Image_working                     29.9MB
  uImage_working                    29.9MB
  config_working                    214KB
```

## 已知限制

| 问题 | 状态 |
|---|---|
| FN Connect（飞牛内网穿透） | ❌ pxy 二进制缺 `trimrpc.defaultInit()` 调用，panic 退出码 2。需官方修复 |
| 硬件视频解码（VDH） | ❌ 寄存器窗口不可用，保持 disabled |
| VDP/HDMI 输出 | ❌ 中断风暴，保持 disabled。用 simplefb 替代 |
| 内存 | 1GB，必须禁用大部分 fnOS 服务 |
| eMMC 容量 | 3.1GB，装不下 fnOS，必须用 TF 卡 |

## 外网访问替代方案

1. **公网 IPv6 直连**：盒子有 `2408:822a:...` 地址
2. **Tailscale**：`CONFIG_TUN=y` 已就绪
3. **DDNS + IPv6**：fnOS 自带 DDNS（阿里云/DNSPod）
