// <sys/statvfs.h> for Windows: statvfs(3) over GetDiskFreeSpaceEx.
#ifndef HOLYWISP_COMPAT_SYS_STATVFS_H
#define HOLYWISP_COMPAT_SYS_STATVFS_H

#include <sys/types.h>

typedef unsigned long long fsblkcnt_t;
typedef unsigned long long fsfilcnt_t;

struct statvfs {
	unsigned long f_bsize;
	unsigned long f_frsize;
	fsblkcnt_t f_blocks;
	fsblkcnt_t f_bfree;
	fsblkcnt_t f_bavail;
	fsfilcnt_t f_files;
	fsfilcnt_t f_ffree;
	fsfilcnt_t f_favail;
	unsigned long f_fsid;
	unsigned long f_flag;
	unsigned long f_namemax;
};

int statvfs(const char *path, struct statvfs *buf);

#endif
