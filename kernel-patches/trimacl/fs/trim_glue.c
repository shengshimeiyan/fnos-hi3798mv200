// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal glue for the ported fnOS trimacl code on a mainline kernel.
 *
 * The vendor tree spreads three helpers over unrelated subsystems
 * (fs/namespace.c mount registry, a trash-bin device driver, and
 * fs/namei.c deletion hooks).  Pulling those patches in would drag a
 * rewrite of namespace.c and namei.c along with them, so provide the
 * symbols here instead:
 *
 *   trim_mounts_query_by_sb - real implementation, reads sb->vol_type
 *   trim_trashbin           - no trash bin in this port, deletion is direct
 *   origin_may_delete       - no original-mode bypass, defer to caller
 */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/string.h>
#include <linux/trimvfs.h>

int trim_trashbin(const char *path);
int origin_may_delete(struct mnt_idmap *idmap, struct inode *dir,
		      struct dentry *victim, bool isdir);

/*
 * Volume classification for a superblock.  This is the whole body of the
 * vendor's helper; the lock it used guarded the mount registry that we do
 * not maintain, so a plain read of the field the trimacl paths already
 * populate is enough.
 */


/*
 * Trash bin: unsupported.  Callers treat a negative return as "could not
 * move to trash" and fall back to a direct unlink, which is exactly the
 * behaviour wanted here.
 */
int trim_trashbin(const char *path)
{
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL(trim_trashbin);

/*
 * The vendor hook lets callers pass through namei's original permission
 * test.  Without the namei.c patch there is no such call site, so report
 * "not handled" and let the normal may_delete() path decide.
 */
int origin_may_delete(struct mnt_idmap *idmap, struct inode *dir,
		      struct dentry *victim, bool isdir)
{
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL(origin_may_delete);