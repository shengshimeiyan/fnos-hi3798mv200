# rootfs 侧改动（不在内核镜像里，重装系统后需重做）

## 1. 根分区可写
`/etc/fstab` 里原本只有 `tmpfs /tmp`，没有根分区条目，
导致 `systemd-remount-fs.service` 空转、`/` 一直是只读。追加：

    /dev/mmcblk0p9  /  ext4  defaults,noatime  0  1

## 2. 去掉「日志写 U 盘」调试服务
`dumplog.service`（`Before=multi-user.target`、`TimeoutStartSec=180`）是
没有串口时的调试手段，会把开机卡 3 分钟：

    systemctl disable dumplog.service
    # 并从 sysinit.target.wants 移除

## 3. 无线网卡固件 + 自动重绑
`mt7601u` 是内建驱动，probe 发生在 rootfs 挂载前，拿不到固件：

    mkdir -p /lib/firmware
    # 放入 mt7601u.bin (45412 字节)
    # 从 https://raw.githubusercontent.com/RPi-Distro/firmware-nonfree/master/mediatek/mt7601u.bin

并安装 oneshot 服务在 rootfs 就绪后重绑：
`/usr/local/sbin/mt7601u-rebind.sh` + `/etc/systemd/system/mt7601u-rebind.service`
（`After=local-fs.target`，遍历 /sys/bus/usb/devices 找 148f 设备并 bind）

## 4. 串口登录（保留）
`getty@ttyAMA0.service` 已启用，提供不依赖网络的登录通道。
不要换成 `serial-getty@ttyAMA0`：它依赖 `dev-ttyAMA0.device`，
精简系统的 udev 不打标签，会起不来。

## 5. DNS（盒子自身 DNS 曾失效）
`systemd-resolved` 空转导致 `Temporary failure resolving`。
停用它并把 `/etc/resolv.conf` 写成实体文件（含 nameserver）。

## 实测结果（重启后自动生效）
启动 34 秒 / 有线 OK / TF OK / U盘 OK / 无线 phy1 / OHCI OK / 失败单元 0

## 6. WiFi 连接配置（已验证可用）
`/etc/wpa_supplicant/wpa_supplicant-wlan0.conf`：

    ctrl_interface=/run/wpa_supplicant
    network={
        ssid="101"
        psk=<64位十六进制 PSK 哈希>
    }

手动连接：

    ip link set wlan0 up
    wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant/wpa_supplicant-wlan0.conf
    dhclient wlan0

注意：eth0 与 wlan0 在同一网段（192.168.1.0/24），默认路由默认只在 eth0。
要让流量走无线，需调整 metric：

    ip route del default via 192.168.1.1 dev eth0
    ip route add default via 192.168.1.1 dev eth0 metric 500
    ip route add default via 192.168.1.1 dev wlan0 metric 100

### MT7601U 实测数据
- 关联：SSID 101，信道 6 (2437MHz)，信号 -27 dBm
- 协商速率：RX 65.0 MBit/s (MCS7) / TX 52.0 MBit/s (MCS5)
- DHCP：192.168.1.9/24
- 网关 ping：0% 丢包，avg 5.3ms
- 外网 ping 223.5.5.5：0% 丢包，avg 16.8ms
- HTTP 下载：438 KB/s

## 7. TP-LINK 无线网卡（Realtek RTL8710BU 芯片）

### 问题 1：零 CD 模式（设备 ID 0bda:1a2b → 0bda:b711）
网卡冷启动先枚举成 U 盘（`0bda:1a2b`，产品名 "DISK"，Interface Class=08），
必须发 SCSI eject 才变成 WiFi 设备（`0bda:b711`）。开机不会自动切换。

    apt-get install usb-modeswitch usb-modeswitch-data
    cat > /etc/udev/rules.d/99-realtek-modeswitch.rules <<'EOR'
    ACTION=="add", SUBSYSTEM=="usb", ATTR{idVendor}=="0bda", ATTR{idProduct}=="1a2b", RUN+="/usr/sbin/usb_modeswitch -v 0bda -p 1a2b -K"
    EOR

注意 `-K`（SCSI eject）有效，`-R`（reset）无效。
切换后设备号变 0bda:b711，产品名变 "802.11n WLAN Adapter"，接口类变 ff。

### 问题 2：缺固件
芯片是 RTL8710BU（rtl8xxxu 驱动），需要 rtlwifi/rtl8710bufw_UMC.bin：

    mkdir -p /lib/firmware/rtlwifi
    curl -o /lib/firmware/rtlwifi/rtl8710bufw_UMC.bin \
      https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtlwifi/rtl8710bufw_UMC.bin
    # 22654 字节, md5 8d52a29092895cd06122518890ecc479

缺固件时 dmesg 报：`Direct firmware load ... failed with error -2` /
`probe with driver rtl8xxxu failed with error -11`

### 注意：接口名
systemd 可预测命名会把它改成 `wlxf46d2fb5d610`，不是 wlan0。
找无线接口用：`for i in /sys/class/net/*/; do [ -d $i/wireless ] && basename $i; done`

### 实测
SSID 101，信道 6，-32 dBm，RX 65.0 MBit/s MCS7 / TX 39.0 MBit/s MCS4，
DHCP 192.168.1.11，外网 ping 0% 丢包，HTTP 下载 200 成功。

## 8. USB 蓝牙（CSR 0a12:0001）

内核原本 `CONFIG_BT=m` / `CONFIG_BT_HCIBTUSB=m`，但盒子**没有 /lib/modules**，
模块加载不了，`/sys/class/bluetooth` 永远是空的。已改为内建：

    CONFIG_BT=y  CONFIG_BT_HCIBTUSB=y  CONFIG_BT_RFCOMM=y  CONFIG_BT_HCIUART=y

