// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) T.R.I.M Inc.
 *
 * fnOS TRIM ACL core. Reconstructed from the fnOS 6.18.18.c1186-trim binary.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/sched.h>
#include <linux/cred.h>
#include <linux/namei.h>
#include <linux/mnt_idmapping.h>
#include <linux/posix_acl.h>
#include <linux/posix_acl_xattr.h>
#include <linux/xattr.h>
#include <linux/export.h>
#include <linux/uaccess.h>
#include <linux/debugfs.h>
#include <linux/device_cgroup.h>
#include <linux/trim_acl.h>
#include <linux/trim_acl_xattr.h>
#include <linux/trim_flags.h>
#include <linux/trimvfs.h>

/*
 * Allocate a new ACL with the specified number of entries.
 */
struct trim_acl *trim_acl_alloc(int count, gfp_t flags)
{
	const size_t size = sizeof(struct trim_acl) + count * sizeof(struct trim_acl_entry);
	struct trim_acl *acl = kmalloc(size, flags);

	if (acl) {
		refcount_set(&acl->a_refcount, 1);
		acl->a_count = count;
	}
	return acl;
}
EXPORT_SYMBOL(trim_acl_alloc);

/*
 * Check if an acl is valid. Returns 0 if it is, or -E... otherwise.
 */
int trim_acl_valid(const struct trim_acl *acl)
{
	const struct trim_acl_entry *pa, *pe;

	if (!acl)
		return -EINVAL;

	FOREACH_TRIMACL_ENTRY(pa, acl, pe) {
		if (pa->e_perm & ~(TRIM_PERM_FULL_CONTROL))
			return -EINVAL;
		if (pa->e_tag > TRIM_ACL_TAG_ALL)
			return -EINVAL;
		if (pa->e_allow != TRIM_ACL_ALLOW && pa->e_allow != TRIM_ACL_DENY)
			return -EINVAL;
		if (pa->e_inherit & ~TRIM_ACL_INHERIT_ALL)
			return -EINVAL;
	}
	return 0;
}
EXPORT_SYMBOL(trim_acl_valid);

/*
 * Convert from in-memory to extended attribute representation.
 */
int trim_acl_to_xattr(const struct trim_acl *acl, void *buffer, size_t size)
{
	trim_acl_xattr_header *ext_acl = buffer;
	trim_acl_xattr_entry *ext_entry;
	int real_size, n;
	unsigned short tag;

	if (!acl)
		return 0;

	real_size = trim_acl_xattr_size(acl->a_count);
	if (!buffer)
		return real_size;
	if (real_size > size)
		return -ERANGE;

	ext_entry = ext_acl->a_entries;
	ext_acl->a_version = cpu_to_le16(TRIM_ACL_XATTR_VERSION);

	for (n = 0; n < acl->a_count; n++, ext_entry++) {
		const struct trim_acl_entry *acl_e = &acl->a_entries[n];

		switch (acl_e->e_tag) {
		case TRIM_ACL_USER:
			tag = TRIM_ACL_XATTR_TAG_ID_USER;
			break;
		case TRIM_ACL_GROUP:
			tag = TRIM_ACL_XATTR_TAG_ID_GROUP;
			break;
		case TRIM_ACL_EVERYONE:
			tag = TRIM_ACL_XATTR_TAG_ID_EVERYONE;
			break;
		case TRIM_ACL_OWNER:
			tag = TRIM_ACL_XATTR_TAG_ID_OWNER;
			break;
		case TRIM_ACL_AUTHENTICATEDUSER:
			tag = TRIM_ACL_XATTR_TAG_ID_AUTHENTICATEDUSER;
			break;
		case TRIM_ACL_SYSTEM:
			tag = TRIM_ACL_XATTR_TAG_ID_SYSTEM;
			break;
		default:
			return -EINVAL;
		}

		switch (acl_e->e_allow) {
		case TRIM_ACL_ALLOW:
			tag |= TRIM_ACL_XATTR_TAG_IS_ALLOW;
			break;
		case TRIM_ACL_DENY:
			tag |= TRIM_ACL_XATTR_TAG_IS_DENY;
			break;
		default:
			return -EINVAL;
		}

		ext_entry->e_tag = cpu_to_le16(tag);
		ext_entry->e_inherit = cpu_to_le16(acl_e->e_inherit);
		ext_entry->e_perm = cpu_to_le32(acl_e->e_perm);
		ext_entry->e_id = cpu_to_le32(acl_e->e_id);
		ext_entry->e_level = cpu_to_le32(acl_e->e_level);
	}
	return real_size;
}
EXPORT_SYMBOL(trim_acl_to_xattr);

struct trim_acl *trim_acl_clone(const struct trim_acl *acl, gfp_t flags)
{
	struct trim_acl *clone = NULL;

	if (acl) {
		clone = kmemdup(acl, sizeof(struct trim_acl) + acl->a_count * sizeof(struct trim_acl_entry), flags);
		if (clone)
			refcount_set(&clone->a_refcount, 1);
	}
	return clone;
}
EXPORT_SYMBOL(trim_acl_clone);

struct trim_acl *trim_acl_realloc(struct trim_acl *acl, unsigned int counts, gfp_t flags)
{
	struct trim_acl *new_acl;

	if (!acl)
		return NULL;

	if (refcount_read(&acl->a_refcount) != 1) {
		printk(KERN_ERR " acl reference count: %d \n ", refcount_read(&acl->a_refcount));
		return NULL;
	}

	new_acl = krealloc(acl, sizeof(struct trim_acl) + counts * sizeof(struct trim_acl_entry), flags);
	if (new_acl)
		new_acl->a_count = counts;
	return new_acl;
}
EXPORT_SYMBOL(trim_acl_realloc);

/*
 * Convert from in-memory to filesystem representation.
 */
void *trim_acl_to_disk(const struct trim_acl *acl, size_t *size)
{
	trim_acl_header_t *ext_acl;
	char *e;
	size_t n;
	unsigned short tag;

	*size = sizeof(trim_acl_header_t) + acl->a_count * sizeof(trim_acl_entry_t);
	ext_acl = kmalloc(*size, GFP_NOFS);
	if (!ext_acl)
		return ERR_PTR(-ENOMEM);
	ext_acl->a_version = cpu_to_le16(TRIM_ACL_VERSION);
	e = (char *)ext_acl + sizeof(trim_acl_header_t);
	for (n = 0; n < acl->a_count; n++) {
		const struct trim_acl_entry *acl_e = &acl->a_entries[n];
		trim_acl_entry_t *entry = (trim_acl_entry_t *)e;

		switch (acl_e->e_tag) {
		case TRIM_ACL_USER:
			tag = TRIM_ACL_XATTR_TAG_ID_USER;
			break;
		case TRIM_ACL_GROUP:
			tag = TRIM_ACL_XATTR_TAG_ID_GROUP;
			break;
		case TRIM_ACL_EVERYONE:
			tag = TRIM_ACL_XATTR_TAG_ID_EVERYONE;
			break;
		case TRIM_ACL_OWNER:
			tag = TRIM_ACL_XATTR_TAG_ID_OWNER;
			break;
		case TRIM_ACL_AUTHENTICATEDUSER:
			tag = TRIM_ACL_XATTR_TAG_ID_AUTHENTICATEDUSER;
			break;
		case TRIM_ACL_SYSTEM:
			tag = TRIM_ACL_XATTR_TAG_ID_SYSTEM;
			break;
		default:
			goto fail;
		}

		switch (acl_e->e_allow) {
		case TRIM_ACL_ALLOW:
			tag |= TRIM_ACL_XATTR_TAG_IS_ALLOW;
			break;
		case TRIM_ACL_DENY:
			tag |= TRIM_ACL_XATTR_TAG_IS_DENY;
			break;
		default:
			goto fail;
		}

		entry->e_tag = cpu_to_le16(tag);
		entry->e_inherit = cpu_to_le16(acl_e->e_inherit);
		entry->e_perm = cpu_to_le32(acl_e->e_perm);
		entry->e_id = cpu_to_le32(acl_e->e_id);
		e += sizeof(trim_acl_entry_t);
	}
	return (char *)ext_acl;

fail:
	kfree(ext_acl);
	return ERR_PTR(-EINVAL);
}
EXPORT_SYMBOL(trim_acl_to_disk);

