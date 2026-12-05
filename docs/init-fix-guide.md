# fnOS 初始化（首次向导）修复手册

> 适用：EC6109U / Hi3798MV200，fnOS v1.1.x，rootfs 在 TF 卡，内核 7.4 主线（无 initramfs）
>
> 本文记录 2026-12-04 那次「Web 面板直接进登录页、不出现初始化向导」的完整排查与修复过程。
> 下次重装照这个清单走，不用从零开始猜。

---

## 一、症状

- fnOS 能启动，`http://<IP>:5666` 返回 **200**
- 但打开后**不是初始化向导**，而是直接一个登录框
- 不知道用户名密码，进不去
- 数据库看起来是干净的：
```sql
  SELECT count(*) FROM users;      -- 0
  SELECT count(*) FROM userdata;   -- 0
  SELECT count(*) FROM longtoken;  -- 0
```

也就是说：**后端数据是「未初始化」，但前端却当成「已初始化」**。

---

## 二、判断链路（核心）

前端判断「要不要显示初始化向导」只调 **一个** 接口：

```bash
GET /sac/rpcproxy/v1/new-user-guide/status
```

这条路径的完整后端链路：

```text
浏览器
  ↓  GET /sac/rpcproxy/v1/new-user-guide/status
nginx（trim_nginx）
  ↓  location /sac/  →  proxy_pass http://unix:/var/run/trim_sac_ext.socket
trim_sac
  ↓  启动时 trimrpc.defaultInit() 会 ApplyPermission，要求 5 个 RPC 服务全部就绪：
     com.trim.main / com.trim.sysinfo / com.trim.imagesrv
     com.trim.filestor / com.trim.network
  ↓  缺任一个 → panic
socket /var/run/trim_sac_ext.socket 不存在
  ↓
nginx 返回 502
  ↓
前端拿不到状态 → 退回登录页
```

另一条**独立**的故障链：

```bash
trim_main 启动
  ↓  向 sysinfo_service 取系统语言配置
  ↓  拿不到 → 无限重试
     "failed to get system lang conf: Couldn't connect to server, trys: N"
  ↓  卡在 loading handlers
  ↓  不绑定 /run/trim_cgi.socket
  ↓  WebSocket 502
```

---

## 三、三分钟定位（照抄执行）

### 1. 先测 `/sac/` —— 这一步就能直接定性

```bash
curl -s -o /dev/null -w '%{http_code}\n' \
  http://<IP>:5666/sac/rpcproxy/v1/new-user-guide/status
```

| 返回 | 含义 | 下一步 |
| --- | --- | --- |
| **502** | `trim_sac` 没起来 / socket 不存在 | ← **90% 是这种情况**，看第四节 |
| **401** | 后端正常，只是未认证 | 后端没问题，问题在前端缓存，试 Ctrl+F5 |
| **200** | 完全正常 | 检查 `/home` 是否有残留目录（第五节） |

### 2. 看 trim_sac 为什么挂

```bash
systemctl is-active trim_sac
# 正常应为 active；如果是 activating (auto-restart) 说明在崩溃循环

journalctl -u trim_sac -n 30 --no-pager -o cat | tail -30
```

**典型输出（就是本次的原因）：**

```bash
panic: ApplyPermission for '[com.trim.main com.trim.sysinfo com.trim.imagesrv
       com.trim.filestor com.trim.network]' error,
       not all services ready, request:5, received:4
```

`request:5, received:4` —— 5 个要 4 个，**少的就是没启用的那个**（本次是 `filestor`）。

### 3. 看 trim_main 有没有卡在语言配置

```bash
tail -30 /usr/trim/logs/trim.log
```

**典型输出：**

```bash
[E]failed to get system lang conf: Couldn't connect to server, trys: 0
[E]failed to get system lang conf: Couldn't connect to server, trys: 1
...
[I]TRIM is now working!
```

有这行 `failed to get system lang conf` 说明 `sysinfo_service` 没起来或者没注册。

### 4. ⚠️ 不要误判 WebSocket

`curl http://IP:5666/websocket` 返回 **502 是正常的**——因为缺 `Upgrade` 头，nginx 拒绝代理。
要测必须带握手头：