结果：btusb 绑定 3-1:1.0 / 3-1:1.1，hci0 起来，
BD Address 04:7F:0E:57:6D:21，hciconfig 显示 UP RUNNING，零错误。

    apt-get install --no-install-recommends bluez    # 提供 hciconfig/bluetoothctl
    rfkill unblock bluetooth; hciconfig hci0 up

dmesg 里 `CSR: Unbranded CSR clone detected; adding workarounds` 是正常的，
这类克隆芯片都这样。**不支持 BLE 4.0**（`hcitool lescan` 报 Input/output error），
经典蓝牙（SPP/A2DP/HID）可用。

## 9. OHCI 控制器间歇性死亡 → 已用端口分配规避

**最终方案（已验证 3/3 次启动稳定）**

    USB3 口（xHCI 1-1）  →  蓝牙适配器 (0a12:0001, 12Mbps 全速)
    USB2 口（EHCI 3-1/4-1）→  TP-LINK 网卡 (0bda:b711, 480Mbps 高速)

三次重启：蓝牙始终 1-1@12M、网卡始终 EHCI@480M、hci0 与 wlxf46d2fb5d610
都在、`HC died` 全为 0。OHCI 完全不被使用，间歇性死亡问题不再触发。

**结论：把蓝牙适配器插 USB3 口（xHCI）即可完全绕开。实测正常。**
xHCI 原生支持全速设备（不需要伴随控制器），蓝牙在 xHCI 上
hci0 UP RUNNING、复位正常、RX/TX 零错误、runtime=active 不挂起。
配合 WiFi 网卡插 USB2 口（高速走 EHCI），OHCI 完全不被使用，问题不发生。

以下为排查记录。

约 1/4 的启动里，OHCI 控制器在开机约 15 秒后死掉：

    ohci-platform f9880000.usb: frame counter not updating; disabled
    ohci-platform f9880000.usb: HC died; cleaning up
    usb 3-1: USB disconnect, device number 2

影响：挂在 USB2 口上的**全速设备**（蓝牙适配器）掉线。
不影响高速设备（WiFi 在 xHCI，U 盘在 EHCI）和网络。

已排除：
- 时钟：clk_u2_48m 使能 2 次、48000000Hz、prepared=Y，正常
- autosuspend：蓝牙设备一直 runtime=active，未挂起
- probe 顺序：成功/失败与 OHCI/EHCI 谁先 probe 无关
- 复位共享：两个驱动都只用 reset_control_deassert()，不会互相拉低
- PHY 写入地址：port*0x400 + addr*4，与反汇编一致

已尝试未解决：把 PHY 初始化序列改成每个控制器只跑一次（原代码按端口跑两遍）。

复现判定：`dmesg | grep -c "HC died"`，1 表示这次启动失败了。

**规避方案**：蓝牙适配器插 USB3 口（xHCI 原生支持全速设备，完全不过 OHCI），
WiFi 网卡插 USB2 口（高速，走 EHCI）。这样 OHCI 不被使用，问题不发生。


## 10. USB2 热插拔：已用 udev 规则修复（不改内核）

> **⚠️ 本节根因判断已被第 19 节修正，请先读第 19 节。**
> 4.4 原厂内核下根 hub 同样处于 `auto/suspended`，热插拔却 15/15 全成功，
> 证明「根 hub 被 runtime PM 挂起」**不是根因**。本节的 udev 规则最多只
> 缓解了「插入后完全无 dmesg 事件」这一表征；7.4 下真正的枚举失败
> （`error -71` / `unable to enumerate`）它并不能解决，问题在 PHY 初始化
> 序列或 EHCI 的 UTMI 时钟门控。本节其余内容作为排查记录保留。

### 症状
开机后往 USB2 口（EHCI/OHCI）插入设备，端口状态一直 `not attached`，
dmesg 无任何事件，必须 unbind/bind 控制器才认出来。xHCI 口热插拔正常。

### 根因（有实测证据）
1. **根 hub 被 runtime PM 自动挂起**：空闲即挂起，其 status URB 随之撤销。
   `usb_hcd_poll_rh_status()` 在 `hcd->status_urb == NULL` 时只执行
   `set_bit(HCD_FLAG_POLL_PENDING)`，**变化不会送到 hub 线程**。
   xHCI 根 hub 因为有设备所以一直 `active`，这就是它正常的原因。
2. **硬件从不置 PCD**：实测 `USBSTS = 0008 FLR`（无 PCD），而
   `PORTSC = 001803 CSC CONNECT`（CSC 已置）。所以也不能靠端口变化中断。

手动 `echo on > .../usb4/power/control` 后，端口变化立刻被处理
（CSC 被清除），证明通知链路本身是通的，缺的只是"根 hub 别睡着"。

### 解法（只用 udev，不动内核）
`/etc/udev/rules.d/99-usb2-root-hub-awake.rules`：

    ACTION=="add|change", SUBSYSTEM=="usb", DEVPATH=="*/f9880000.usb/usb[0-9]*", ATTR{power/control}="on"
    ACTION=="add|change", SUBSYSTEM=="usb", DEVPATH=="*/f9890000.usb/usb[0-9]*", ATTR{power/control}="on"

`f9880000.usb` = OHCI，`f9890000.usb` = EHCI。用 DEVPATH 匹配控制器平台
设备，避免 `usbN` 编号每次启动变化。