struct trim_acl *get_cached_trim_acl(struct inode *inode)
{
	struct trim_acl **p = &inode->i_trim_acl, *acl;

	for (;;) {
		rcu_read_lock();
		acl = rcu_dereference(*p);
		if (!acl || is_uncached_trim_acl(acl) || refcount_inc_not_zero(&acl->a_refcount))
			break;
		rcu_read_unlock();
		cpu_relax();
	}
	rcu_read_unlock();
	return acl;
}
EXPORT_SYMBOL(get_cached_trim_acl);

void forget_cached_trim_acl(struct inode *inode)
{
	struct trim_acl *old;

	old = xchg(&inode->i_trim_acl, ACL_NOT_CACHED);
	if (!is_uncached_trim_acl(old))
		trim_acl_release(old);
}
EXPORT_SYMBOL(forget_cached_trim_acl);

void set_cached_trim_acl(struct inode *inode, struct trim_acl *acl)
{
	struct trim_acl *old;

	old = xchg(&inode->i_trim_acl, trim_acl_dup(acl));
	if (!is_uncached_trim_acl(old))
		trim_acl_release(old);
}
EXPORT_SYMBOL(set_cached_trim_acl);

/*
 * Convert from extended attribute to in-memory representation.
 */
struct trim_acl *trim_acl_from_xattr(const void *value, size_t size)
{
	const trim_acl_xattr_header *header = value;
	const trim_acl_xattr_entry *entry = (const void *)(header + 1), *end;
	int count;
	struct trim_acl *acl;
	struct trim_acl_entry *acl_e;
	unsigned short tag;

	if (!value)
		return NULL;
	if (size < sizeof(trim_acl_xattr_header))
		return ERR_PTR(-EINVAL);
	if (header->a_version != cpu_to_le16(TRIM_ACL_XATTR_VERSION))
		return ERR_PTR(-EOPNOTSUPP);

	count = trim_acl_xattr_count(size);
	if (count < 0)
		return ERR_PTR(-EINVAL);
	if (count == 0)
		return NULL;

	acl = trim_acl_alloc(count, GFP_KERNEL);
	if (!acl)
		return ERR_PTR(-ENOMEM);
	acl_e = acl->a_entries;

	for (end = entry + count; entry != end; acl_e++, entry++) {
		tag = le16_to_cpu(entry->e_tag);

		if (tag & TRIM_ACL_XATTR_TAG_ID_USER) {
			acl_e->e_tag = TRIM_ACL_USER;
			acl_e->e_id = le32_to_cpu(entry->e_id);
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_GROUP) {
			acl_e->e_tag = TRIM_ACL_GROUP;
			acl_e->e_id = le32_to_cpu(entry->e_id);
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_EVERYONE) {
			acl_e->e_tag = TRIM_ACL_EVERYONE;
			acl_e->e_id = TRIM_ACL_UNDEFINED_ID;
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_OWNER) {
			acl_e->e_tag = TRIM_ACL_OWNER;
			acl_e->e_id = TRIM_ACL_UNDEFINED_ID;
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_AUTHENTICATEDUSER) {
			acl_e->e_tag = TRIM_ACL_AUTHENTICATEDUSER;
			acl_e->e_id = TRIM_ACL_UNDEFINED_ID;
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_SYSTEM) {
			acl_e->e_tag = TRIM_ACL_SYSTEM;
			acl_e->e_id = TRIM_ACL_UNDEFINED_ID;
		} else {
			goto fail;
		}

		if (tag & TRIM_ACL_XATTR_TAG_IS_ALLOW)
			acl_e->e_allow = TRIM_ACL_ALLOW;
		else if (tag & TRIM_ACL_XATTR_TAG_IS_DENY)
			acl_e->e_allow = TRIM_ACL_DENY;
		else
			goto fail;

		acl_e->e_perm = le32_to_cpu(entry->e_perm);
		acl_e->e_inherit = le16_to_cpu(entry->e_inherit);
		acl_e->e_level = le32_to_cpu(entry->e_level);
	}
	return acl;

fail:
	trim_acl_release(acl);
	return ERR_PTR(-EINVAL);
}
EXPORT_SYMBOL(trim_acl_from_xattr);

static inline int trim_acl_count(size_t size)
{
	size -= sizeof(trim_acl_header_t);
	if (size % sizeof(trim_acl_entry_t))
		return -1;
	return size / sizeof(trim_acl_entry_t);
}

/*
 * Convert from filesystem to in-memory representation.
 */
struct trim_acl *trim_acl_from_disk(const void *value, size_t size)
{
	int n, count;
	struct trim_acl *acl;
	unsigned short tag;

