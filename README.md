# fnOS on 华为悦盒 EC6109-U (Hi3798MV200)

在华为悦盒 EC6109-U/M 机顶盒（HiSilicon Hi3798MV200，1GB RAM / 4GB eMMC）上成功运行
**飞牛 fnOS**（ARM64 版）。这是首个在海思 Hi3798MV200 机顶盒上跑通 fnOS 主界面的移植。

> 基于 ophub/fnnas 的 ARM64 基础镜像 + 自建主线内核（Linux 7.4.0-rc4）。
> 仅用于技术研究与设备维护。

## 最终成果

| 项目 | 状态 |
|---|---|
| 内核 | Linux 7.4.0-rc4（主线，全内建驱动）✅ |
| 系统 | fnOS（Debian 12 bookworm 基础）✅ |
| Web 面板 | http://192.168.1.6:5666 正常进入主界面 ✅ |
| WiFi | mt7601u / RTL8710BU 等 ✅ |
| 蓝牙 | CSR USB 适配器，经典蓝牙 ✅ |
| 网络/存储 | 有线、TF 卡、U 盘、Samba 共享、下载中心 ✅ |
| 音频/视频硬解 | ❌ 主线性价比低，未启用 |

## 硬件与限制

- **SoC**: Hi3798MV200（4× Cortex-A53，arm64）
- **内存**: 1GB（实际可用约 975MB）+ 4GB 磁盘 swap + 512MB zram（lz4，优先级 100）
- **存储**: eMMC 4GB（内核在 p6，原 Debian 在 p9）+ TF 卡 29GB（fnOS rootfs，btrfs）
- **显示**: 无（主线 DRM/HDMI 驱动与硬件寄存器不匹配；VDP 已禁用以消除中断风暴）
- **GPU/硬解**: 不可用（主线无 Mali 驱动；VDH 解码器寄存器不响应）
- **虚拟化**: 不可用（BL31 以 EL1 启动内核，EL2/HYP 不可用）

## 目录

```text
firmware/kernel_fnOS_working.bin  可直接写入 eMMC p6 的内核镜像（29.7MB，md5 9d7f090f...）
kernel/config_final               对应内核配置
kernel/ec6109u.dts                对应板级 DTS
docs/porting-log.md               完整移植记录（580 行，含所有踩坑与创新解法）
scripts/                          刷机与调试工具
rootfs/fstab-and-sysctl.txt       rootfs 关键配置
```

## 关键移植方法（详见 docs/porting-log.md）

1. **基础镜像替换法**：下载 ophub 的 fnOS Amlogic 基础镜像，解包后把 rootfs 原样
   rsync 到目标盘（保留所有 UUID），只换内核 + DTB。用户空间 99% 复用。
2. **内核 `CONFIG_PCI=y`**：板子虽然没有 PCIe 设备，但 fnOS 的 sysinfo_service 用
   pcilib 找 GPU，缺 `/proc/bus/pci` 会直接崩溃，连锁导致 WebSocket 502、登录转圈。
3. **`/run/trim_cgi.socket`**：这是 `trim` 主服务（WebSocket 端点）的 socket，
   不是 `trim_http_cgi.socket`（普通 CGI，对所有请求返回 200 invalid token）。
4. **内存优化**：1GB 跑 fnOS 全家桶必须精简——mask 掉 30+ 个非必要服务
   （应用中心/媒体/AI/虚拟化等），PostgreSQL 调优减少磁盘写放大，
   加磁盘 swap + zram。

## 刷机步骤（概要）

1. TF 卡分两区：p1 = 512MB FAT32（UUID `1B80-2EBF`），p2 = 剩余 btrfs
   （UUID `3cef772f-2378-488d-b648-afe895b114af`）。
2. 从 fnOS 基础镜像的 p2  rsync 全部内容到 TF 卡 p2，保留权限/UUID。
3. 把 `firmware/kernel_fnOS_working.bin` 写入 eMMC p6（40MB 分区）：
   ```bash
   dd if=kernel_fnOS_working.bin of=/dev/mmcblk0p6 bs=1M conv=fsync
   ```
4. bootargs 用 `root=PARTUUID=<TF卡p2的PARTUUID> rootfstype=btrfs rootwait`。
5. 开机后浏览器访问 `http://<盒子IP>:5666`，按向导完成初始化。

## 致谢

- ophub/fnnas — fnOS ARM64 基础镜像
- hataketsu/hi3798mv300-mainline — Hi3798 主线内核 PHY 寄存器参考
- Linux mainline 社区

MIT License. 仅供技术研究。