```bash
import socket, base64, os
s = socket.create_connection(('<IP>', 5666), timeout=5)
key = base64.b64encode(os.urandom(16)).decode()
s.send((f"GET /websocket?type=main HTTP/1.1\r\nHost: <IP>:5666\r\n"
        f"Upgrade: websocket\r\nConnection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
print(s.recv(1024).decode().split('\r\n')[0])
# 期望：HTTP/1.1 101 Switching Protocols
```

**本次排查一开始就误判成 WebSocket 问题，浪费了很多时间。握手其实是好的。**

握手成功后发一条消息验证后端：

```text
{"req":"getSI","reqid":"1","si":""}
```

正常返回 `{"result":"fail","errno":10000002,"reqid":"1"}`（缺 si token，但**后端活着**）。

---

## 四、修复（针对 502 / trim_sac panic）

### 情况 A：缺服务就绪 → 补启用对应的服务

```bash
# 本次缺的是 filestor（对应 com.trim.filestor）
systemctl enable --now filestor_service

# 如果收到的数量还差，按报错里的服务名逐个对应：
#   com.trim.main      → trim_main
#   com.trim.sysinfo   → sysinfo_service
#   com.trim.imagesrv  → imagesrv
#   com.trim.filestor  → filestor_service
#   com.trim.network   → network_service

# 等 5～10 秒让 trim_sac 重启
systemctl is-active trim_sac
ls -la /var/run/trim_sac_ext.socket
```

出现 `srw-rw-rw- ... /var/run/trim_sac_ext.socket` 就说明 OK 了。

### 情况 B：trim_main 卡在语言配置

```bash
systemctl restart sysinfo_service
sleep 3
systemctl restart trim_main
tail -20 /usr/trim/logs/trim.log   # 应该不再有 lang conf 报错
```

### 验证

```bash
curl -s -o /dev/null -w '%{http_code}\n' \
  http://127.0.0.1:5666/sac/rpcproxy/v1/new-user-guide/status
# 期望 401（不再是 502）
```

---

## 五、另一类原因：`/home` 残留目录

fnOS 还会根据 `/home/<name>` 判断「是否已初始化」。如果 `users` 表是空的、
但 `/home` 下有个 uid=1000 的目录，一样会跳过初始化向导。

```bash
ls -la /home/
# 有目录但没有对应 passwd 条目 = 残留
grep -c '' /etc/passwd   # 对比一下
awk -F: '$3>=1000 && $3<65534 {print $1}' /etc/passwd
```

清理（**重装时必须做**）：

```bash
# 1. 清数据库
su postgres -c "psql -d trim -c 'DELETE FROM users; DELETE FROM userdata; DELETE FROM longtoken;'"

# 2. 清 /home
mv /home/<残留目录> /home/<残留目录>.bak     # 或直接 rm -rf

# 3. 重启账号相关服务
systemctl restart usersrv accountsrv

# 重装场景下还要删掉系统账号（如果之前建过）
userdel -r <用户名> 2>/dev/null
```

---

## 六、⚠️ 服务启用清单（重装时最重要的一张表）

关闭服务省内存时，**这一节直接决定重装成败**。

### 绝对不能禁用（禁了 → 502 / 无初始化向导 / WebSocket 挂）

```bash
trim_main          trim_nginx         trim_http_cgi      trim_tfa
trim_init          trim_connect       trim_sac           trim_app_center
trim_license       trim_diskpowerd    trim_file_monitor  trim_upload
trim_raid_check    trim_trashbind     trim_sharelink

sysinfo_service    accountsrv         usersrv            filestor_service
imagesrv           network_service    rpc_broker
postgresql@15-main
```

### 可以安全禁用（不在依赖链上，且吃内存）

```bash
docker  docker.socket  containerd
mediasrv  ai_manager  face_det  img2vec  auto_thumbnailer
dlcenter  backup_service  cloud_storage_dav  dsmgr
libvirtd  ovs-vswitchd  nut-server  nfs-server  samba-ad-dc
dpdk
```

实测这套配置：内存 966MB / 可用 476MB，失败单元 0，功能完整。

**或者直接跑脚本**（幂等，会补启用并校验）：

```bash
sudo ./scripts/config_tf_rootfs.sh
```