	if (!value)
		return NULL;
	if (size < sizeof(trim_acl_header_t))
		return ERR_PTR(-EINVAL);
	if (((trim_acl_header_t *)value)->a_version != cpu_to_le16(TRIM_ACL_VERSION))
		return ERR_PTR(-EINVAL);
	value = (char *)value + sizeof(trim_acl_header_t);
	count = trim_acl_count(size);
	if (count < 0)
		return ERR_PTR(-EINVAL);
	if (count == 0)
		return NULL;
	acl = trim_acl_alloc(count, GFP_NOFS);
	if (!acl)
		return ERR_PTR(-ENOMEM);
	for (n = 0; n < count; n++) {
		trim_acl_entry_t *entry = (trim_acl_entry_t *)value;

		tag = le16_to_cpu(entry->e_tag);
		if (tag & TRIM_ACL_XATTR_TAG_ID_USER) {
			acl->a_entries[n].e_tag = TRIM_ACL_USER;
			acl->a_entries[n].e_id = le32_to_cpu(entry->e_id);
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_GROUP) {
			acl->a_entries[n].e_tag = TRIM_ACL_GROUP;
			acl->a_entries[n].e_id = le32_to_cpu(entry->e_id);
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_EVERYONE) {
			acl->a_entries[n].e_tag = TRIM_ACL_EVERYONE;
			acl->a_entries[n].e_id = TRIM_ACL_UNDEFINED_ID;
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_OWNER) {
			acl->a_entries[n].e_tag = TRIM_ACL_OWNER;
			acl->a_entries[n].e_id = TRIM_ACL_UNDEFINED_ID;
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_AUTHENTICATEDUSER) {
			acl->a_entries[n].e_tag = TRIM_ACL_AUTHENTICATEDUSER;
			acl->a_entries[n].e_id = TRIM_ACL_UNDEFINED_ID;
		} else if (tag & TRIM_ACL_XATTR_TAG_ID_SYSTEM) {
			acl->a_entries[n].e_tag = TRIM_ACL_SYSTEM;
			acl->a_entries[n].e_id = TRIM_ACL_UNDEFINED_ID;
		} else {
			goto fail;
		}

		if (tag & TRIM_ACL_XATTR_TAG_IS_ALLOW)
			acl->a_entries[n].e_allow = TRIM_ACL_ALLOW;
		else if (tag & TRIM_ACL_XATTR_TAG_IS_DENY)
			acl->a_entries[n].e_allow = TRIM_ACL_DENY;
		else
			goto fail;

		acl->a_entries[n].e_perm = le32_to_cpu(entry->e_perm);
		acl->a_entries[n].e_inherit = le16_to_cpu(entry->e_inherit);
		acl->a_entries[n].e_level = 0;
		value = (char *)value + sizeof(trim_acl_entry_t);
	}
	return acl;

fail:
	trim_acl_release(acl);
	return ERR_PTR(-EINVAL);
}
EXPORT_SYMBOL(trim_acl_from_disk);

static struct trim_acl *get_inode_trim_acl(struct inode *inode)
{
	struct trim_acl *sentinel;
	struct trim_acl **p;
	struct trim_acl *acl;

	acl = get_cached_trim_acl(inode);
	if (!is_uncached_trim_acl(acl))
		return acl;

	if (!IS_TRIMACL_INODE(inode))
		return NULL;

	sentinel = (struct trim_acl *)uncached_acl_sentinel(current);
	p = &inode->i_trim_acl;

	/*
	 * Same protocol as __get_acl(): mark the cache slot with a
	 * per-task sentinel so a concurrent set/forget invalidates us.
	 */
	cmpxchg(p, ACL_NOT_CACHED, sentinel);

	if (!inode->i_op->get_trim_acl) {
		set_cached_trim_acl(inode, NULL);
		return NULL;
	}

	acl = inode->i_op->get_trim_acl(&nop_mnt_idmap, inode);
	if (IS_ERR(acl)) {
		cmpxchg(p, sentinel, ACL_NOT_CACHED);
		return acl;
	}

	trim_acl_dup(acl);
	if (unlikely(!try_cmpxchg(p, &sentinel, acl)))
		trim_acl_release(acl);
	return acl;
}

/* -------------------------------------------------------------------------- */

static int trimacl_debug_level;