### 实测结果（已验证）
拔插后 8 秒内全自动完成，全程无需人工：

    usb 4-1: new high-speed USB device number 4 using ehci-platform
    usb 4-1: idVendor=0bda, idProduct=1a2b  Product: DISK     ← 零CD模式
    usb 4-1: USB disconnect                                   ← udev 规则切换
    usb 4-1: new high-speed USB device number 5
    usb 4-1: idVendor=0bda, idProduct=b711  802.11n WLAN Adapter
    RTL8710BU ... Firmware revision 16.0                      ← 固件加载
    rtl8xxxu 4-1:1.0 wlxf46d2fb5d610: renamed from wlan0

通过热插拔进来的网卡实测可用：SSID 101 / -31 dBm / 65↓ 39↑ MBit/s /
IP 192.168.1.11 / 外网 0% 丢包 / HTTP 下载 200。

重启后规则自动生效（`usb3`/`usb4` 均为 `active/on`），两个设备正常枚举。

### 排查中踩的坑（重要）
- **`if (pdata == &ehci_platform_defaults && dev->dev.of_node)` 这个块在本板
  永不执行**，往里加代码不会生效。判据：`/sys/bus/usb/devices/usb4/power/control`
  若是 `auto` 而非 `on`，说明块内 `pm_runtime_forbid()` 没跑到。
- **改 `ehci-platform.c` 时误删了 `has-transaction-translator` 的判断头**，
  使 `hcd->has_tt = 1;` 变为无条件执行。`has_tt` 一置上，USB 核心会让 EHCI
  自己枚举全速设备而不交给伴随 OHCI，出现
  `new full-speed USB device ... using ehci-platform` + `error -71`。
  这个现象一度被误判成"供电余量不足"。已回退，`ehci-platform.c` 为原版。
- 因此 `ehci-platform.c` 和 PHY 驱动现在都**没有任何本项目新增改动**，
  热插拔能力完全来自上面那条 udev 规则。

### 其他项目检索结论
- `hataketsu/hi3798mv300-mainline`（唯一的主线移植参考）：**无**任何
  EHCI/根 hub/热插拔补丁，只有 PHY setup 序列那个补丁。
- `glinuz/hi3798mv100`、`07bug/HiSTBLinuxV100R005C00SPC060`、
  `teasiu/hi-op`：均为厂商 4.4 内核 SDK 或 OpenWrt 构建配置，
  USB 驱动体系不同，不适用。
- 上游内核无 Hi3798MV200 EHCI 的热插拔 workaround。
- 结论：**无现成方案可抄**，本 udev 规则是本项目自行定位后得出的解法。


## 12. 蓝牙配对：可被发现 + 可配对（无头设备必须装 agent）

### 症状
手机能搜到设备，点配对就失败。bluetoothd 日志：

    src/device.c:new_auth() No agent available for request type 2
    device_confirm_passkey: Operation not permitted

`request type 2` = SSP 的 ConfirmPasskey（数字比对）。手机要求盒子确认一个
六位码，而盒子上没有注册配对代理，bluetoothd 无处转发，只能拒绝。
`bluetoothctl` 只在**交互式**运行时自带 agent，写成服务/脚本时没有。

### 解法
1. 配对代理（关键）：

       apt-get install bluez-tools        # 提供 /usr/bin/bt-agent
       # /etc/systemd/system/bt-agent.service
       [Service]
       Type=simple
       ExecStart=/usr/bin/bt-agent --capability=NoInputNoOutput
       Restart=on-failure
       [Install]
       WantedBy=multi-user.target

   `NoInputNoOutput` 让 SSP 降级为 Just Works，无头设备不需要确认码。
   启动后日志应出现 `Agent registered` / `Default agent requested`。

2. 名字 / 可发现 / 可配对（`/usr/local/sbin/bt-discoverable.sh`）：

       hciconfig hci0 up
       hciconfig hci0 class 0x000104          # 电脑/桌面，否则 class 为 0
       hciconfig hci0 piscan
       bluetoothctl power on
       bluetoothctl system-alias histb-nas
       bluetoothctl discoverable-timeout 0    # 默认 180 秒后自动关闭可发现
       bluetoothctl discoverable on
       bluetoothctl pairable on               # 必须在 discoverable 之后，否则被清掉

   注册成 `bt-discoverable.service`（oneshot，`After=bluetooth.service`）。
   同时 `/etc/bluetooth/main.conf` 里设 `Name = histb-nas`、`Class = 0x000104`。

3. 让已配对设备免重复配对：

       bluetoothctl trust <MAC>

