# fnOS trimacl 内核移植记录（Hi3798MV200 / Linux 7.4）

> 这是本次移植最有价值的技术产出。目标：让主线内核具备飞牛 fnOS 私有的
> `trimacl` 权限机制，从而让飞牛影视/相册等官方应用能正常运行。
>
> 完成时间：2026-12-06
> 内核版本：Linux 7.4.0-rc4（主线）+ trimacl 私有补丁（反推移植）
> 状态：内核编译通过、刷入验证通过、trimacl xattr 读写正常、`/vol1` 正确识别为卷

---

## 一、为什么需要 trimacl

### 现象

飞牛影视/相册安装后，添加媒体库报「文件路径无法访问」/「初始化应用目录结构失败」，
应用中心日志显示：

```text
[ERROR] md_create failed: /dev/md0
[ERROR] acl_get_file failed: errno=95 (EOPNOTSUPP)
trimacl_get_file returned nil (errno=95: operation not supported)
```

### 根因

fnOS 1.2 的用户态（`libtrimacl.so`、`trim`、各官方应用）深度依赖飞牛私有 ACL：
它把权限信息存在两个 xattr 里：

```text
system.trim_acl      ← ACL 主体（用户/组/权限位）
system.trim_flags    ← inode 标志（只读、隐藏等）
```

主线内核没有这两个 xattr 的 handler，`getxattr`/`setxattr` 返回 `EOPNOTSUPP(95)` →
应用判定"系统不支持/未初始化" → 拒绝工作。

### 关键发现（决定了移植走向）

逆向 `libtrimacl.so` 后发现：

```text
它只用标准 libc 函数：
  getxattr / setxattr / fgetxattr / lgetxattr / removexattr
  faccessat
没有任何 svc 指令（不用系统调用！）
```

**结论：不需要移植 11 个 trim 系统调用，也不需要改 VFS 权限检查路径。
只需给文件系统注册两个 xattr handler 即可。**

这大幅降低了工作量（从"重写 VFS"降到"加 xattr handler + 卷识别"）。

---

## 二、补丁来源

社区已有完整逆向项目：

```text
https://github.com/CharlesGool/fnOS-cust-kernel
git clone --depth 1 https://github.com/CharlesGool/fnOS-cust-kernel.git
```

结构：

```text
patches/kernel/  : 110 个补丁（针对 Linux 6.18 LTS / x86_64）
  0015-trimacl-WIP-Kconfig-attr.c-trim_acl.c.patch   ← trim_acl.c 主体 (1861行)
  0016-trimacl-trim_acl.c-trim_flags.c-attr.c.patch  ← trim_flags.c (386行)
  0017-trimvfs-fs-trimvfs.c-...patch                 ← trimvfs.c (1394行)
  0031-namespace-trim_mounts-insert-delete-query_by_sb.patch  ← 卷识别（关键！）
  0034-trimacl-6.patch                               ← 删除临时 stub（关键！）
  0038-ext4-trimacl-...patch                         ← ext4 handler
  0047-btrfs-trimacl-...patch                        ← btrfs handler
```

我们只移植了 trimacl 相关的核心部分，且目标是 ARM64 / Linux 7.4（而非 6.18/x86）。

---

## 三、移植了什么

完整源码已存入本仓库 `kernel-patches/trimacl/`：

```text
01-modifications.patch       ← 对现有内核文件的改动（14 文件，252 行）
fs/trim_acl.c                ← trimacl 核心逻辑（1861 行，从 0015/0016）
fs/trim_flags.c              ← trim flags（386 行）
fs/trimvfs.c                 ← 卷判断/权限/回收站（1394 行，从 0017）
fs/trim_glue.c               ← 自己写的 shim（见第五节）
fs/ext4/trim_acl.c           ← ext4 handler（190 行）
fs/btrfs/trim_acl.c          ← btrfs handler（144 行）
include/linux/trim_*.h       ← 内核侧头文件
include/uapi/linux/trim_*.h  ← 用户态可见头文件
```

### 对现有内核文件的改动（`01-modifications.patch`）

| 文件 | 改动 | 原因 |
|---|---|---|
| `fs/Kconfig` | 加 `CONFIG_FS_TRIM_ACL` | 开关 |
| `fs/Makefile` | 编译 trim 源文件 | — |
| `fs/namespace.c` | +98 行：挂载时记录卷类型（补丁 0031）| 识别 `/volN` |
| `include/linux/fs.h` | MAY_* 权限位重排 + struct inode 加 4 字段 + inode_operations 加 12 钩子 | fnOS 权限位/钩子 |
| `include/linux/fs/super_types.h` | super_block 加 vol_path/vol_mountpoint/vol_type | 7.x 把 super_block 移到了这里 |
| `fs/ext4/{Makefile,ext4_jbd2.h,xattr.c,xattr.h}` | EXT4_HT_TRIM_ACL + xattr handler 注册 | ext4 支持 |
| `fs/btrfs/{Makefile,fs.h,xattr.c,xattr.h}` | xattr handler 注册 | btrfs 支持（我们的 /vol1 用它）|

