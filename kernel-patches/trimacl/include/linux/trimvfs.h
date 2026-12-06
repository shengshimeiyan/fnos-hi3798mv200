#ifndef __LINUX_TRIM_FS_H_
#define __LINUX_TRIM_FS_H_ 1

/*
 *
 */
extern unsigned int g_external_disk_access;

/*
 * common
 */
bool is_str_num(const char *str);

int aclv2_mode_to_posix_mode(int mask);

int is_vol(struct inode *inode);

unsigned int d_is_vol_path(struct dentry *d);

int is_vol_d(struct dentry *dentry);

int is_user_dir_d(struct dentry *dentry, unsigned int uid, int vol_type);

int trim_is_in_group(gid_t gid, unsigned int gidlist_count, gid_t *gidlist);

/*
 * VFS
 */
#define AT_SET_SB_TRIM_RO BIT(18)
#define SB_TRIM_RO BIT(13)
#define ST_TRIM_RO BIT(13)

#define TRIM_ACCESS_FLAG_IGNORE_ADMINS (1 << 0)
#define TRIM_ACCESS_FLAG_CURRENT_USER (1 << 7)

#define TA_NOT_CURRENT(ta) (ta && !(ta->flags & TRIM_ACCESS_FLAG_CURRENT_USER))

struct trim_access_t {
	const char __user *filename;
	unsigned int flags;
	uid_t uid;
	unsigned int gid_count;
	gid_t *gids;
};

struct trim_realpath_t {
	const char __user *filename;
	char __user *resolved;
};

#define TRIM_GET_TRIMACL_XATTR_FLAG_FORCE_INHERIT (1 << 0)
#define TRIM_GET_TRIMACL_XATTR_FLAG_FD (1 << 30)

struct trim_get_trimacl_xattr_t {
	const char __user *filename;
	void __user *buffer;
	size_t buffer_size;
	int fd;
	unsigned flags;
};

int posixacl_access_permission(struct mnt_idmap *idmap, struct inode *inode, const struct posix_acl *acl, int want,
			       struct trim_access_t *ta);

// int posixacl_permission_check(struct mnt_idmap *idmap, struct inode *inode, int mask, int vol_type);
int posixacl_access_permission_check_vol(struct mnt_idmap *idmap, struct inode *inode, int mask, int vol_type,
					 struct trim_access_t *ta);

int posixacl_access_permission_check(struct mnt_idmap *idmap, struct inode *inode, int mask, struct trim_access_t *ta);

int vol_is_admin_or_homeowner(struct mnt_idmap *idmap, struct dentry *dentry);

unsigned int is_mount_on_vol(struct inode *inode, char *vol_id);

unsigned int is_mount_on_vol_d(struct dentry *d /*挂载点的dentry*/, char *vol_id);

unsigned int trim_mounts_query_by_sb(struct super_block *sb, char *vol_id);

unsigned int posixacl_get_permission(struct mnt_idmap *idmap, struct inode *inode, struct trim_access_t *ta);

int origin_may_delete(struct mnt_idmap *idmap, struct inode *dir, struct dentry *victim, bool isdir);

int trim_access(struct mnt_idmap *idmap, struct dentry *dentry, int mode, struct trim_access_t *ta);

int trim_access_delete(struct mnt_idmap *idmap, struct dentry *dentry, struct trim_access_t *ta);

int get_permission(struct mnt_idmap *idmap, struct dentry *dentry, struct trim_access_t *ta);

int is_trimacl(struct dentry *dentry);

/*
 * trashbin
 */
int trim_do_trashbin(struct vfsmount *mnt, struct inode *dir, struct dentry *dentry, int is_dir, int trim_trashbin_flag,
		     int *processed);

bool trim_is_on_trashbin_whitelist(void);

int get_team_trashbin_access(struct dentry *dentry);

int is_team_trashbin_dir_and_check_acl_d(struct dentry *dentry, int mask, struct mnt_idmap *idmap,
					 struct trim_access_t *ta, int *access);

int is_team_trashbin_dir_and_get_permission_d(struct dentry *dentry, struct mnt_idmap *idmap, struct trim_access_t *ta,
					      unsigned int *perm);

/*
 * Trim Syscall
 */
long trim_syscall_set_ro_stat(int dfd, const char __user *filename, int flags);

long trim_syscall_is_mountpoint(int dfd, const char __user *filename, int flags);

long trim_syscall_is_trimacl(int dfd, const char __user *filename, int flags);

long trim_syscall_realpath(int dfd, const char __user *filename, int flags);

long trim_syscall_faccessat(int dfd, const char __user *filename, int mode, int flags);

long trim_syscall_set_external_disk_access(int mode);

long trim_syscall_get_external_disk_access(void);

long trim_syscall_get_perm(int dfd, const char __user *filename, int flags);

long trim_syscall_may_delete(int dfd, const char __user *filename, int flags);

long trim_syscall_get_trimacl_xattr(int dfd, const char __user *filename, int flags);

long trim_syscall_get_posix_mode(int dfd, const char __user *filename, int flags);

#endif
