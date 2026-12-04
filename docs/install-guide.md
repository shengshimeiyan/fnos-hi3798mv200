# 海思机顶盒安装 fnOS 教程

以华为悦盒 EC6109-U（Hi3798MV200 / 1GB RAM / 4GB eMMC）为例。
方法对 Hi3798MV100/MV300 等同家族 SoC 同样适用，只需换对应内核与 DTS。

## 原理

fnOS 官方只有 x86 / ARM64（Amlogic/Rockchip/Allwinner）镜像。海思盒子用**基础镜像替换法**：

```
官方 ARM64 基础镜像的 rootfs（Debian 12 + fnOS 全套）
   ↓ 原样复制到目标存储，保留所有 UUID
   ↓ 只替换内核 + DTB（换成海思的主线内核）
   ↓
用户空间 99% 直接复用，不需要移植 fnOS 本身
```

内核放在 eMMC 的 kernel 分区（p6，40MB），rootfs 放在 TF 卡（比 USB 稳定得多）。

## 一、准备工作

- TTL 串口线（必备，刷机时唯一可靠的调试通道）
- TF 卡 ≥16GB（推荐正品，廉价卡写入速度可能只有 5MB/s，会导致数据库卡死）
- 已跑通主线内核：USB / 网卡 / MMC 驱动正常（参考本项目的姊妹仓库 ec6109u-histb-research）
- 官方基础镜像：`fnnas-official-arm64-image_amlogic_1252.img.xz`
  （ophub/fnnas releases，1.79GB，md5 `6145ce7292ef1740e4c03946eb264908`）

## 二、内核必备配置

| 配置 | 原因 |
|---|---|
| `CONFIG_PCI=y` + `CONFIG_PCI_DOMAINS=y` | **最容易踩的坑**。fnOS 的 `sysinfo_service` 用 pcilib 找 GPU，没有 `/proc/bus/pci` 就退出 → `trim_main` 卡在 loading handlers → 不创建 WebSocket socket → 登录永远转圈。板子没有 PCIe 设备也没关系，只要目录存在 |
| `CONFIG_ZRAM=y` + `CONFIG_ZSMALLOC=y` | 1GB 内存跑 fnOS 必需 |
| `CONFIG_BTRFS_FS=y` / `OVERLAY_FS=y` / `NETFILTER=y` / `BRIDGE=y` / `VETH=y` / `CONFIG_IPV6=y` | rootfs 是 btrfs；Docker / 容器网络需要 |
| `CONFIG_USB_EHCI_HCD` / `OHCI` / `XHCI` / `USB_STORAGE=y` | U 盘、网卡 |
| **关闭 DRM/HDMI（VDP）** | 主线 VDP 驱动与硬件寄存器不匹配，开启会产生每秒几千次中断风暴把 CPU 拖死 |

在 DTS 中确保 `&vdp`、`&hdmi` 为 `disabled`，`&sd0`（TF 卡）为 `okay`。

bootargs 用 `root=PARTUUID=<TF卡p2>-02 rootfstype=btrfs rootwait`，
**不要写 `root=UUID=`**——无 initramfs 的内核解析不了。

## 三、TF 卡处理

分区：p1 = 512MB FAT32（boot），p2 = 剩余 btrfs（rootfs）。UUID 必须与基础镜像一致，否则 fstab 找不到分区：

```bash
mkfs.vfat -F 32 -n BOOT -i 1B802EBF /dev/mmcblk1p1
mkfs.btrfs -f -L rootfs -U 3cef772f-2378-488d-b648-afe895b114af /dev/mmcblk1p2
```

挂载基础镜像的 p2（偏移见 `docs/porting-log.md`）并整盘 rsync：

```bash
rsync -aHAX --numeric-ids /mnt/base-rootfs/ /mnt/tf-rootfs/
```

## 四、rootfs 调整

1. **fstab**：删除 btrfs 不支持的 `errors=remount-ro`，加 swap：
   ```
   /swapfile none swap sw 0 0
   ```
2. **swap**：btrfs 上必须用专用命令（普通 fallocate 的内核会拒绝 swapon）：
   ```bash
   btrfs filesystem mkswapfile --size 4G /swapfile
   ```
3. **zram**：若内核已内建，`modprobe zram` 会失败（无 .ko）。用 `/sys` 直接建并写开机服务：
   ```bash
   echo 536870912 > /sys/block/zram0/disksize
   mkswap /dev/zram0 && swapon /dev/zram0 -p 100
   ```
4. **内存优化** `/etc/sysctl.d/99-fnos-mem.conf`：`vm.swappiness=100`、`vm.vfs_cache_pressure=200`、`vm.overcommit_memory=1`
5. **精简服务**：mask 掉 30 个非必要服务（应用中心、媒体、AI、虚拟化、UPS、Samba AD、NFS 等）
6. **PostgreSQL 调优**（慢速卡必需）：`synchronous_commit=off`、`checkpoint_timeout=30min`、`full_page_writes=off`
7. **开启 SSH**：`PermitRootLogin yes`、`PasswordAuthentication yes`，启用 ssh.service
8. **串口**：用 `getty@ttyAMA0`，不要用 `serial-getty@ttyAMA0`（依赖 udev 标签，精简系统里起不来）

## 五、刷入内核

把 `firmware/kernel_fnOS_working.bin` 写入 eMMC 的 kernel 分区（p6）：

