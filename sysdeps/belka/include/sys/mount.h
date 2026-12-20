#ifndef _SYS_MOUNT_H
#define _SYS_MOUNT_H

/*
 * mount(2) and umount(2) as System V has them (Belka's <sys/mount.h>):
 * mflag must have MS_DATA, and fstype names the type ("ext2fs",
 * "tmpfs", "lofs"); dataptr and datalen are passed on. xfs reads none
 * (datalen 0) or a struct xfs_mount_data (datalen its size); lofs none or
 * a struct lofs_mount_data, naming the directory by a descriptor.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define MS_RDONLY 0x01
#define MS_FSS 0x02
#define MS_DATA 0x04
#define MS_NOSUID 0x10
#define MS_REMOUNT 0x20

/*
 * xfs's options: XFS_MOUNT_RECOVER replays a dirty journal first, and
 * XFS_MOUNT_WRITER mounts read-write with the unfinished V4 writer.
 */
#define XFS_MOUNT_VERSION 1
#define XFS_MOUNT_RECOVER 0x01
#define XFS_MOUNT_WRITER 0x02

struct xfs_mount_data {
	unsigned int xmd_version;
	unsigned int xmd_flags;
};

/*
 * lofs's option: the directory to show is the one open on lmd_fd; spec
 * only names it in the mount table.
 */
#define LOFS_MOUNT_VERSION 1

struct lofs_mount_data {
	unsigned int lmd_version;
	int lmd_fd;
};

#ifndef __MLIBC_ABI_ONLY

int mount(const char *__spec, const char *__dir, int __mflag, ...);
int umount(const char *__file);

#endif /* !__MLIBC_ABI_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* _SYS_MOUNT_H */