### 验证
    bluetoothctl devices            # 能看到设备
    bluetoothctl info <MAC>         # Paired: yes / Trusted: yes
    ls /var/lib/bluetooth/*/<MAC>/info   # 含 [LinkKey] Key=...

实测两台手机配对成功，链路密钥已持久化到 `/var/lib/bluetooth/`。

### 注意
- `hciconfig hci0 up/reset` 之后 name 和 class 会被控制器重置，所以脚本里要重设。
- 本模块不支持 BLE（`hcitool lescan` 报 `Set scan parameters failed`，
  dmesg 里 `Opcode 0x2037 failed: -38` = ENOSYS）。手机蓝牙设置里的普通扫描
  走经典 inquiry，不受影响。
- 只有经典蓝牙：能发现、配对、连接，但**不能出声**——裁剪内核时 `CONFIG_SND`
  关掉了，要做蓝牙音箱需另加 ALSA/A2DP sink。


## 13. DRM/HDMI 显示输出：已启用，VDP 已救活，但还没出画面

### 已启用
- 内核：`CONFIG_DRM=y`、`CONFIG_DRM_HISTB_VDP=y`、`CONFIG_DRM_HISTB_HDMI=y`
  （体积 22.28MB → 21.88MB 级别只增 ~648KB，40MB 分区余量充足）
- DTS：`&vdp`、`&hdmi` 均 `status = "okay"`
- `CONFIG_DRM_LOAD_EDID_FIRMWARE=y` + `CONFIG_EXTRA_FIRMWARE="edid/xmi.bin"`
  + 内核参数 `drm.edid_firmware=HDMI-A-1:edid/xmi.bin`
  （EDID 必须编进内核：连接器 0.4s 就 probe，早于 rootfs 挂载）

结果：`/dev/dri/card0` 出现，连接器 `card0-HDMI-A-1` 检测到显示器（HPD 正常），
EDID 读出 20 个模式（首选 3440x1440@50，另有 1920x1080@60 等）。

### 关键修复：CRG54 bit30 不是"释放 VOU"，而是把 VOU 按在复位里
症状：VDP 寄存器文件读回全 0，`vblank wait timed out`，TMDS 时钟不配置。

排查路径（都留下了否证）：
- CRG54 写入有效？——读回与写入一致，✅ 排除
- CRG54 值不对？——强制写成 vendor 值 `0x400d0019`，仍读 0，✅ 排除
- CRG `0x34c` bit29（VOU 复位）极性反了？——清除/置位两种极性都试，仍读 0，✅ 排除
- 电源域？——DT 无 power-domain，内核无 hisi genpd，✅ 排除

**决定性证据来自厂商 fastboot**：在 U-Boot 提示符下用 `md.l` 直接读物理内存：

    fastboot# md.l 0xf8cc0000 8
    f8cc0000: 8380000b 03000177 00000000 00000000    ← VDP 窗口有响应
    fastboot# md.l 0xf8a220d8 1
    f8a220d8: 8601004d                              ← bit4=0, bit30=0
    fastboot# md.l 0xf8a2234c 1
    f8a2234c: 01307fcf                              ← 与我们完全相同

对比发现我们唯一的差异是 `reset_release()` 会**置起** `CRG54_VOU_SRST_REQ (bit30)`。
改成**清除**后：

    vdp4mark: resumed, VOCTRL 8380000b   ← 与 U-Boot 的 0x8380000b 一字不差

VDP 中断从 0 变成有效，时序寄存器被正确编程，`vblank wait timed out` 消失。
驱动原注释判断反了（它认为该位含义与 reset 框架的 assert 相反）。

### 仍未出画面（下一步方向）
点屏后 `intf`（`MV310_INTF_HDMI_CTRL` 0xc600）仍读 0，而驱动在
`histb_vdp4_crtc_setup_timing()` 里明明写过 `MV310_INTF_HDMI_RGB`；
同时 `DHD0 CTRL`(0xc200) 读 0，时序值却出现在 `DHD1` 那组偏移上。
说明**驱动对 mv200 的寄存器偏移假设与实际布局不符**（源码注释里能看到它
在 mv200 / mv310 两套 header 之间反复推测）。要继续就得逐寄存器对照重写
这段，属于驱动开发而非配置工作。

### 有用的调试手段（本次总结）
- `/dev/mem` 在本板**读不了 MMIO**（主线与厂商 4.4 内核都是 `Bad address`；
  厂商 busybox 的 dd 还是 32 位偏移，`0xf8cc0000` 直接溢出）。
  要拿硬件基准值，走 U-Boot：断电重启时持续发 Ctrl+C 抢提示符，
  然后用 `md.l <addr> <count>`。脚本见 `/home/guigui/uboot_md.py`。
- 驱动自带的 `vdp4mark` 会打印 `VOCTRL/HD_CTRL/INTMSK`，是判断 VDP 是否活着的
  有效指标；`VDPVERSION1 (0x10)` 在本板**在 vendor 下也读 0**，不是有效判据。
- 想让模式常驻需要 DRM 客户端一直持有 framebuffer；`modetest -s` 退出后
  framebuffer 被移除、CRTC 关闭、中断停止。长期方案是开
  `CONFIG_DRM_FBDEV_EMULATION` 或跑一个 compositor。


### 后续补充：VDP 对本内核「只读不写」（本次停在这里的原因）

现象（探测代码写在两个不同时机，结论一致）：

    probe 阶段（像素时钟未开）：
      写 0xa5a50001 到 0xc204 → 读回 0x00000000
      全范围 0xc000-0xc800 都搜不到该值
    模式设置之后（像素时钟已跑 148.5MHz）：
      写 0x40 到 MV310_INTF_HDMI_CTRL (0xc600) → 读回 0x00000000
      写 0x1a2b0001 到 0xc204 → 读回 0
      0xc400 仍是 bootloader 的 0x80008000

即：**读得到 bootloader 遗留值，写进去的值不生效，且与像素时钟状态无关。**

由此解释了两个现象：
- 不碰 VDP 时屏幕能显示 bootloader 的开机 logo（"小盒子大世界"），
  底部约 1/3 乱码是因为那块 framebuffer 已被内核回收重用。
- 一旦 `modetest` 设模式就"无信号"：VDP 写不进去，但 **HDMI 驱动
  （另一块 0x8ce0000）的写入是有效的**，它重新配置发送器，反而破坏了
  bootloader 原本正常的 TMDS 输出。

两个待验证方向（继续时需要从这里入手）：
1. **影子寄存器/双缓冲**：读返回"生效副本"，写进"工作副本"，
   需要 REGUP 或 VSYNC 才搬过去。`DHD_CTRL_REGUP` 位存在但没触发成功。
2. **安全态保护**：bootloader 在 EL3，可能把 VDP 配成仅安全态可写。

继续需要完整寄存器级逆向，不是一两个实验能收敛的，故本次停在此处。
保留的实际改进：bit30 修复（VDP 从完全不可读变成可读，读数与 vendor 一致）。


## 14. 硬件视频解码（VDEC）：驱动已启用但硬件块不响应，暂缓

### 配置现状
内核已编译进：`CONFIG_MEDIA_SUPPORT=y`、`VIDEO_DEV=y`、`V4L_MEM2MEM_DRIVERS=y`、
`CONFIG_VIDEO_HISTB_VDEC=y`（v5 后端对应 HiVDHV5R6C02，即 hi3798mv200h，
支持 H.264/HEVC/MPEG-2/MPEG-4/H.263，V4L2 **stateless** 接口）。

**DTS 的 `&vdec` 保持 `disabled`**：驱动能加载，但 VDH 块寄存器窗口对本内核
始终读回 0、写入被丢弃，probe 必然超时。打开它只会每次启动白报一个错误。

### 这轮查实并修正的（有实测依据）

**1. 树里那句注释是错的。** 厂商 CRG 头文件
`msp/drv/hdmi/hdmi_2_0/product/hisiv100/regs/hdmi_reg_crg.h` 给出 CRG30 权威布局：

    bit 0    vdh_cken          时钟使能
    bit 1    vdhdsp_cken       DSP 时钟使能
    bit 4    vdh_all_srst_req  软复位（全部）
    bit 5    vdh_scd_srst_req  SCD 软复位
    bit 6    vdh_mfd_srst_req  解码核软复位
    bits 9:8 vdh_clk_sel       时钟源选择
    bits 17:12 vdhclk_skipcfg / bit 17 vdhclk_loaden

树上原来的注释写「CRG30 没有任何 enable 和 reset 字段」，**完全说反了**。
已在 `histb_vdec_v5_clock_select()` 里修正为：置 bit0|bit1、清 bit4-6。

**2. bootloader 交接值**（U-Boot `md.l 0xf8a22070 8`）：

    f8a22070: 00000002 0000000a 00000070 00000010
    f8a22080: 00000000 00000010 00000010 00000010
    → CRG30 = 0x00000070（两个时钟都关、三个复位都按着）

注意 dtsi 注释说「CRG30 读 0x300」也是错的，实测是 0x70。

**3. CRG 寄存器地图**（厂商 `hi3798mv200-clock.h`）：

    PERI_CRG30_VDH            0x0078
    PERI_CRG84_PLL_LOCK       0x0150   → 实测 0x7f，7 个 PLL 全锁定
    PERI_CRG85_SW_READBACK    0x0154   → bits30:29 = vdh_clk_seled
    PERI_CRG93_VDH_RST_READBACK 0x0174 → 实测 0

**4. 排除的路径**（都做了实验）：

| 假设 | 结果 |
|---|---|
| 基址 `0x8c30000` 错 | ❌ 厂商 `sysconfig.h: VDM_REG_PHY_ADDR 0xf8c30000`，且厂商 DTS 里 `vdec_vdh` 也是 SPI 95，交叉印证 |
| 时钟门未开 | ✅ 已修正，CRG30 `0x70 → 0x03` 写入确认生效 |
| 复位未放 | ✅ 已修正，bit4-6 清零 |
| PLL 未锁定 | ❌ `PLL_LOCK=0x7f` |
| 时钟选择握手失败 | ❌ sel 0/1/2/3 全部 ack 成功 |

**但块内寄存器（CLKSEL 0xf804 / RESET 0xf80c / RST_STATE 0xf810）始终读 0。**

### 剩余最可能的解释：安全态（TrustZone）门控
厂商 DTS 的中断名列表里 VDH 有 `_safe` 系列：

    "vdec_vdh"        95      ← 非安全
    "vdec_vdh_safe"   105     ← 安全态
    "vdec_scd_safe"   106
    "mmu_vdh_safe"    148

说明这块硬件被划分了安全/非安全两条通路。若 BL31 把 VDH 配成仅安全态可访问，
非安全内核读它恒 0、写全丢——与观察完全一致。验证需要读 TZC 保护配置或从
BL31 侧入手，超出普通驱动调试范围。

### 继续时需要从这里开始
1. 读 TrustZone/TZC 保护配置，确认 VDH 是否被划为安全态
2. 或取得厂商那份 vdec 内核模块（本 SDK 里没有：`drivers/clk/hisilicon/` 整个
   目录都缺失，只在 dt-bindings 里留下 `PERI_CRG30_VDH` 等寄存器偏移）
3. 厂商 VDH 驱动本体在 `msp/drv/vfmw/vfmw_v5.0/product/Hi3796MV200/…/HiVDHV5R6C1/`，
   `VDH_Init_Hardware` 只是分发器，真正的 CRG/PLL 初始化在注册它的回调里

## 15. 无线网卡重绑脚本要按驱动匹配，不能写死 VID

同一个芯片会出现在不同厂商名下：mt7601u 在内核里既有 `148f:7601`（Ralink）
也有 `2717:4106`（小米，厂商标识 MediaTek）。原来的
`/usr/local/sbin/mt7601u-rebind.sh` 按 `idVendor = 148f` 过滤，换了小米网卡就
匹配不上，rootfs 就绪后不会重绑，表现为「网卡在但没有 phy、没有 wlanX」。

已改为按**驱动列表 + 未绑定接口**匹配，与 VID 无关：

    DRIVERS="mt7601u rtl8xxxu mt76x0u mt76x2u rtw88_8822bu rtw88_8822cu rtw88_8821cu rtw88_8723du"
    for d in /sys/bus/usb/devices/*/; do
        name=$(basename "$d")
        case "$name" in *:*|usb*) continue ;; esac
        [ -e "/sys/bus/usb/devices/$name:1.0/driver" ] && continue
        for drv in $DRIVERS; do
            [ -d "/sys/bus/usb/drivers/$drv" ] || continue
            echo -n "$name:1.0" > "/sys/bus/usb/drivers/$drv/bind" 2>/dev/null && break
        done
    done