脚本结尾会逐项打印 ✅/❌，任何一项 ❌ 都会导致 Web 面板 502。

---

## 七、收尾：清理失败单元

```bash
systemctl --failed --no-pager --plain
systemctl reset-failed
```

本板可以 mask 的原厂服务（硬件不支持，留着只会反复失败）：

```bash
systemctl mask led-set set_gpio-init nmbd zramswap
systemctl disable exim4 smartmontools wsdd2
systemctl reset-failed
```

处理后 `systemctl --failed` 应该是 `0 loaded units listed`。

---

## 八、本次排查踩过的坑（时间线回顾）

| 误判 | 真相 |
| --- | --- |
| 以为 WebSocket 502 是根因 | `/websocket` 用普通 GET 测必然 502；带 Upgrade 头是 101，后端一直好的 |
| 以为数据库有残留用户 | `users`/`userdata`/`longtoken` 全是 0 行，数据库干净 |
| 以为 `/home/anna` 是全部原因 | 它确实是一个因素，但清掉后仍然进登录页 |
| 反复拔 TF 卡改配置 | 效率极低。**先用 `/sac/` 的 502/401 定性**，再决定要不要动文件 |
| 怀疑串口能诊断 | 本板串口控制台**只有回显、没有命令输出**，不能用它跑命令 |

**下次的顺序应该是：**

```bash
1. curl /sac/... → 502 还是 401？（30 秒定性）
2. 502 → journalctl -u trim_sac 看 request:N, received:M
3. 按缺的服务名 systemctl enable --now
4. （重装前）先确认 config_tf_rootfs.sh 的禁用清单不含依赖链服务
```

---

## 九、串口控制台限制（本板实测）

`getty@ttyAMA0` 能显示登录提示、能回显输入的字符，但**命令输出不会回传**：

```bash
root
Password:
（登录成功，但 echo hello 只看到回显 "echo hello"，看不到 "hello"）
```

所以串口**不能**用来执行诊断命令。可行的替代：

- Web 终端（5666 面板内）
- 启用 SSH：`systemctl enable --now ssh`，然后用密钥登录
- 或者临时改 root 密码后从局域网 ssh（本文档作者的做法，见下）

临时改密码（需要把 TF 卡插到另一台 Linux 机器上）：

```bash
mount /dev/mmcblk0p2 /mnt/tf
cp /mnt/tf/etc/shadow /mnt/tf/etc/shadow.bak
HASH=$(openssl passwd -6 -salt tmpsalt '临时密码')
python3 - "$HASH" <<'PY'
import sys
h = sys.argv[1]
p = '/mnt/tf/etc/shadow'
lines = open(p).read().splitlines()
out = []
for ln in lines:
    f = ln.split(':')
    if f[0] == 'root':
        f[1] = h
        ln = ':'.join(f)
    out.append(ln)
open(p, 'w').write('\n'.join(out) + '\n')
PY
sync && umount /mnt/tf
```

用完记得恢复 `shadow.bak`，或用面板重设 root 密码。

---

## 十、一键健康检查

```bash
#!/bin/bash
echo "=== 关键服务 ==="
for s in trim_main trim_nginx trim_http_cgi trim_tfa trim_sac trim_app_center \
         sysinfo_service accountsrv usersrv filestor_service imagesrv \
         network_service rpc_broker; do
    printf '  %-22s %s\n' "$s" "$(systemctl is-active $s 2>&1)"
done

echo "=== socket ==="
for f in /run/trim_cgi.socket /run/trim_srv.socket /var/run/trim_sac_ext.socket; do
    [ -S "$f" ] && echo "  ✅ $f" || echo "  ❌ $f"
done

echo "=== /sac/ API ==="
printf '  '
curl -s -o /dev/null -w '%{http_code}\n' \
  http://127.0.0.1:5666/sac/rpcproxy/v1/new-user-guide/status

echo "=== 失败单元 ==="
systemctl --failed --no-pager --plain | head -5

echo "=== 内存 ==="
free -m | head -2
```

期望：全部 `active`、三个 socket 都在、`/sac/` 返回 401、失败单元 0。
---

## 十一、root 密码策略（当前状态：已锁定）

### 当前配置