#define trimacl_debug(fmt, ...)							\
	do {									\
		if (trimacl_debug_level)					\
			printk(KERN_INFO "[trimacl]" fmt, ##__VA_ARGS__);	\
	} while (0)

/* Debug output with the dentry path as the first %s */
#define trimacl_debug_path(dentry, fmt, ...)					\
	do {									\
		if (trimacl_debug_level > 0) {					\
			char *__buf = kmalloc(PATH_MAX, GFP_NOFS);		\
			if (__buf) {						\
				char *__p = dentry_path_raw(dentry, __buf, PATH_MAX); \
				trimacl_debug(fmt, IS_ERR(__p) ?		\
					      (char *)(dentry)->d_name.name : __p, \
					      ##__VA_ARGS__);			\
				kfree(__buf);					\
			}							\
		}								\
	} while (0)

/* fnOS Administrators group and system user */
#define TRIM_ADMIN_GID		1000
#define TRIM_SYSTEM_UID		712
/* is_vol_d(): external disk */
#define TRIM_VOL_TYPE_EXTERNAL	0x110
/* is_user_dir_d() results */
#define TRIM_USER_DIR_READONLY	0x01
#define TRIM_USER_DIR_READ	0x11
#define TRIM_USER_DIR_FULL	0x12

#define TA_UID(ta)	(TA_NOT_CURRENT(ta) ? (ta)->uid : __kuid_val(current_fsuid()))

static inline bool ta_vfsuid_eq(struct trim_access_t *ta, vfsuid_t vfsuid)
{
	return vfsuid_eq_kuid(vfsuid, KUIDT_INIT(TA_UID(ta)));
}

static inline bool ta_vfsgid_in_group(struct trim_access_t *ta, vfsgid_t vfsgid)
{
	if (TA_NOT_CURRENT(ta))
		return trim_is_in_group(__vfsgid_val(vfsgid), ta->gid_count, ta->gids);
	return vfsgid_in_group_p(vfsgid);
}

static inline bool ta_in_group(struct mnt_idmap *idmap, struct user_namespace *ns, struct trim_access_t *ta,
			       gid_t gid)
{
	if (TA_NOT_CURRENT(ta))
		return trim_is_in_group(gid, ta->gid_count, ta->gids);
	return vfsgid_in_group_p(make_vfsgid(idmap, ns, make_kgid(ns, gid)));
}

static inline bool ta_is_root(struct mnt_idmap *idmap, struct inode *inode, struct trim_access_t *ta)
{
	return (!TA_NOT_CURRENT(ta) && capable_wrt_inode_uidgid(idmap, inode, CAP_DAC_OVERRIDE)) ||
	       (TA_NOT_CURRENT(ta) && ta->uid == 0);
}

/*
 * Does the entry apply at this level?  Level 0 is the object itself,
 * higher levels are inherited from the ancestors.
 */
static inline bool trimacl_entry_applies(const struct trim_acl_entry *pa, int level, umode_t type)
{
	if ((pa->e_inherit & TRIM_ACL_INHERIT_NO_PROPAGATE) && level > 1)
		return false;
	if (level == 0)
		return type != S_IFDIR || (pa->e_inherit & TRIM_ACL_INHERIT_SELF);
	if (type == S_IFDIR)
		return pa->e_inherit & TRIM_ACL_INHERIT_DIR;
	return pa->e_inherit & TRIM_ACL_INHERIT_FILE;
}

/* POSIX rwx (3 bits) -> trim permission */
static inline unsigned int trimacl_rwx_to_perm(umode_t mode)
{
	unsigned int perm = mode & S_IXOTH;

	if (mode & S_IWOTH)
		perm |= TRIM_PERM_WRITABLE;
	if (mode & S_IROTH)
		perm |= TRIM_PERM_READABLE;
	return perm;
}

/* trim permission -> POSIX rwx (3 bits) */
static inline unsigned int trimacl_perm_to_rwx(unsigned int perm)
{
	unsigned int mode = 0;

	if ((perm & TRIM_PERM_READABLE) == TRIM_PERM_READABLE)
		mode |= S_IROTH;
	if ((perm & TRIM_PERM_WRITABLE) == TRIM_PERM_WRITABLE)
		mode |= S_IWOTH;
	if (perm & MAY_EXEC)
		mode |= S_IXOTH;
	return mode;
}

static inline void trimacl_set_entry(struct trim_acl_entry *pa, unsigned short tag, unsigned int id,
				     unsigned int perm, unsigned short inherit)
{
	pa->e_tag = tag;
	pa->e_id = id;
	pa->e_perm = perm;
	pa->e_inherit = inherit;
	pa->e_allow = TRIM_ACL_ALLOW;
}

/*
 * Build the ACL that represents a POSIX mode: owner, owning group and
 * everyone entries plus a terminating EXCLUDE entry that stops
 * inheritance from the ancestors.
 */
static struct trim_acl *trim_acl_from_mode(struct inode *inode, umode_t mode, unsigned int o_perm,
					   unsigned int g_perm, unsigned int e_perm)
{
	unsigned short inherit = S_ISDIR(mode) ? TRIM_ACL_INHERIT_TYPE : 0;
	struct trim_acl *acl;
	gid_t gid = -1;
	int count = 1, n = 0;

	if (o_perm)
		count++;
	if (g_perm) {
		count++;
		gid = from_kgid(i_user_ns(inode), inode->i_gid);
		if (gid == (gid_t)-1)
			return ERR_PTR(-EOVERFLOW);
	}
	if (e_perm)
		count++;

	acl = trim_acl_alloc(count, GFP_KERNEL);
	if (!acl)
		return ERR_PTR(-ENOMEM);

	if (o_perm)
		trimacl_set_entry(&acl->a_entries[n++], TRIM_ACL_OWNER, TRIM_ACL_UNDEFINED_ID, o_perm, inherit);
	if (g_perm)
		trimacl_set_entry(&acl->a_entries[n++], TRIM_ACL_GROUP, gid, g_perm, inherit);
	if (e_perm)
		trimacl_set_entry(&acl->a_entries[n++], TRIM_ACL_EVERYONE, TRIM_ACL_UNDEFINED_ID, e_perm, inherit);
	trimacl_set_entry(&acl->a_entries[n], TRIM_ACL_EVERYONE, TRIM_ACL_UNDEFINED_ID, 0,
			  TRIM_ACL_INHERIT_EXCLUDE);
	return acl;
}

int trim_acl_chmod(struct mnt_idmap *idmap, struct dentry *dentry, umode_t mode)
{
	enum trimacl_policy policy = TRIMACL_POLICY_TRIM;
	struct inode *inode;
	struct trim_acl *acl;
	unsigned int o_perm, g_perm, e_perm;
	int ret;

	ret = trimacl_resolve_policy(dentry, 0, &policy);
	if (ret)
		return ret;
	if (policy == TRIMACL_POLICY_POSIX)
		return posix_acl_chmod(idmap, dentry, mode);

	inode = d_inode(dentry);
	if (!IS_TRIMACL_INODE(inode))
		return 0;
	if (!inode->i_op->set_trim_acl)
		return -EOPNOTSUPP;

	acl = get_inode_trim_acl(inode);
	if (IS_ERR(acl)) {
		if (PTR_ERR(acl) == -EOPNOTSUPP)
			return 0;
		return PTR_ERR(acl);
	}

	o_perm = trimacl_rwx_to_perm(mode >> 6);
	g_perm = trimacl_rwx_to_perm(mode >> 3);
	e_perm = trimacl_rwx_to_perm(mode);

	if (acl) {
		struct user_namespace *ns = i_user_ns(inode);
		unsigned int found = 0, others = 0, protected = 0, n;

		/* Nothing to do if the ACL already is exactly the mode */
		for (n = 0; n < acl->a_count; n++) {
			struct trim_acl_entry *pa = &acl->a_entries[n];

			switch (pa->e_tag) {
			case TRIM_ACL_OWNER:
				if (pa->e_allow == TRIM_ACL_ALLOW && pa->e_perm == o_perm &&
				    (!S_ISDIR(mode) || pa->e_inherit == TRIM_ACL_INHERIT_TYPE)) {
					found |= TRIM_ACL_OWNER;
					continue;
				}
				break;
			case TRIM_ACL_GROUP:
				if (pa->e_allow == TRIM_ACL_ALLOW && pa->e_perm == g_perm &&
				    (!S_ISDIR(mode) || pa->e_inherit == TRIM_ACL_INHERIT_TYPE)) {
					kgid_t gid = make_kgid(ns, pa->e_id);

					if (gid_valid(gid) && gid_eq(gid, inode->i_gid)) {
						found |= TRIM_ACL_GROUP;
						continue;
					}
				}
				break;
			case TRIM_ACL_EVERYONE:
				if (pa->e_allow == TRIM_ACL_ALLOW && pa->e_perm == e_perm &&
				    (!S_ISDIR(mode) || pa->e_inherit == TRIM_ACL_INHERIT_TYPE)) {
					found |= TRIM_ACL_EVERYONE;
					continue;
				}
				break;
			}
			if (pa->e_inherit & TRIM_ACL_INHERIT_EXCLUDE)
				protected = 1;
			else
				others++;
		}
		if (!(found & TRIM_ACL_OWNER) && !o_perm)
			found |= TRIM_ACL_OWNER;
		if (!(found & TRIM_ACL_GROUP) && !g_perm)
			found |= TRIM_ACL_GROUP;
		if (!(found & TRIM_ACL_EVERYONE) && !e_perm)
			found |= TRIM_ACL_EVERYONE;
		if (found == (TRIM_ACL_OWNER | TRIM_ACL_GROUP | TRIM_ACL_EVERYONE) && !others && protected) {
			trim_acl_release(acl);
			return 0;
		}
		trim_acl_release(acl);
	}

	acl = trim_acl_from_mode(inode, mode, o_perm, g_perm, e_perm);
	if (IS_ERR(acl))
		return PTR_ERR(acl);

	ret = inode->i_op->set_trim_acl(idmap, inode, acl);
	trim_acl_release(acl);
	trimacl_debug("trim_acl_chmod: '%s', mode=%u, acl=%p, return %d\n", dentry->d_name.name, mode, acl, ret);
	return ret;
}
EXPORT_SYMBOL(trim_acl_chmod);

int aclv2_mode_to_posix_mode(int mask)
{
	int mode = 0;

	if (mask & TRIM_PERM_READABLE)
		mode |= MAY_READ;
	if (mask & TRIM_PERM_FULL_WRITABLE)
		mode |= MAY_WRITE;
	if (mask & MAY_EXEC)
		mode |= MAY_EXEC;
	return mode | (mask & ~TRIM_PERM_FULL_CONTROL);
}

/*
 * Evaluate one ACL for @want.  Returns 0 when everything is allowed,
 * -EACCES when denied, 1 when the ancestors have to be checked.
 */
static int trimacl_acl_permission(struct mnt_idmap *idmap, struct inode *inode, struct trim_acl *acl,
				  umode_t type, vfsuid_t owner, unsigned int want, int level,
				  struct trim_access_t *ta, unsigned int *allowed_out)
{
	struct user_namespace *ns = i_user_ns(inode);
	const struct trim_acl_entry *pa, *pe;
	unsigned int allowed = 0, perm;
	int excluded = 0;

	FOREACH_TRIMACL_ENTRY(pa, acl, pe) {
		if (pa->e_inherit & TRIM_ACL_INHERIT_EXCLUDE) {
			excluded = 1;
			continue;
		}
		if (!trimacl_entry_applies(pa, level, type))
			continue;

		perm = pa->e_perm & TRIM_PERM_FULL_CONTROL;
		if (pa->e_allow & TRIM_ACL_ALLOW) {
			switch (pa->e_tag) {
			case TRIM_ACL_EVERYONE:
				allowed |= perm;
				break;
			case TRIM_ACL_USER:
				if (ta_vfsuid_eq(ta, make_vfsuid(idmap, ns, make_kuid(ns, pa->e_id))))
					allowed |= perm;
				break;
			case TRIM_ACL_GROUP:
				if (ta_vfsgid_in_group(ta, make_vfsgid(idmap, ns, make_kgid(ns, pa->e_id))))
					allowed |= perm;
				break;
			case TRIM_ACL_OWNER:
				if (ta_vfsuid_eq(ta, owner))
					allowed |= perm;
				break;
			default:
				return -EIO;
			}
		} else {
			switch (pa->e_tag) {
			case TRIM_ACL_EVERYONE:
				break;
			case TRIM_ACL_USER:
				if (!ta_vfsuid_eq(ta, make_vfsuid(idmap, ns, make_kuid(ns, pa->e_id))))
					continue;
				break;
			case TRIM_ACL_GROUP:
				if (!ta_vfsgid_in_group(ta, make_vfsgid(idmap, ns, make_kgid(ns, pa->e_id))))
					continue;
				break;
			case TRIM_ACL_OWNER:
				if (!ta_vfsuid_eq(ta, owner))
					continue;
				break;
			default:
				return -EIO;
			}
			if (perm & want)
				return -EACCES;
		}
	}

	allowed &= want;
	*allowed_out = allowed;
	if (allowed == want)
		return 0;
	return excluded ? -EACCES : 1;
}

/*
 * Check @mask against the ACL of @dentry and, for what is not decided
 * yet, against the inheritable entries of its ancestors.
 */
int trimacl_check_acl(struct mnt_idmap *idmap, struct dentry *dentry, int mask, struct trim_access_t *ta)
{
	struct inode *inode = d_inode(dentry);
	struct trim_acl *acl;
	unsigned int want, allowed;
	umode_t type;
	vfsuid_t owner;
	int level = 0, ret;

	if (!inode)
		return -ENOENT;

	type = inode->i_mode & S_IFMT;
	owner = i_uid_into_vfsuid(idmap, inode);
	want = mask & TRIM_PERM_FULL_CONTROL;
	if (!want)
		return 0;

	dentry = dget(dentry);
	for (;;) {
		inode = d_inode(dentry);
		if (!inode) {
			ret = -ENOENT;
			break;
		}
		acl = get_inode_trim_acl(inode);
		if (IS_ERR(acl)) {
			ret = PTR_ERR(acl);
			break;
		}
		if (acl) {
			allowed = 0;
			ret = trimacl_acl_permission(idmap, inode, acl, type, owner, want, level, ta, &allowed);
			trim_acl_release(acl);
			trimacl_debug("    '%s' trimacl_acl_permission: mask=%X allowed=%X return %d\n",
				      dentry->d_name.name, want, allowed, ret);
			if (ret <= 0)
				break;
			want &= ~allowed;
			if (!want) {
				ret = 0;
				break;
			}
		}
		if (IS_ROOT(dentry)) {
			ret = -EACCES;
			break;
		}
		level++;
		{
			struct dentry *parent = dget_parent(dentry);

			dput(dentry);
			dentry = parent;
		}
	}
	dput(dentry);
	return ret;
}

int trim_generic_permission_ta(struct mnt_idmap *idmap, struct dentry *dentry, int mask, struct trim_access_t *ta)
{
	enum trimacl_policy policy = TRIMACL_POLICY_TRIM;
	struct inode *inode;
	int ret, vol_type, access;

	ret = trimacl_resolve_policy(dentry, mask, &policy);
	if (ret)
		return ret;

	if (policy == TRIMACL_POLICY_POSIX) {
		mask = aclv2_mode_to_posix_mode(mask);
		if (ta)
			return posixacl_access_permission_check(idmap, d_inode(dentry), mask, ta);
		return inode_permission(idmap, d_inode(dentry), mask);
	}

	if (ta_is_root(idmap, d_inode(dentry), ta))
		goto full_access;

	vol_type = is_vol_d(dentry);
	if (!vol_type)
		goto check;

	inode = d_inode(dentry);
	/* Traversing directories on a volume is always allowed */
	if (S_ISDIR(inode->i_mode))
		mask &= ~MAY_EXEC;
	if (!(mask & TRIM_PERM_FULL_CONTROL))
		return 0;

	if (TA_UID(ta) == TRIM_SYSTEM_UID)
		goto read_access;

	/* External disks are for administrators unless enabled for everyone */
	if (vol_type == TRIM_VOL_TYPE_EXTERNAL && !g_external_disk_access &&
	    !ta_in_group(idmap, i_user_ns(inode), ta, TRIM_ADMIN_GID))
		return -EACCES;

	if (!(ta && (ta->flags & TRIM_ACCESS_FLAG_IGNORE_ADMINS)) &&
	    ta_in_group(idmap, i_user_ns(inode), ta, TRIM_ADMIN_GID))
		goto full_access;

	switch (is_user_dir_d(dentry, TA_UID(ta), vol_type)) {
	case TRIM_USER_DIR_FULL:
		goto full_access;
	case TRIM_USER_DIR_READ:
		if (mask & TRIM_PERM_FULL_WRITABLE)
			return -EACCES;
		goto read_access;
	case TRIM_USER_DIR_READONLY:
		if (mask & TRIM_PERM_FULL_WRITABLE)
			return -EACCES;
		return trimacl_check_acl(idmap, dentry, mask, ta);
	}

	access = 0;
	if (is_team_trashbin_dir_and_check_acl_d(dentry, mask, idmap, ta, &access))
		return access;
	return trimacl_check_acl(idmap, dentry, mask, ta);

full_access:
	if (S_ISDIR(d_inode(dentry)->i_mode))
		return ret;
	mask &= ~(TRIM_PERM_FULL_CONTROL & ~MAY_EXEC);
	goto check;

read_access:
	if (S_ISDIR(d_inode(dentry)->i_mode))
		mask &= ~(TRIM_PERM_READABLE | MAY_EXEC);
	else
		mask &= ~TRIM_PERM_READABLE;

check:
	if (!(mask & TRIM_PERM_FULL_CONTROL))
		return ret;
	return trimacl_check_acl(idmap, dentry, mask, ta);
}

int trim_permission(struct mnt_idmap *idmap, struct dentry *dentry, int mask)
{
	struct inode *inode = d_inode(dentry);
	int retval;

	trimacl_debug_path(dentry, "trim_permission: '%s', uid=%u, mask=%X\n",
			   __kuid_val(current_fsuid()), mask);

	if (unlikely(mask & TRIM_PERM_FULL_WRITABLE)) {
		struct super_block *sb = inode->i_sb;
		umode_t mode = inode->i_mode;

		/* Nobody gets write access to a read-only fs. */
		if ((sb_rdonly(sb) || (sb->s_flags & SB_TRIM_RO)) &&
		    (S_ISREG(mode) || S_ISDIR(mode) || S_ISLNK(mode)))
			return -EROFS;
	}

	if (unlikely(mask & MAY_WRITE)) {
		/* Nobody gets write access to an immutable file. */
		if (unlikely(IS_IMMUTABLE(inode)))
			return -EPERM;
		if (unlikely(HAS_UNMAPPED_ID(idmap, inode)))
			return -EACCES;
	}

	if (unlikely(mask & MAY_NOT_BLOCK))
		return -ECHILD;

	if (inode->i_op->trim_permission)
		retval = inode->i_op->trim_permission(idmap, dentry, mask);
	else
		retval = trim_generic_permission(idmap, dentry, mask);
	if (!retval && (mask & (MAY_READ | MAY_WRITE)))
		retval = devcgroup_inode_permission(inode, mask);

	trimacl_debug_path(dentry, "trim_permission: '%s', uid=%u, mask=%X, return %d\n",
			   __kuid_val(current_fsuid()), mask, retval);
	return retval;
}
EXPORT_SYMBOL(trim_permission);

int trim_xattr_permission(struct mnt_idmap *idmap, const char *name, struct dentry *dentry, unsigned int perm)
{
	if (!name || strcmp(name, TRIM_ACL_XATTR_ACCESS))
		return 0;
	if (perm != MAY_READ_PERMISSION && perm != MAY_WRITE_PERMISSION)
		return 0;
	if (!IS_TRIMACL(dentry))
		return -EOPNOTSUPP;
	if (inode_owner_or_capable(idmap, d_inode(dentry)))
		return 0;
	return trim_permission(idmap, dentry, perm);
}
EXPORT_SYMBOL(trim_xattr_permission);

/*
 * Collect the ACL entries of @dentry and the inheritable entries of its
 * ancestors.  e_level is the distance to @dentry, negative once a
 * protected (EXCLUDE) ACL was passed with FORCE_INHERIT.
 */
int trimacl_get_trimacl_xattr_all(struct mnt_idmap *idmap, struct dentry *dentry, unsigned flags,
				  void __user *buffer, size_t buffer_size)
{
	struct inode *inode = d_inode(dentry);
	struct trim_acl *all, *acl;
	unsigned int cap = 0;
	bool excluded = false;
	umode_t type;
	int level = 0, ret, size;
	void *kbuf;

	if (!inode)
		return -ENOENT;
	if (!IS_TRIMACL_INODE(inode))
		return -EPERM;

	ret = trim_xattr_permission(idmap, TRIM_ACL_XATTR_ACCESS, dentry, MAY_READ_PERMISSION);
	if (ret)
		return ret;

	type = inode->i_mode & S_IFMT;
	all = trim_acl_alloc(0, GFP_KERNEL);
	if (!all)
		return -ENOMEM;

	dentry = dget(dentry);
	for (;;) {
		inode = d_inode(dentry);
		if (!inode) {
			ret = -ENOENT;
			goto out;
		}
		acl = get_inode_trim_acl(inode);
		if (IS_ERR(acl)) {
			ret = PTR_ERR(acl);
			goto out;
		}
		if (acl) {
			const struct trim_acl_entry *pa, *pe;
			unsigned int e_level = excluded ? -level : level;
			bool new_excluded = false;

			ret = 0;
			FOREACH_TRIMACL_ENTRY(pa, acl, pe) {
				struct trim_acl_entry *e;
				unsigned int count;

				if (pa->e_inherit & TRIM_ACL_INHERIT_EXCLUDE) {
					if (level) {
						ret = 1;
						continue;
					}
					if (flags & TRIM_GET_TRIMACL_XATTR_FLAG_FORCE_INHERIT)
						new_excluded = true;
					else
						ret = 1;
				} else if (level && !trimacl_entry_applies(pa, level, type)) {
					continue;
				}

				if (all->a_count == UINT_MAX) {
					ret = -EOVERFLOW;
					break;
				}
				count = all->a_count + 1;
				if (count > cap) {
					unsigned int new_cap = cap ? cap : 16;
					struct trim_acl *new_all;

					while (new_cap < count) {
						if ((int)new_cap < 0) {
							new_cap = UINT_MAX;
							break;
						}
						new_cap <<= 1;
					}
					new_all = kvrealloc(all, sizeof(struct trim_acl) +
							    new_cap * sizeof(struct trim_acl_entry), GFP_KERNEL);
					if (!new_all) {
						ret = -ENOMEM;
						break;
					}
					all = new_all;
					cap = new_cap;
				}
				e = &all->a_entries[all->a_count];
				e->e_level = e_level;
				e->e_allow = pa->e_allow;
				e->e_id = pa->e_id;
				e->e_inherit = pa->e_inherit;
				e->e_perm = pa->e_perm;
				e->e_tag = pa->e_tag;
				all->a_count = count;
			}
			if (new_excluded)
				excluded = new_excluded;
			trim_acl_release(acl);
			trimacl_debug("    '%s' __trimacl_get_acl_xattr: return %d\n", dentry->d_name.name, ret);
			if (ret == 1)
				break;
			if (ret)
				goto out;
		}
		if (IS_ROOT(dentry))
			break;
		level++;
		{
			struct dentry *parent = dget_parent(dentry);

			dput(dentry);
			dentry = parent;
		}
	}

	if (!all->a_count) {
		ret = 0;
		goto out;
	}
	size = trim_acl_xattr_size(all->a_count);
	ret = size;
	if (size <= 0 || !buffer)
		goto out;
	if (buffer_size < size) {
		ret = -ERANGE;
		goto out;
	}
	kbuf = kmalloc(size, GFP_KERNEL);
	if (!kbuf) {
		ret = -ENOMEM;
		goto out;
	}
	ret = trim_acl_to_xattr(all, kbuf, size);
	if (ret > 0 && copy_to_user(buffer, kbuf, ret))
		ret = -EFAULT;
	kfree(kbuf);
out:
	dput(dentry);
	trim_acl_release(all);
	return ret;
}
EXPORT_SYMBOL(trimacl_get_trimacl_xattr_all);

int trim_may_delete(struct mnt_idmap *idmap, struct dentry *victim, struct inode *dir)
{
	enum trimacl_policy policy = TRIMACL_POLICY_TRIM;
	enum trimacl_policy victim_policy = TRIMACL_POLICY_TRIM;
	int error;

	error = trimacl_resolve_policy(victim->d_parent, 0, &policy);
	if (error)
		return error;
	if (policy == TRIMACL_POLICY_POSIX)
		return inode_permission(idmap, dir, MAY_WRITE | MAY_EXEC);

	error = trimacl_resolve_policy(victim, 0, &victim_policy);
	if (error)
		return error;
	if (victim_policy == TRIMACL_POLICY_POSIX)
		goto parent;

	if (dir->i_op->trim_may_delete)
		return dir->i_op->trim_may_delete(idmap, victim, dir);

	/* MAY_DEL on the victim or MAY_DEL_CHILD on the parent */
	error = trim_permission(idmap, victim, MAY_DEL);
	if (!error)
		return 0;
parent:
	return trim_permission(idmap, victim->d_parent, MAY_DEL_CHILD);
}
EXPORT_SYMBOL(trim_may_delete);

int trim_generic_permission(struct mnt_idmap *idmap, struct dentry *dentry, int mask)
{
	return trim_generic_permission_ta(idmap, dentry, mask, NULL);
}

/*
 * One ACL: what it allows and denies for @mask (bits not decided yet).
 * Returns 1 to continue with the ancestors, 0 when the ACL is protected.
 */
static int __trimacl_calc_permission(struct mnt_idmap *idmap, struct inode *inode, struct trim_acl *acl,
				     umode_t type, vfsuid_t owner, unsigned int mask, int level,
				     struct trim_access_t *ta, unsigned int *allow_out, unsigned int *deny_out)
{
	struct user_namespace *ns = i_user_ns(inode);
	const struct trim_acl_entry *pa, *pe;
	unsigned int allow = 0, deny = 0, perm;
	int excluded = 0, ret;

	FOREACH_TRIMACL_ENTRY(pa, acl, pe) {
		if (pa->e_inherit & TRIM_ACL_INHERIT_EXCLUDE) {
			excluded = 1;
			continue;
		}
		if (!trimacl_entry_applies(pa, level, type))
			continue;

		perm = pa->e_perm & TRIM_PERM_FULL_CONTROL;
		if (pa->e_allow & TRIM_ACL_ALLOW) {
			switch (pa->e_tag) {
			case TRIM_ACL_EVERYONE:
				allow |= perm;
				break;
			case TRIM_ACL_USER:
				if (ta_vfsuid_eq(ta, make_vfsuid(idmap, ns, make_kuid(ns, pa->e_id))))
					allow |= perm;
				break;
			case TRIM_ACL_GROUP:
				if (ta_vfsgid_in_group(ta, make_vfsgid(idmap, ns, make_kgid(ns, pa->e_id))))
					allow |= perm;
				break;
			case TRIM_ACL_OWNER:
				if (ta_vfsuid_eq(ta, owner))
					allow |= perm;
				break;
			default:
				ret = -EIO;
				goto out;
			}
		} else {
			switch (pa->e_tag) {
			case TRIM_ACL_EVERYONE:
				deny |= perm;
				break;
			case TRIM_ACL_USER:
				if (ta_vfsuid_eq(ta, make_vfsuid(idmap, ns, make_kuid(ns, pa->e_id))))
					deny |= perm;
				break;
			case TRIM_ACL_GROUP:
				if (ta_vfsgid_in_group(ta, make_vfsgid(idmap, ns, make_kgid(ns, pa->e_id))))
					deny |= perm;
				break;
			case TRIM_ACL_OWNER:
				if (ta_vfsuid_eq(ta, owner))
					deny |= perm;
				break;
			default:
				ret = -EIO;
				goto out;
			}
		}
	}
	ret = excluded ? 0 : 1;
out:
	allow &= mask;
	deny &= mask;
	*deny_out = deny;
	*allow_out = allow & ~deny;
	return ret;
}

unsigned int trimacl_calc_permission(struct mnt_idmap *idmap, struct dentry *dentry, struct trim_access_t *ta)
{
	struct inode *inode = d_inode(dentry);
	unsigned int allowed = 0, denied = 0, allow, deny;
	struct trim_acl *acl;
	umode_t type;
	vfsuid_t owner;
	int level = 0, ret;

	if (!inode)
		return 0;

	type = inode->i_mode & S_IFMT;
	owner = i_uid_into_vfsuid(idmap, inode);

	dentry = dget(dentry);
	for (;;) {
		inode = d_inode(dentry);
		if (!inode)
			goto fail;
		acl = get_inode_trim_acl(inode);
		if (IS_ERR(acl))
			goto fail;
		if (acl) {
			ret = __trimacl_calc_permission(idmap, inode, acl, type, owner, ~(allowed | denied),
							level, ta, &allow, &deny);
			denied |= deny;
			allowed |= allow;
			trim_acl_release(acl);
			trimacl_debug("    '%s' __trimacl_calc_permission: uid=%u (allow: %X, deny: %X) return %d\n",
				      dentry->d_name.name, TA_UID(ta), allow, deny, ret);
			if (!ret || (allowed | denied) == TRIM_PERM_FULL_CONTROL)
				break;
			if (ret < 0)
				goto fail;
		}
		if (IS_ROOT(dentry))
			break;
		level++;
		{
			struct dentry *parent = dget_parent(dentry);

			dput(dentry);
			dentry = parent;
		}
	}
	dput(dentry);
	return allowed;

fail:
	dput(dentry);
	return 0;
}

int trimacl_get_permission(struct mnt_idmap *idmap, struct dentry *dentry, struct trim_access_t *ta)
{
	enum trimacl_policy policy = TRIMACL_POLICY_TRIM;
	unsigned int granted = 0, limit = ~0U, perm;
	struct inode *inode;
	int ret, vol_type;

	ret = trimacl_resolve_policy(dentry, 0, &policy);
	if (ret)
		return ret;
	if (policy == TRIMACL_POLICY_POSIX)
		return posixacl_get_permission(idmap, d_inode(dentry), ta);

	if (ta_is_root(idmap, d_inode(dentry), ta))
		goto full_access;

	vol_type = is_vol_d(dentry);
	if (!vol_type)
		goto calc;

	inode = d_inode(dentry);
	/* Traversing directories on a volume is always allowed */
	granted = S_ISDIR(inode->i_mode) ? MAY_EXEC : 0;

	if (TA_UID(ta) == TRIM_SYSTEM_UID) {
		granted |= TRIM_PERM_READABLE;
		goto calc;
	}

	if (vol_type == TRIM_VOL_TYPE_EXTERNAL && !g_external_disk_access &&
	    !ta_in_group(idmap, i_user_ns(inode), ta, TRIM_ADMIN_GID))
		return ret;

	if (!(ta && (ta->flags & TRIM_ACCESS_FLAG_IGNORE_ADMINS)) &&
	    ta_in_group(idmap, i_user_ns(inode), ta, TRIM_ADMIN_GID))
		goto full_access;

	switch (is_user_dir_d(dentry, TA_UID(ta), vol_type)) {
	case TRIM_USER_DIR_FULL:
		goto full_access;
	case TRIM_USER_DIR_READ:
		granted |= TRIM_PERM_READABLE;
		limit = ~TRIM_PERM_FULL_WRITABLE;
		goto calc;
	case TRIM_USER_DIR_READONLY:
		limit = ~TRIM_PERM_FULL_WRITABLE;
		goto calc;
	}

	perm = 0;
	if (is_team_trashbin_dir_and_get_permission_d(dentry, idmap, ta, &perm))
		return perm;
	goto calc;

full_access:
	if (S_ISDIR(d_inode(dentry)->i_mode))
		return TRIM_PERM_FULL_CONTROL;
	granted = TRIM_PERM_FULL_CONTROL & ~MAY_EXEC;
	limit = ~0U;

calc:
	perm = (trimacl_calc_permission(idmap, dentry, ta) | granted) & limit;
	trimacl_debug("'%s' trimacl_get_permission: uid=%u return %X\n", dentry->d_name.name, TA_UID(ta), perm);
	return perm;
}

struct trimacl_mode_perm {
	unsigned int o_allow, o_deny;
	unsigned int g_allow, g_deny;
	unsigned int e_allow, e_deny;
};

static int __trimacl_to_mode(struct inode *owner_inode, struct trim_acl *acl, umode_t type, int level,
			     const struct trimacl_mode_perm *mp, struct trimacl_mode_perm *cur)
{
	struct user_namespace *ns = i_user_ns(owner_inode);
	unsigned int o_mask = ~(mp->o_allow | mp->o_deny);
	unsigned int g_mask = ~(mp->g_allow | mp->g_deny);
	unsigned int e_mask = ~(mp->e_allow | mp->e_deny);
	unsigned int o_allow = 0, o_deny = 0, g_allow = 0, g_deny = 0, e_allow = 0, e_deny = 0, perm;
	const struct trim_acl_entry *pa, *pe;
	int excluded = 0, ret;
	kgid_t gid;

	FOREACH_TRIMACL_ENTRY(pa, acl, pe) {
		if (pa->e_inherit & TRIM_ACL_INHERIT_EXCLUDE) {
			excluded = 1;
			continue;
		}
		if (!trimacl_entry_applies(pa, level, type))
			continue;

		perm = pa->e_perm & TRIM_PERM_FULL_CONTROL;
		if (pa->e_allow & TRIM_ACL_ALLOW) {
			switch (pa->e_tag) {
			case TRIM_ACL_EVERYONE:
				e_allow |= perm;
				break;
			case TRIM_ACL_OWNER:
				o_allow |= perm;
				break;
			case TRIM_ACL_GROUP:
				gid = make_kgid(ns, pa->e_id);
				if (gid_valid(gid) && gid_eq(gid, owner_inode->i_gid))
					g_allow |= perm;
				break;
			case TRIM_ACL_USER:
				break;
			default:
				ret = -EIO;
				goto out;
			}
		} else {
			switch (pa->e_tag) {
			case TRIM_ACL_EVERYONE:
				e_deny |= perm;
				break;
			case TRIM_ACL_OWNER:
				o_deny |= perm;
				break;
			case TRIM_ACL_GROUP:
				gid = make_kgid(ns, pa->e_id);
				if (gid_valid(gid) && gid_eq(gid, owner_inode->i_gid))
					g_deny |= perm;
				break;
			case TRIM_ACL_USER:
				break;
			default:
				ret = -EIO;
				goto out;
			}
		}
	}
	ret = excluded ? 0 : 1;
out:
	cur->o_deny = o_deny & o_mask;
	cur->o_allow = o_allow & o_mask & ~o_deny;
	cur->g_deny = g_deny & g_mask;
	cur->g_allow = g_allow & g_mask & ~g_deny;
	cur->e_deny = e_deny & e_mask;
	cur->e_allow = e_allow & e_mask & ~e_deny;
	return ret;
}

unsigned int trimacl_to_mode(struct mnt_idmap *idmap, struct dentry *dentry)
{
	struct inode *owner_inode = d_inode(dentry), *inode;
	struct trimacl_mode_perm mp = {}, cur;
	struct trim_acl *acl;
	unsigned int mode;
	umode_t type;
	int level = 0, ret;

	if (!owner_inode)
		return 0;
	type = owner_inode->i_mode & S_IFMT;

	dentry = dget(dentry);
	for (;;) {
		inode = d_inode(dentry);
		if (!inode) {
			ret = -ENOENT;
			goto fail;
		}
		acl = get_inode_trim_acl(inode);
		if (IS_ERR(acl)) {
			ret = PTR_ERR(acl);
			goto fail;
		}
		if (acl) {
			ret = __trimacl_to_mode(owner_inode, acl, type, level, &mp, &cur);
			mp.o_allow |= cur.o_allow;
			mp.o_deny |= cur.o_deny;
			mp.g_allow |= cur.g_allow;
			mp.g_deny |= cur.g_deny;
			mp.e_allow |= cur.e_allow;
			mp.e_deny |= cur.e_deny;
			trim_acl_release(acl);
			trimacl_debug("    '%s' __trimacl_to_mode: (o_allow: %X, o_deny: %X, e_allow: %X, e_deny: %X) return %d\n",
				      dentry->d_name.name, cur.o_allow, cur.o_deny, cur.e_allow, cur.e_deny, ret);
			if (!ret)
				break;
			if ((mp.o_allow | mp.o_deny) == TRIM_PERM_FULL_CONTROL &&
			    (mp.g_allow | mp.g_deny) == TRIM_PERM_FULL_CONTROL &&
			    (mp.e_allow | mp.e_deny) == TRIM_PERM_FULL_CONTROL)
				break;
			if (ret < 0)
				goto fail;
		}
		if (IS_ROOT(dentry))
			break;
		level++;
		{
			struct dentry *parent = dget_parent(dentry);

			dput(dentry);
			dentry = parent;
		}
	}

	mode = trimacl_perm_to_rwx(mp.o_allow) << 6 | trimacl_perm_to_rwx(mp.g_allow) << 3 |
	       trimacl_perm_to_rwx(mp.e_allow);
	trimacl_debug("'%s' trimacl_to_mode: %o\n", dentry->d_name.name, mode);
	dput(dentry);
	return mode;

fail:
	trimacl_debug("'%s' trimacl_to_mode: %o [error: %d]\n", dentry->d_name.name, 0, ret);
	dput(dentry);
	return 0;
}

int trim_to_mode(struct mnt_idmap *idmap, struct dentry *dentry, struct kstat *stat)
{
	struct inode *inode = d_inode(dentry);
	enum trimacl_policy policy = TRIMACL_POLICY_TRIM;
	umode_t mode;
	int error;

	if (inode->i_op->trim_acl_to_mode)
		return inode->i_op->trim_acl_to_mode(idmap, dentry, stat);

	error = trimacl_resolve_policy(dentry, 0, &policy);
	if (error || policy == TRIMACL_POLICY_POSIX)
		return error;

	mode = trimacl_to_mode(idmap, dentry);
	stat->mode = (stat->mode & ~S_IRWXUGO) | (mode & S_IRWXUGO);
	return 0;
}
EXPORT_SYMBOL(trim_to_mode);

static int __init trimacl_debug_init_function(void)
{
	debugfs_create_u32("trimacl_debug_print_level", 0644, NULL, &trimacl_debug_level);
	return 0;
}
fs_initcall(trimacl_debug_init_function);