实测：解绑后跑脚本，`phy2` 与接口 `wlx8cbebe110661` 自动回来，连接
SSID 101 / -23 dBm / 65 MBit/s / IP 192.168.1.12 / 外网 0% 丢包。


## 16. fnOS 移植成功（rootfs 在 TF 卡）

### 最终架构
```
eMMC p6 (40MB)      内核 Linux 7.4.0-rc4（含 btrfs/overlayfs/netfilter/ipv6 等全部内建）
eMMC p7/p8/p9       原 Debian 11 不动（保留作救援/调试系统）
TF 卡 mmcblk1p1     512M vfat  UUID=1B80-2EBF    → /boot
TF 卡 mmcblk1p2     14.3G btrfs UUID=3cef772f-2378-488d-b648-afe895b114af → /
                     PARTUUID=a2b8cd4b-02
```

### 移植方法（镜像替换法，参考 wenwen3568/fnnas-hisilicon）
1. 官方 fnOS ARM64 基础镜像（ophub amlogic 1252，1.79GB，md5 6145ce72...）
2. 解压 4.12GB，p2 是 btrfs rootfs（压缩后实际 2.1GB）
3. dd 整镜像到目标盘（UUID 原样保留）或 rsync 分区内容到新盘
   （rsync 后要用 mkfs.btrfs -U 指定相同 UUID，vfat 用 mkfs.vfat -i）