```bash
root 密码 : 已锁定（/etc/shadow 里 hash 前缀为 `!`，无法密码登录）
管理员账号: admin（uid=1000，属于 Administrators + Users 组）
admin 权限: sudo (ALL:ALL) ALL —— 可在面板、SSH、串口里 `sudo -i` 拿 root shell
```

验证：

```bash
grep '^root:' /etc/shadow | cut -d: -f2 | cut -c1     # 输出 !  = 已锁定
sudo -l -U admin | tail -2                            # 应显示 (ALL : ALL) ALL
```

### 为什么锁定

- 日常管理走 `admin` + `sudo`，不需要 root 直接登录
- root 弱密码（诊断期用的 `fnos123`）留着是风险
- `sudo -i` 仍然能拿到完整 root shell，功能不受影响

### 忘记 admin 密码怎么救

### 方法一：拔 TF 卡改 shadow（最可靠）

```bash
# 在另一台 Linux 机器上
sudo mount /dev/mmcblk0p2 /mnt/tf
# 解锁 root 并设置临时密码
HASH=$(openssl passwd -6 -salt tmpsalt '临时密码')
sudo python3 - "$HASH" <<'PY'
import sys
h = sys.argv[1]
p = '/mnt/tf/etc/shadow'
lines = open(p).read().splitlines()
out = []
for ln in lines:
    f = ln.split(':')
    if f[0] == 'root':
        f[1] = h
        ln = ':'.join(f)
    out.append(ln)
open(p, 'w').write('\n'.join(out) + '\n')
PY
sync && sudo umount /mnt/tf
```

插回开机后用 root + 临时密码登录，再：

```bash
passwd admin          # 重设 admin 密码
passwd -l root        # 用完再把 root 锁回去
```

### 方法二：串口 + GRUB/内核参数

无 initramfs，走 `init=/bin/sh` 也行，但要改 bootargs 分区（p2），比方法一麻烦。

### 重装时建议

装完向导、确认 admin 能登录后，立刻执行：

```bash
# 解锁 → 设临时密码验证 → 再锁定，或者直接锁
sudo passwd -l root
grep '^root:' /etc/shadow | cut -d: -f2 | cut -c1   # 确认是 !
```

---

## 十二、zram 创建失败（启动日志报错）

### 症状

启动跑码里能看到 zram 相关的失败，系统起来后：

```bash
zramctl                      # 没有任何输出
cat /sys/block/zram0/disksize  # 0
free -m                      # Swap 只有 TF 卡的 4G，没有 zram
```

但 `/sys/block/zram0` 和 `/dev/zram0` **是存在的**——内核 `CONFIG_ZRAM=y`，
设备节点一直在，只是没人去写 `disksize`。

### 为什么

本板这套 rootfs 里，**两套 zram 机制都是残缺的**：

| 机制 | 状态 |
| --- | --- |
| `zram-tools` 的 `zramswap.service` | **单元文件根本不存在**（`find / -name zramswap.service` 无结果），只有 `/etc/default/zramswap` 残留 |
| `systemd-zram-generator` | **生成器没装**（`/usr/lib/systemd/system-generators/` 里没有 zram），但 `/etc/systemd/zram-generator.conf` 在工作 |

所以：配置文件都在，能干活的可执行体一个都没有。
之前 `systemctl mask zramswap` 报的 `failed` 就是因为它指向一个不存在的单元。

### 修复：自带一个 unit，不依赖任何包

仓库里已经准备好两个文件：

```bash
scripts/zram-setup                    # /usr/local/sbin/zram-setup
scripts/systemd/zram-setup.service    # /etc/systemd/system/zram-setup.service
```

在盒子上安装：

```bash
sudo install -m 755 scripts/zram-setup /usr/local/sbin/zram-setup
sudo install -m 644 scripts/systemd/zram-setup.service \
     /etc/systemd/system/zram-setup.service
sudo systemctl daemon-reload
sudo systemctl enable --now zram-setup
```

或者重装时直接跑 `config_tf_rootfs.sh`，它会在第 3.5 步自动装好。

### 参数

