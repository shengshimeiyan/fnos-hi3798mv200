/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) T.R.I.M Inc.
 */
#ifndef _LINUX_TRIM_ACL_XATTR_H
#define _LINUX_TRIM_ACL_XATTR_H

#define TRIM_ACL_VERSION  0x0001

typedef struct {
	__le16          e_tag;
	__le16          e_inherit;
	__le32          e_perm;
	__le32          e_id;
} __attribute__ ((__packed__)) trim_acl_entry_t;

typedef struct {
	__le16          a_version;
} __attribute__ ((__packed__)) trim_acl_header_t;

#endif	/* _LINUX_TRIM_ACL_XATTR_H */