4. fstab 无需改动——两分区 UUID 与镜像一致
5. 内核 bootargs 用 root=PARTUUID=xxx-02 rootfstype=btrfs rootwait

### 关键坑（全部实测踩过）
1. **root=UUID= 不行**：无 initramfs 内核只认 PARTUUID 或 /dev/xxx。
   串口 panic 日志会打印 "List of all bdev partitions" 含 PARTUUID，
   直接抄即可。
2. **btrfs 不支持 errors=remount-ro**：fstab 若带该选项，
   systemd-remount-fs 失败 → rootfs 永远只读 → trim_main 写日志
   SIGABRT 循环崩溃。去掉即可。
3. **USB 盘做 rootfs 不可靠**：这块板 USB 枚举不稳，读盘过程中
   Sense Key 0x6/ASC 0x28（设备重枚举）→ btrfs EIO → panic。
   启动还会随机完全枚举不到。TF 卡（MMC 控制器）则完全稳定。
4. **fnOS sshd 默认不开**：需在 Web 界面（5666 端口）初始设置后手动开启。
5. **fnOS root 有真实密码**：串口默认密码登录不进去（需重置或 Web 设置）。

### bootargs 最终版
root=PARTUUID=a2b8cd4b-02 rootfstype=btrfs rootwait console=ttyAMA0,115200 ...
（其余与 Debian 11 相同：mem=1G mmz=ddr,0,0,256M vmalloc=500M ip=...）

### 剩余问题
- TF 卡（杂牌）rsync 后有 btrfs csum 错误（ino 2480 corrupt）。不影响
  启动和 Web UI，但建议换正品卡并重新 rsync。
- /boot 分区（TF p1）内容未放置内核——内核在 eMMC p6，该分区只是
  fstab 挂载要求，实际是空的（207M 是镜像残留，可清）。
- KVM 不可用（BL31 EL1 启动，HYP mode 不可用）→ fnOS 虚拟机功能无法使用。


## 17. fnOS 登录打通 —— 最终三个决定性修复

上一节记录到「登录转圈」为止，以下是最后三个真正解决问题的修复（全部实测验证）。

### 修复一：内核启用 CONFIG_PCI=y
```
sysinfo_service 用 pcilib 枚举 GPU（InitGpuInfo → LookupGpuMarketName），
板子虽无 PCIe 设备，但内核缺 CONFIG_PCI 时连 /proc/bus/pci 都没有，
pcilib 报 "Cannot open /proc/bus/pci" 后直接退出。
  ↓
sysinfo_service 崩溃 → trim_main 卡在 loading handlers（拿不到语言配置）
                     → 不绑定 /run/trim_cgi.socket → /websocket 502
```
解法：内核 `CONFIG_PCI=y` + `CONFIG_PCI_DOMAINS=y`。
不需要板子真有 PCIe——只要 `/proc/bus/pci` 存在，pcilib 就能跑通。
重编刷入 p6 后 sysinfo_service 变 active，`trim_tfa` 也从无限 auto-restart
（96+ 次）变成 active。

### 修复二：/run/trim_cgi.socket 是 trim 主服务的，不要替换！
```
/run/trim_cgi.socket 6705 users:(("trim",pid=804,fd=10))
```
**这个 socket 由 `trim` 主服务（完整 WebSocket 实现：
handle_websocket_packet / Sec-WebSocket-Accept）监听，是正确的 WebSocket 端点。**

我曾误以为它是僵尸 socket，用软链接把它指向 `trim_http_cgi.socket`
（那个是普通 HTTP CGI，对任何请求都返回 200 "invalid token"）。
结果把正确的 WebSocket 服务替换掉，握手一直 200 而非 101。

解法：**删掉软链接，重启 trim_main 让它重建自己的 socket**。
之后 WebSocket 握手 101，`getSI` 返回 `{"si":"...","result":"succ"}`。
验证方法：
```
python3 -c 'import asyncio,websockets; ... ws://192.168.1.6:5666/websocket?type=main ...'
```
成功标志：握手 101、getSI 有响应。

### 修复三：清理调试残留记录
我为排查手动往 `users` 表插了 uid=1000、`useradd` 建了 admin 系统账号。
这些不完整记录导致初始化向导报「用户名已存在」并卡住。
解法：
```
DELETE FROM users WHERE uid=1000;
userdel -r admin;
systemctl restart usersrv;
```
清空后重新走初始化向导，创建正式账号，顺利进入系统。