| 项 | 值 | 说明 |
| --- | --- | --- |
| 设备 | `/dev/zram0` | 内核内建，已存在 |
| 算法 | `lz4` | 板上可用：`lz4 lz4hc zstd deflate`，lz4 最快 |
| 大小 | RAM 的 50%（约 483 MB） | 可用环境变量覆盖：`ZRAM_PERCENT` |
| swap 优先级 | 100 | 高于 TF 卡 swap（-1），优先使用 |

可按需覆盖：

```bash
sudo ZRAM_PERCENT=75 ZRAM_COMP=zstd systemctl restart zram-setup
# 或在 unit 里加 Environment=ZRAM_PERCENT=75
```

### 验证

```bash
zramctl
#  NAME       ALGORITHM DISKSIZE DATA COMPR TOTAL STREAMS MOUNTPOINT
#  /dev/zram0 lz4         483.2M   4K   70B   20K         [SWAP]

swapon --show
#  NAME           TYPE        SIZE USED PRIO
#  /dev/mmcblk1p3 partition     4G 9.7M   -1
#  /dev/zram0     partition 483.2M   0B  100    ← 优先生效

free -m          # Swap 总量 = 4G + 483M ≈ 4579 MB
systemctl is-active zram-setup   # active
systemctl is-enabled zram-setup  # enabled（开机自启）
```

### 顺带清理的两处死配置

```bash
# zram-generator 没装，这份配置永远不会生效
sudo rm -rf /etc/systemd/zram-generator.conf.d

# 屏蔽 zramswap，防止以后装 zram-tools 时重复建 zram 设备
sudo ln -sf /dev/null /etc/systemd/system/zramswap.service
```

`config_tf_rootfs.sh` 已经包含这两步。

### 为什么不是必须

TF 卡上已经有 4 GB swap 分区（`/dev/mmcblk1p3`），系统不会 OOM。
但**TF 卡 swap 走 SD 卡 I/O，延迟高、还磨损卡**；zram 在内存里压缩，
速度快一个数量级，而且优先级设成 100 会优先被使用，
实际能把 TF 卡 swap 的写入量压到接近零。

---

## 十三、升级到 fnOS 1.2.x（从 1.1.31 手动替换 /usr/trim）

2026-12-05 实战记录。官方 ARM 列表里与 Hi3798MV200 最接近的是 **斐讯 Phicomm N1**
（4× Cortex-A53 + Mali-450 + USB2，和本板完全一致；OES Plus 是 A55 + Mali-G31，差得远）。

面板提示的 `1.2.1202` 是 **x86 分支**版本号，ARM 分支最新是 **1.2.1011**。
所以不要点面板更新，直接用官方 N1 镜像升级。

### 设备标识

```text
N1      : boot_board = phicomm-n1      boot_brand=amlogic boot_family=aml
                                    boot_mode=uboot platform=arm edition=Mainland-PE
OES Plus: boot_board = onethingcloud-oes-plus   （其余 5 个字段相同）
```

只有 `boot_board` 不同。改法：

```bash
cp -a /etc/device_info /vol1/backup/device_info.bak
printf "phicomm-n1" > /etc/device_info/boot_board
systemctl restart trim_main
```

### 升级步骤

```bash
# 1. 取官方 N1 镜像（本地或官网下载）
#    fnnas_1.2.1011_phicomm-n1.img
sudo losetup -fP fnos_1.2.1011_phicomm-n1.img
sudo mount -o ro /dev/loopXp2 /mnt/n1root

# 2. ⚠️ 必须带 --delete，否则 www 里残留旧文件会导致 nginx 起不来
sudo rsync -aHAX --numeric-ids --delete \
     /mnt/n1root/usr/trim/ /mnt/tf/usr/trim.new/

# 3. 切换
sudo mv /mnt/tf/usr/trim /mnt/tf/usr/trim.old
sudo mv /mnt/tf/usr/trim.new /mnt/tf/usr/trim

# 4. 补 1.2 新增的 systemd 单元（在 N1 镜像 /etc/systemd/system 里）
for u in extdev_service trim_open_gateway updatemgr ipblocker \
         maligpu-fw-symlink trim_nic_name_consistency getty-fb-hotplug; do
    sudo cp /mnt/n1root/etc/systemd/system/$u.service /mnt/tf/etc/systemd/system/
done
sudo cp /mnt/n1root/etc/systemd/system/network_service.service /mnt/tf/etc/systemd/system/
# 只启用 N1 官方默认启用的三个
for u in extdev_service trim_open_gateway updatemgr; do
    sudo ln -sf /etc/systemd/system/$u.service \
         /mnt/tf/etc/systemd/system/multi-user.target.wants/$u.service
done

# 5. 更新横幅版本（否则串口还显示旧版本号）
sudo sed -i 's/fnOS v1\.1\.31/fnOS v1.2.1011/' /mnt/tf/etc/issue
```

