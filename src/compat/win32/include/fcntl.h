// <fcntl.h> for Windows: fcntl(2) for the sockets of posix.c. See src/compat/win32/hw_w32.h.
#ifndef HOLYWISP_COMPAT_FCNTL_H
#define HOLYWISP_COMPAT_FCNTL_H

// This file stands in front of the toolchain's header of the same name and passes on to it.
#pragma GCC system_header
#include_next <fcntl.h>

#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4

#define FD_CLOEXEC 1
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
// openat with a descriptor of a directory: the C runtime cannot open one, so the one descriptor it
// can be given, AT_FDCWD, is all it answers; any other is ENOSYS.
#define AT_FDCWD (-100)
int openat(int dirfd, const char *path, int flags, ...);
int mkdirat(int dirfd, const char *path, int mode);
int linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath, int flags);
int symlinkat(const char *target, int newdirfd, const char *linkpath);
// Only ever a status flag of a socket; it shares no call with the runtime's O_ flags.
#define O_NONBLOCK 0x40000000

// The four commands above, on sockets. Close-on-exec is the handle not being inheritable, which
// is how every socket here starts out.
int fcntl(int fd, int cmd, ...);

#endif