### 最终验证（2026-12-02）
```
Debian 12 bookworm / Linux 7.4.0-rc4 #96 (CONFIG_PCI=y)
内存 975MB(571MB 可用) / swap 4095MB
trim_main / trim_nginx / trim_http_cgi / trim_tfa / sysinfo_service
accountsrv / usersrv / postgresql / ssh   全部 active
/run/trim_cgi.socket 由 trim 主服务监听 ✅
WebSocket 101 + getSI 正常 ✅
Web 5666 HTTP 200 ✅
users 表 1 个正式用户 ✅ → 浏览器成功进入 fnOS 主界面
```

### 过程中的其它有用结论
- fnOS 前端 token 存 cookie：`fnos-token` / `fnos-long-token`；
  tokenLogin 用 long-token 换新 token，authToken 用短 token 认证。
- WebSocket URL 是 `ws://<host>/websocket`（不带 token 参数），
  token 在 onOpen 之后通过 RPC 消息交换。
- 树莓派式故障排除法：`ss -xlpn` 看 socket 的 `users:(("进程名",pid,fd))`
  是判断「谁在监听哪个 socket」的最快手段。

## 18. 收尾：清理失败服务（最终状态）

fnOS 跑通后，`systemctl --failed` 有 7 个历史失败单元，全部清理：

```
systemctl reset-failed docker docker.socket exim4 led-set nmbd set_gpio-init zramswap
systemctl disable docker docker.socket exim4     # 1GB 内存跑不动 Docker
systemctl mask led-set set_gpio-init nmbd zramswap  # 原厂 LED/GPIO + 旧 zram 服务
```

结果：失败单元 7 → 0。zram（512MB）由 zram-setup.service 正常工作，
不受 zramswap.service 被 mask 影响。

最终验证（2026-12-02，运行 11+ 小时）：
```
Web: HTTP 200 / 核心服务全 active / 失败单元 0
内存 975MB(536MB 可用) / swap 4GB 文件 + 512MB zram
TF 卡 rootfs 29G(用 9.4G) / 网络 end0=192.168.1.6
```

## 19. USB 识别不稳的定位：硬件无问题，故障在 7.4 主线内核

### 背景
fnOS（7.4.0-rc4 主线内核）下，U 盘插入两个物理口都**时好时坏**：
有时完全无 dmesg 事件，有时报 `device descriptor read/64, error -71` →
`unable to enumerate USB device`。第 10 节那条 udev 规则只解决了
"根 hub 挂起导致无事件"这一层，并未解决枚举失败。

为区分**硬件**与**驱动**，把盒子恢复成 Debian 11 + 4.4.35 原厂 BSP
（`4.4.35_ecoo_82082668`），用同一块 U 盘做对照压测。

### 压测方法
在盒子上部署 `/usr/local/bin/usb-monitor.sh` + `usb-monitor.service`：
0.25 秒轮询 sysfs 设备集合，只在变化时记录端口/控制器/根 hub 电源状态/
块设备/错误计数。**不依赖 dmesg**，原因见下面"重要发现"。

### 实测结果：4.4 原厂内核 15/15 全成功

```
插入枚举尝试   : 15
成功挂载 sdX   : 15
拔出 disconnect: 15
错误行         : 0
成功率         : 15/15 = 100.0%

端口 1-1 (EHCI/USB2口) : 7 次
端口 3-1 (xHCI/USB3口)  : 8 次
```

每次枚举稳定在约 1.1 秒内完成：

    usb 1-1: new high-speed USB device number 4 using ehci-platform
    usb-storage 1-1:1.0: USB Mass Storage device detected
    scsi 1:0:0:0: Direct-Access  USB2.0  2.30 PQ: 0 ANSI: 2
    sd 1:0:0:0: [sdb] 4096000 512-byte logical blocks: (2.10 GB/1.95 GiB)
    sd 1:0:0:0: [sdb] Attached SCSI removable disk

全程 **零** `error -71` / `error -110` / `unable to enumerate` / 过流告警。

### 对照结论

| 项目 | 4.4 原厂内核 | 7.4 主线内核 |
|---|---|---|
| 枚举成功率 | **15/15 (100%)** | 频繁失败 |
| `error -71` | **0** | 反复出现 |
| `unable to enumerate` | **0** | 有 |
| USB2 口热插拔 | **原生正常** | 需 udev 规则且仍不稳 |

同一块 U 盘、同一台盒子、两个物理口都覆盖。**硬件（USB 口、U 盘、供电）
本身没有问题，故障完全在 7.4 主线内核的 USB 驱动栈。**

### 修正第 10 节的根因判断（重要）

第 10 节把"根 hub 被 runtime PM 挂起"列为根因，**这个判断不完整**。
4.4 下根 hub 同样处于挂起态：

    usb1=auto/active      ← EHCI，有设备所以 active
    usb2=auto/suspended   ← OHCI
    usb3=auto/suspended   ← xHCI
    usb4=auto/suspended   ← xHCI

热插拔却 100% 正常。**所以根 hub 挂起不是根因**，7.4 的问题在更下层，
最可能是 `hisi_inno_phy` 的初始化序列或 EHCI 的 UTMI 时钟门控
（对应 DTS 里 `utmi0`/`utmi1` 那段，dtsi 原本只列了 BUS/12M/48M）。
第 10 节那条 udev 规则最多只是缓解了"无事件"这一表征。

### 重要发现：本板 dmesg ring buffer 会被用户态崩溃冲掉