### ⚠️ 升级后会遇到的四个坑（按发生顺序）

### 坑 1：`rsync` 不加 `--delete` → nginx 永远起不来

```text
现象：trim_nginx 卡在 activating，5666 无响应
原因：/usr/trim/www 残留 1.1.31 旧文件（964 个 vs 应有 1405 个）
      nginx 的 ngx_http_trim_recover 模块发现不一致 →
      尝试用 /usr/trim/share/.restore/www.zip 恢复 →
      但那个 zip 里的语言包是加密的，unzip 拿不到密码全部跳过 →
      恢复永远不成功 → ExecStartPre(nginx -t) 死等
```

**而且绝不能指望 `unzip` 修好**——实测：

```bash
unzip -q -o www.zip        → 退出码 5，skipping: locales/... unable to get password
unzip -q -o -P "" www.zip  → 退出码 2，bad CRC
```

正确做法：**直接从 N1 镜像拷贝明文 www**：

```bash
# 本机
sudo tar -czf /tmp/www-n1.tar.gz -C /mnt/n1root/usr/trim www
scp /tmp/www-n1.tar.gz root@<IP>:/tmp/
# 盒子上（用 systemd-run，避免 SSH 断开被 logind 杀掉）
systemd-run --unit=wwwx --collect --no-block \
  /bin/sh -c "rm -rf /usr/trim/www && tar -xzf /tmp/www-n1.tar.gz -C /usr/trim"
```

### 坑 2：`nginx -t` 需要 125 秒 → systemd 默认 90 秒超时

```text
实测：nginx -t 耗时 125 秒（要读完 68MB www.zip + 校验 69MB www，慢 TF 卡）
systemd TimeoutStartSec 默认 90s → 每次都被杀 → 无限重启
```

**它其实不是死循环，只是慢。** 加 drop-in：

```text
mkdir -p /etc/systemd/system/trim_nginx.service.d
cat > /etc/systemd/system/trim_nginx.service.d/timeout.conf <<CONF
[Service]
TimeoutStartSec=300
PrivateTmp=false
CONF
systemctl daemon-reload
```

### 坑 3：`trim_sac` 报 `password authentication failed for user "trim_sac_admin"`

1.2 改用 **peer 认证**（不需要密码），1.1.31 用 md5。三处都要改：

```bash
# a) 建 1.2 新增的系统组（accountsrv 的 setfacl 也要用）
groupadd -g 902 OfficialAppUsers

# b) pg_ident.conf 加映射
echo "sac_local     root              trim_sac_admin" >> /etc/postgresql/15/main/pg_ident.conf

# c) pg_hba.conf —— ⚠️ 顺序很关键！
#    必须插在 "local all all md5" 之前，否则被前面那行抢走
sed -i "/^local *trim_sac *trim_sac_admin/d" /etc/postgresql/15/main/pg_hba.conf
sed -i "/^local *all *all *md5/i local   trim_sac        trim_sac_admin                              peer map=sac_local" \
    /etc/postgresql/15/main/pg_hba.conf

# d) 重载
su postgres -c "psql -tAc 'SELECT pg_reload_conf()'"
systemctl restart trim_sac accountsrv
```

验证：`psql -U trim_sac_admin -d trim_sac -tAc "select current_user"` 应返回 `trim_sac_admin`。

### 坑 4：`accountsrv` 报 `setfacl: g:OfficialAppUsers:rw-  Invalid argument`

同样是缺组，`groupadd -g 902 OfficialAppUsers` 即可（N1 镜像 `/etc/group` 里查到的 GID）。

### 附带发现的 DNS 问题

```bash
/etc/resolv.conf 只有 nameserver fe80::1%end0   → 解析全超时
```

