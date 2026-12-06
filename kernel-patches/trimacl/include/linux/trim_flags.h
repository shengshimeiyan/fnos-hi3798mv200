/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_TRIM_FLAGS_H
#define _LINUX_TRIM_FLAGS_H

#include <linux/types.h>
#include <uapi/linux/trim_flags.h>

struct dentry;
struct inode;
struct xattr_handler;

enum trim_inode_flags_cache_state {
	TRIM_INODE_FLAGS_UNKNOWN,
	TRIM_INODE_FLAGS_VALID,
	TRIM_INODE_FLAGS_CORRUPT,
	TRIM_INODE_FLAGS_UNSUPPORTED,
};

enum trimacl_policy {
	TRIMACL_POLICY_TRIM,
	TRIMACL_POLICY_POSIX,
};

int trim_inode_flags_load(struct inode *inode, u64 *flags);
void trim_inode_flags_forget(struct inode *inode);
void trim_inode_flags_init_new(struct inode *inode);

int trimacl_resolve_policy(struct dentry *dentry, unsigned int flags, enum trimacl_policy *policy);
//int trimacl_resolve_policy_at(struct inode *inode, struct dentry *parent, unsigned int flags,
//			      enum trimacl_policy *policy);

extern const struct xattr_handler trim_inode_flags_xattr_handler;

#endif /* _LINUX_TRIM_FLAGS_H */