---

## 四、7.4 vs 6.18 的 API 适配（8 处）

补丁基于 6.18，我们是 7.4，必须适配：

| 6.18 写法 | 7.4 写法 | 处理 |
|---|---|---|
| `__kvfree_call_rcu(&p->rhf, p)` | `kvfree_call_rcu((struct kvfree_rcu_head *)&p->rhf, p)` | 类型转换 |
| `dentry->d_u.d_alias` | `dentry->d_alias` | 7.4 移除了 d_u 联合体 |
| `is_uncached_trim_acl()` 缺失 | 补一个 `(long)acl & 1` 实现 | 类似 posix_acl |
| xattr handler `struct mnt_idmap *` | `const struct mnt_idmap *` | 7.x 签名收紧 |
| `struct super_block` 在 `fs.h` | 移到 `include/linux/fs/super_types.h` | 7.x 重构 |
| `try_cmpxchg` 弱类型 | 强类型 | sentinel 从 `void*` 改 `struct trim_acl*` |
| `trim_stub.c` 的 weak 桩 | 必须删除 | **见第六节，关键坑** |
| `/volN` 是独立 sb | 去掉 `sb_is_system_root` 守卫 | **见第七节，关键坑** |

---

## 五、自己写的 shim：`fs/trim_glue.c`

社区补丁把 3 个函数散落在不相关子系统里（namespace 卷表、回收站设备、namei 删除钩子），
拉进来会连带重写 namespace.c/namei.c。我们用最小实现替代：

```c
trim_mounts_query_by_sb()  ← 后来改由 namespace.c 补丁 0031 提供，已从 shim 移除
trim_trashbin()            ← 返回 -EOPNOTSUPP（无回收站，直接删除）
origin_may_delete()        ← 返回 -EOPNOTSUPP（无 namei 绕过钩子）
```

---

## 六、关键坑 1：`trim_stub.c` 的 weak 桩

```text
fs/trim_stub.c 里有一堆 __weak 函数，全部返回 0/false：
  is_str_num() → false
  is_vol() → 0
  ...
```

补丁 0015 把它们作为**临时桩**，补丁 0034 才删除。我们一开始没删 0034，
导致这些 weak 桩覆盖了 `trimvfs.c` 里的真实实现：

```text
现象: is_str_num("1") 恒返回 false → vol1 识别失败 → type: 0
修复: 删除 fs/trim_stub.c 和 fs/trimvfs_stub.c（即补丁 0034 的效果）
```

**这是最容易踩的坑，症状（type 恒为 0）极难定位。**

---

## 七、关键坑 2：`/volN` 是独立超级块

fnOS 原设计中 `/volN` 是根文件系统的一部分。我们的移植里 `/vol1` 是**独立挂载的 btrfs**，
`sb_is_system_root()` 返回 false，导致：

```text
is_mount_on_vol_d(): if (!sb_is_system_root(dentry->d_sb)) return 0;   ← 提前返回
d_is_vol_path():     同样提前返回
```

**修复**：这两个函数里去掉 `sb_is_system_root` 守卫——路径名匹配 `volN` 已足够判断卷类型。

修复后：

```text
dmesg: [trim-mounts-hash]dentry 'vol1' type: 1   ← 从 0 变成 1 ✅
```

---

## 八、关键坑 3：卷登记（补丁 0031）

`sb->vol_type` 必须在挂载时由 `trim_mounts_insert()` 填入。一开始我们只在 shim 里
实现了 `trim_mounts_query_by_sb()` 直接读 `sb->vol_type`，但没人设置它（恒为 0）。

**修复**：应用补丁 0031（`fs/namespace.c`，180 行，6 个 hunk 在 7.4 上干净应用），
它在 `do_new_mount()` 时调用 `trim_mounts_insert()`，按挂载点名（vol1/vol00/...）
设置 `sb->vol_type`、`sb->vol_path`、`sb->vol_mountpoint`。

---

## 九、编译与验证

### 编译命令

```bash
cd /home/guigui/mainline-work/kernel-tree
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j4 Image
# 注意：改了 fs.h 会触发全量重编（~2000 文件，30+ 分钟）
# 用 systemd-run 跑，不要用 pi 的后台任务（会被会话清理杀掉）：
sudo systemd-run --unit=kbuild --collect --no-block /bin/bash -c \
  'cd /home/guigui/mainline-work/kernel-tree && make ... > /tmp/kb.log 2>&1; echo EXIT=$? >> /tmp/kb.log'
```