改成可用的 IPv4 DNS：

```text
cat > /etc/resolv.conf <<CONF
nameserver 192.168.1.1
nameserver 223.5.5.5
nameserver 119.29.29.29
CONF
```

### 操作陷阱：SSH 断开会杀掉后台任务

`nohup` 挡不住 systemd-logind 的会话清理。在盒子上跑长任务必须用：

```bash
systemd-run --unit=名字 --collect --no-block /bin/sh -c "..."
```

否则 SSH 一断，tar/unzip 立刻被杀（本次因此白跑了好几轮）。

### 升级后验证清单

```bash
for s in trim_main trim_nginx trim_sac trim_http_cgi trim_tfa trim_app_center \
         sysinfo_service accountsrv usersrv filestor_service imagesrv \
         network_service trim_open_gateway extdev_service updatemgr zram-setup; do
    printf '%-22s %s\n' "$s" "$(systemctl is-active $s)"
done
curl -s -o /dev/null -w 'Web=%{http_code}\n' http://127.0.0.1:5666/
curl -s -o /dev/null -w 'sac=%{http_code}\n' \
  http://127.0.0.1:5666/sac/rpcproxy/v1/new-user-guide/status   # 期望 401
zramctl
```

期望：全部 active、Web=200、sac=401、zram 有 483MB。

---

## 十四、版本号显示的完整链条（面板显示旧版本排查实录）

### 症状

系统实际已是 1.2.1011（`/usr/trim/etc/version` 正确、二进制是 TRIM v1.2.1、
前端是 1.2 新版 `index-D1auxRov.js`），但面板和串口横幅仍显示 **1.1.31**，
且无痕窗口也显示旧版本 → 不是浏览器缓存。

### 版本号的真实来源（一层一层挖出来的）

```text
/var/lib/updatemgr/state.db              ← ① updatemgr 的状态库（加密 SQLite）
   （1.2 新增；升级当天首次启动时从 dpkg 快照了 1.1.31）
        ↓ 改写
/var/lib/dpkg/status 里 trim 包的 Version 字段   ← ② dpkg 数据库
        ↓ 被 apt list --installed 读取
/usr/trim/bin/show_startup_info.sh       ← ③ 启动横幅脚本（每次开机重写 /etc/issue）
        ↓ 重写
/etc/issue + 面板 API getTrimVersion
```

关键点：

- **`/usr/trim/etc/version` 不是版本号的来源**——改它没用。
- **`/etc/issue` 每次开机被 show_startup_info.sh 重写**——单独改它会在下次
  开机被打回。
- 真正源头是 **dpkg 数据库**，但 1.2 的 `updatemgr` 会把 dpkg 「自愈」回它
  state.db 里记录的版本。

### show_startup_info.sh 的取版本逻辑（第 33 行）

```bash
TRIM_VERSION=$(apt list --installed 2>/dev/null | grep '^trim/' | awk -F'[ ]' '{print $2}')
```

### 正确的改法（顺序不能错）

```bash
# 1. 先停 updatemgr（否则它会把 dpkg 改回旧版本）
systemctl stop updatemgr

# 2. 改 dpkg 数据库里 trim 包的 Version
sed -i "/^Package: trim\$/,/^$/s/^Version: 1\.1\.31\$/Version: 1.2.1011/" \
    /var/lib/dpkg/status

# 3. 让 updatemgr 重启，重新从 dpkg 做快照（此后两库一致，不再打架）
systemctl start updatemgr

# 4. 立即刷新横幅（不重启也生效）
bash /usr/trim/bin/show_startup_info.sh     # 重写 /etc/issue
```

验证：

```bash
dpkg -l trim | tail -1          # ii  trim  1.2.1011  all  TRIM NAS
grep "fnOS v" /etc/issue        # OS version: fnOS v1.2.1011
```

改完重启一次验证稳定（updatemgr 重启后快照已同步，不会再改回）。

### updatemgr 的状态库

```text
/var/lib/updatemgr/state.db     加密的 SQLite（非标准头，strings 读不出内容）
/var/lib/updatemgr/state.key    64 字节解密密钥
```