```bash
dd if=kernel_fnOS_working.bin of=/dev/mmcblk0p6 bs=1M conv=fsync
```

注意 bootargs 里的 `root=PARTUUID=` 必须与 TF 卡 p2 的 PARTUUID 一致。
若换卡后 PARTUUID 变化，可改 MBR 偏移 440 处的 4 字节磁盘签名（小端）使其匹配旧值。

## 六、启动后修复 WebSocket（关键）

fnOS 的 Web 登录走 WebSocket。原厂镜像的 socket 配置经常错，导致登录转圈。

确认正确状态：

```bash
ss -xlpn | grep trim_cgi.socket
# 正确：users:(("trim",pid,...)) —— trim 主服务在监听（它有 WebSocket 实现）
# 错误：users:(("trim_http_cgi",...)) —— 那是普通 CGI，会返回 200 "invalid token"
```

**不要**用软链接把 `trim_cgi.socket` 指向 `trim_http_cgi.socket`（我踩过这个坑）。
如果是错的，删掉 socket 后重启 `trim_main` 让它重建。

验证 WebSocket（握手必须 101）：

```bash
python3 -c 'import asyncio,websockets; ... ws://<IP>:5666/websocket?type=main'
# 成功：101，getSI 返回 {"si":"...","result":"succ"}
```

## 七、初始化

浏览器打开 `http://<盒子IP>:5666`，此时应出现**初始化向导**。

> ⚠️ **如果没出现向导、直接跳到登录框**，看专门的手册：
> **[`docs/init-fix-guide.md`](init-fix-guide.md)**
>
> 一句话定性（30 秒）：
> ```bash
> curl -s -o /dev/null -w '%{http_code}\n' \
>   http://<IP>:5666/sac/rpcproxy/v1/new-user-guide/status
> #   502 → trim_sac 没起来（多半是禁用了依赖链上的服务）
> #   401 → 后端正常，前端缓存问题，Ctrl+F5
> ```
> 最常见的根因是 `trim_sac` 启动时要求 5 个 RPC 服务就绪
> （main/sysinfo/imagesrv/filestor/network），缺一个就 panic，
> socket 不存在 → nginx 502 → 前端拿不到状态 → 退回登录页。

若报"用户名已存在"：说明有残留的调试账号，清掉：

```sql
DELETE FROM users;
```
```bash
userdel -r admin; systemctl restart usersrv
```

另外 `/home` 下的残留目录也会让前端认为"已初始化"，一并清掉：

```bash
ls -la /home/    # 有目录但没有对应 passwd 条目 = 残留
mv /home/<残留> /home/<残留>.bak
```

然后按向导创建账号即可进入主界面。

### 服务启用清单（照抄，别自己精简）

装完之后先跑这两个：

```bash
sudo ./scripts/config_tf_rootfs.sh   # 只禁高内存应用，保留全部依赖链
sudo ./scripts/check_health.sh       # 逐项校验，任何 ❌ 都会导致 502
```

**绝对不能禁用**：所有 `trim_*`、`sysinfo_service`、`accountsrv`、`usersrv`、
`filestor_service`、`imagesrv`、`network_service`、`rpc_broker`、`postgresql`。

**可以安全禁用**：`docker`/`containerd`/`mediasrv`/`ai_manager`/`face_det`/`img2vec`/
`auto_thumbnailer`/`dlcenter`/`backup_service`/`cloud_storage_dav`/`dsmgr`/
`libvirtd`/`ovs-vswitchd`/`nut-server`/`nfs-server`/`samba-ad-dc`/`dpdk`。

## 八、验证清单

```bash
sudo ./scripts/check_health.sh
```

它会检查：关键服务是否 active、三个 socket 是否存在、
`/sac/` 返回 401 还是 502、失败单元数、内存/swap/rootfs。

手动版：

```bash
systemctl is-active trim_main trim_nginx trim_http_cgi trim_tfa trim_sac \
  sysinfo_service accountsrv usersrv filestor_service imagesrv postgresql
free -m && swapon --show
curl -s -o /dev/null -w '%{http_code}' http://127.0.0.1:5666
curl -s -o /dev/null -w '%{http_code}' \
  http://127.0.0.1:5666/sac/rpcproxy/v1/new-user-guide/status   # 期望 401
```

全部 active、swap 有 zram、Web 返回 200 即成功。

## 已知不支持 / 常见坑速查

| 现象 | 原因 / 解法 |
|---|---|
| 登录一直转圈 | 内核缺 `CONFIG_PCI`，或 `trim_cgi.socket` 指向错误服务 |
| `error -71` U 盘枚举失败 | USB2 口电气不稳；存储设备插 USB3 口 |
| 数据库卡死（checkpoint 253 秒） | TF 卡写入太慢；换正品卡 + PG 调优 |
| `Invalid hashed password` / 用户名已存在 | 手动建的调试账号残留，清空重来 |
| 串口无输出 | 检查 TX↔RX 交叉、GND 共地；用 `getty@ttyAMA0` |
| rootfs 只读 | fstab 里有 btrfs 不支持的 `errors=remount-ro` |
| 服务起不来 | 1GB 内存不足；mask 非必要服务 + zram + swap |

## 完整排错记录

见 `docs/porting-log.md`（580 行，含每一步的实测数据与错误分析）。