### 打包刷入

```bash
cd /home/guigui/mainline-work
rm -f kernel-tree/arch/arm64/boot/{relocate/reloc.bin,uImage}
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j4 uImage
python3 mkimg.py /home/guigui/fnos-ec6109u/firmware/kernel_trimacl4.bin
# 传到盒子后 dd 写 p6
```

### 验证结果（已确认）

```text
内核         : #118 SMP ✅
dmesg        : [trim-mounts-hash]dentry 'vol1' type: 1 ✅
getfattr     : system.trim_acl → "No such attribute"（handler 已注册）✅
trimacl -m   : 写入 system.trim_acl = 0sAQAAAAUAAAAH...（42 字节合法数据）✅
系统稳定性   : 负载 0.37，Web/文件共享/FN Connect 全部正常 ✅
Image 大小   : 31,129,608 / 33,035,392（余量 1.82MB）✅
```

---

## 十、为什么不用移植 11 个系统调用

社区补丁集里有 11 个 `trim_syscall_*`（trimvfs.c 里 1394 行的大部分），
我们保留了代码但没接系统调用表。原因：

- `libtrimacl.so` 的 dyn-sym 里只有 `getxattr/setxattr/faccessat`，**没有 svc**
- 这些 `trim_syscall_*` 是给飞牛自己的 `trim` 命令用的扩展，官方应用的 ACL 路径不依赖它们
- 接系统调用表要改 arm64 unistd 表，增加兼容风险

**如果将来某个功能确实需要这些系统调用，再单独接。**

---

## 十一、遗留问题（非内核层面）

飞牛影视添加媒体库仍报「文件路径无法访问」。分析：

```text
手机 App 1.38.4 每 5 秒 POST /v/api/v1/user/getData → 200 但 41 字节
/v/api/v1/mediadb/sum → {"message":"Not Implemented, please update."}
```

这个字符串硬编码在影视 App 和应用中心里，指向**手机 App 与 fnOS 1.2.1011 的版本契约不匹配**。
内核/trimacl/卷识别已经全部打通，剩余问题在客户端版本。

建议：
1. 用浏览器面板（Web 前端与系统配套）而非手机 App 试
2. 更新手机 App 到最新版
3. 或用 VLC/nPlayer 直接读 SMB（`\\192.168.1.6\...`）

---

## 十二、回滚

如果 trimacl 内核出问题，刷回上一个稳定内核：

```bash
/home/guigui/fnos-ec6109u/firmware/kernel_emmc.bin   # MD5 f48cd060...
```

（该内核含 PCI/MD RAID/watchdog/xtables/ACL 支持，但不含 trimacl 私有补丁）

---

## 十三、补充：应用用户的 POSIX 组权限

trimacl 打通后，相册/影视仍报「无该文件夹访问权限」。这次**不是内核问题**，
而是目录的 POSIX 属组不对：

```text
/vol1/1000/电影   属主 admin:Users(1001)   mode 755
trim-media 用户   组 AppUsers(901), OfficialAppUsers(902)   ← 不在 Users 组
trim.photos 用户  组 AppUsers(901), OfficialAppUsers(902)   ← 同样
→ 只能匹配 other = r-x（只读）
```

正常 fnOS 卷目录带 `system.trim_acl`，通过 `OfficialAppUsers` 组授权给应用；
手动创建的环境没设置这个 ACL，回退到 POSIX 权限后就只读。

修复（对所有卷目录）：

```bash
for d in /vol1/1000 /vol1/1000/电影 /vol1/1000/照片; do
  setfacl -m g:OfficialAppUsers:rwx "$d"
done
```

验证：

```bash
su -s /bin/sh trim-media -c "touch /vol1/1000/电影/_t && echo 可写"
su -s /bin/sh trim.photos -c "touch /vol1/1000/照片/_t && echo 可写"
```

**结论**：在这套移植环境里创建任何给 fnOS 应用用的目录后，都要显式给
`OfficialAppUsers` 组授权，否则应用只读。

---

## 十四、遗留：客户端 `invalid sign`

修复权限后，`/v/api/v1/mediadb/sum` 仍返回：

```json
{"code":5000,"msg":"invalid sign","data":null}
```

这是手机 App 1.38.4 与 fnOS 1.2.1011 的签名/版本契约不匹配（App 计算签名的
方式或密钥与这套拼凑系统不一致）。内核、trimacl、卷识别、POSIX 权限都已打通，
这一层属于用户态客户端问题。可行路径：
1. 用浏览器面板（Web 前端与系统版本配套）操作
2. 更新手机 App
3. 直接用 VLC/nPlayer 读 SMB