它由 Go + GORM 实现，`strings /usr/trim/bin/updatemgr` 能看到
`/var/lib/updatemgr/state.db`、`auto install`、`verify patch descriptor` 等字样。
内容无法直接编辑——所以唯一的安全改法就是上面「先停再改再启动」的顺序，
让 updatemgr 自己重新快照。

### 顺带的两个发现

- ophub/fnnas 仓库提供 `fnnas-update`（更新内核）、`fnnas-install`（写入
  eMMC）、`fnnas-sync`（同步服务脚本）三个官方命令——但本机没装这套
  ophub 定制脚本，是 OEM rootfs（玩客云 OES Plus 镜像），所以用不上。
- 1.2 的 nginx 重启后第二次起 Web 只要 8 秒（校验结果被缓存），首次约
  125 秒——不要看到 5666 没起来就以为挂了，先等满 3 分钟再判断。

---

## 十五、FN Connect 打不通：DNS 是 IPv6 链路本地地址（已修复 ✅）

### 症状

面板开启 FN Connect 后外网访问报「网络错误或设备未启用」。
`/var/log/trim-connect/error.log` 里两种超时交替出现：

```text
request trim api error : Post "https://fnos.net/api/v1/nas/server/apply":
                          net/http: TLS handshake timeout
apply connect server error : 3000009 Network Error
Account auth error : Post "http://unix/rpc/get-account-status":
                      context deadline exceeded
```

### 关键干扰：网络「看起来」是好的

```bash
curl https://fnos.net/            # 200，0.38s   ← 能通！
getent hosts fnos.net             # 正常解析
ping 116.136.45.88（中继）         # 通
```

**网络没问题，为什么 pxy 连不上？** 因为 curl 走 glibc（有缓存），
而 **pxy 是 Go 程序，用自带解析器，每次都真查 DNS**。

### 根因

```text
/etc/resolv.conf:  nameserver fe80::1%end0      ← 唯一的 DNS 是 IPv6 链路本地
                                                路由器 DHCP 下发，实际不可用
```

第一次排查时直接改过这个文件，但 **NetworkManager 每次 DHCP 续约都会
覆盖回去**（文件 mtime 每次变化）——治标不治本。

### 持久修复：改 NM 的连接配置，而不是改文件

```bash
CON=$(nmcli -t -f NAME,DEVICE con show --active | grep ":end0" | cut -d: -f1)
nmcli con mod "$CON" ipv4.dns "192.168.1.1 223.5.5.5" ipv4.ignore-auto-dns yes
nmcli con up "$CON"
grep nameserver /etc/resolv.conf     # 应为两个 IPv4
```

`ipv4.ignore-auto-dns yes` 是关键——不再接受 DHCP 下发的 DNS，
重启也不会被覆盖。

修复后重启服务验证：

```bash
systemctl restart trim_connect
# 等 1 分钟，info.log 应出现且不再重复:
#   start proxy client remote ip 116.136.45.88 port 7201 domain tjunlp.fnos.net
# error.log 不再新增 TLS handshake timeout
# pxy 进程存活时间持续增长（不再崩溃循环）
```

### 外部验证

用手机流量（非本家 WiFi）访问 `https://<你的ID>.fnos.net` → 应返回 200，
打开 fnOS 登录页。实测 2026-12-05 通过。

### 顺带：1.2 的 pxy 修好了 1.1.31 的老 panic

1.1.31 时代 pxy 启动即 panic（缺 `trimrpc.defaultInit()` 调用，trimrpc
client 为 nil → `GetMachineID` 空指针，退出码 2，见旧结论「FN Connect 无法
修复」）。**1.2.1011 的 pxy 3.0.0 改了架构**：`trim-connect` 主进程先完成
RPC 初始化，再 fork pxy——所以升级到 1.2 后 FN Connect 从「二进制缺陷」
变成了「只要 DNS 正常就能跑」。

上一轮「FN Connect 无法修复」的结论对 1.1.31 成立，对 1.2 不成立。

### 这个坑影响所有 Go 服务

fnOS 的 Go 服务（pxy、trim-connect、updatemgr 等）都自带 DNS 解析器，
不走 glibc 缓存。resolv.conf 里的 DNS 不可用时它们全挂，而 curl 测试却
显得一切正常——**排查网络问题时别只 curl，要看 resolv.conf 本身**。