排查中发现 4.4 下 dmesg 只有 564 行，早期所有 USB 枚举日志**已被冲掉**，
开头是一段重复刷屏的用户态崩溃 dump：

    ls[1808]: syscall 291
    CPU: 0 PID: 1808 Comm: ls Not tainted 4.4.35_ecoo_82082668 #1
    Hardware name: Hi3798Mv200 (DT)

这解释了**为什么 USB 故障一直很难定位**——一旦出问题，日志早就没了。
因此取证必须走 sysfs（端口寄存器、连接状态是权威且实时的），
不能只依赖 dmesg。

### 监控脚本的已知缺陷（勿误读）

sysfs 快照在"设备集合刚变化"那一刻读到的可能是**枚举中途的瞬态**：
日志里出现过 `ID=1221:  Mbps`（字段为空）、块设备为空的记录，
但内核记录证明它们**全部成功**。

**判据优先级：`sd X:0:0:0: [sdX] Attached SCSI removable disk` 才是权威**，
sysfs 快照只能作辅助。后续改进方向：以 dmesg 的 Attached 行或
`/sys/block/sdX` 出现为成功判据，而非瞬时的 `/sys/bus/usb/devices` 快照。

### 附：压测脚本

`usb-monitor.sh` 已在设备上，可复用：

    /usr/local/bin/usb-monitor.sh --snapshot   # 立刻记录一次快照
    /usr/local/bin/usb-monitor.sh --stats      # 只看根hub状态与错误计数
    systemctl status usb-monitor               # 常驻监控状态
    /var/log/usb-monitor.log                   # 事件日志

注意脚本的控制器匹配用 `*f98a0000*` / `*f9890000*` / `*f9880000*`
（不带 `.usb` 后缀），以同时兼容 4.4 的 `f9890000.ehci` 命名与
7.4 的 `f9890000.usb` 命名。

## 20. ⚠️ 重新移植时的致命坑：禁用 trim_* 服务会让 Web 面板退化到登录页

2026-12-04 重做 TF 卡时踩到。症状：fnOS 能启动、`http://IP:5666` 返回 200，
但**不出现初始化向导，直接显示登录界面**，而当时 `users` 表是 0 行、
`/home` 是空的，数据库完全干净。

### 根因：服务依赖链被剪断

```
前端 → GET /sac/rpcproxy/v1/new-user-guide/status
     → nginx `location /sac/` → unix:/var/run/trim_sac_ext.socket
     → 该 socket 由 trim_sac 创建
     → trim_sac 启动时 trimrpc.defaultInit 会 ApplyPermission 要求 5 个 RPC 服务就绪：
       com.trim.main / com.trim.sysinfo / com.trim.imagesrv
       com.trim.filestor / com.trim.network
     → 缺任一个就 panic：
       "ApplyPermission ... error, not all services ready, request:5, received:4"
     → socket 不存在 → nginx 返回 502
     → 前端拿不到初始化状态 → 直接退回登录页
```

另一条独立故障链：

```
trim_main 启动时向 sysinfo_service 取系统语言配置
  → 拿不到就无限重试并打日志：
    "failed to get system lang conf: Couldn't connect to server, trys: N"
  → 卡在 loading handlers，不绑定 /run/trim_cgi.socket
```

### 判断方法（不拔卡、不猜密码）

```bash
# 1. WebSocket 其实可能是好的，别误判
#    curl 直接 GET /websocket 返回 502 是正常的（缺 Upgrade 头），
#    真正要测的是带 Upgrade 的握手：
python3 -c '...'   # 期望 HTTP/1.1 101 Switching Protocols
#    握手成功后发 {"req":"getSI","reqid":"1","si":""}
#    正常返回 {"result":"fail","errno":10000002}（缺 si token，但后端活着）

# 2. 真正要看的是 /sac/ 路径
curl -s -o /dev/null -w '%{http_code}\n' \
  http://IP:5666/sac/rpcproxy/v1/new-user-guide/status
#   502 = trim_sac 没起来（这就是"退化到登录页"的原因）
#   401 = 后端正常，只是未认证 ✅
```

### 服务分类：哪些能禁，哪些绝对不能禁

**绝对必须启用**（动了就 502 / 不出初始化向导）：

```
trim_main  trim_nginx  trim_http_cgi  trim_tfa  trim_init  trim_connect
trim_sac   trim_app_center  trim_license  trim_diskpowerd
trim_file_monitor  trim_upload  trim_raid_check  trim_trashbind
sysinfo_service  accountsrv  usersrv  filestor_service  imagesrv
network_service  rpc_broker  postgresql@15-main
```

**可以安全禁用**（不在依赖链上，且吃内存）：

```
docker docker.socket containerd
mediasrv  ai_manager  face_det  img2vec  auto_thumbnailer
dlcenter  backup_service  cloud_storage_dav  dsmgr
libvirtd  ovs-vswitchd  nut-server  nfs-server  samba-ad-dc
dpdk  trim_sharelink
```

实测这套配置：内存 966MB / 可用 476MB，失败单元 0，功能完整。

### 已修正
`scripts/config_tf_rootfs.sh` 已改写：只禁上面第二组，
并在启用阶段**幂等确保**第一组全部启用（缺了就补 symlink），
脚本结尾还会逐项校验依赖链，任何一项没启用都会打 ❌ 提示。

### 顺带记下的两个数据点
- `/home/<用户名>` 目录残留（uid=1000）也会让前端认为"已初始化"，
  重做卡时要把 `/home` 清空（`users` 表 + `/home` 两处都要干净）。
- 串口控制台在本板上**只有回显、没有命令输出**（agetty/终端问题），
  不能用它执行诊断命令；排查要走 HTTP 接口 + `systemctl` 通过 Web 终端，
  或者临时改 root 密码后从别处 ssh。
