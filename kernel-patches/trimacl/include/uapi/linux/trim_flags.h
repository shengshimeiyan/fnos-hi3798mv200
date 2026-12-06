/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_LINUX_TRIM_FLAGS_H
#define _UAPI_LINUX_TRIM_FLAGS_H

#include <linux/types.h>

#define TRIM_INODE_FLAGS_XATTR "system.trim_flags"
#define TRIM_INODE_FLAGS_XATTR_VERSION 1

#define TRIM_INODE_F_POSIX_ACL (1ULL << 0)

struct trim_inode_flags_xattr_v1 {
	__le16 version;
	__le16 size;
	__le32 reserved;
	__le64 flags;
} __attribute__((__packed__));

#endif /* _UAPI_LINUX_TRIM_FLAGS_H */
