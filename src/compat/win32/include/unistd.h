/*
 * <unistd.h> for Windows: read, write and close that take both kinds of descriptor, the C
 * runtime's and the sockets of posix.c. See src/compat/win32/hw_w32.h.
 */
#ifndef HOLYWISP_COMPAT_UNISTD_H
#define HOLYWISP_COMPAT_UNISTD_H

// This file stands in front of the toolchain's header of the same name and passes on to it.
#pragma GCC system_header
#include <stddef.h>
#include_next <unistd.h>

#include <sys/types.h>

ssize_t hw_w32_read(int fd, void *buf, size_t n);
ssize_t hw_w32_write(int fd, const void *buf, size_t n);
int hw_w32_close(int fd);

// Not a pipe: a connected pair of loopback sockets, because that is what a loop here can watch.
// Both ends are blocking; fds[0] is the one to read.
int pipe(int fds[2]);

// There are no processes to fork and no way to replace one: these fail with ENOSYS, and a caller
// that spawns a child (a package script, git, a service manager) reports that it could not.
pid_t fork(void);
int execv(const char *path, char *const argv[]);
int execvp(const char *file, char *const argv[]);
int execve(const char *path, char *const argv[], char *const envp[]);
pid_t setsid(void);
int setpgid(pid_t pid, pid_t pgid);
typedef int uid_t;
typedef int gid_t;
uid_t geteuid(void);
uid_t getuid(void);
gid_t getegid(void);
#define _SC_CLK_TCK 2
int fsync(int fd);
ssize_t pread(int fd, void *buf, size_t n, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t n, off_t offset);
ssize_t readlink(const char *path, char *buf, size_t n);
int symlink(const char *target, const char *linkpath);
int fchmod(int fd, int mode);
int chown(const char *path, uid_t uid, gid_t gid);
int fchown(int fd, uid_t uid, gid_t gid);
int link(const char *from, const char *to);

#define _SC_NPROCESSORS_ONLN 84
// _SC_NPROCESSORS_ONLN only.
long sysconf(int name);

// Object-like on purpose: a function-like macro would also rewrite a struct member called close
// when it is called through a pointer (conn->close(conn)).
#ifndef HW_W32_NO_MACROS
#define read  hw_w32_read
#define write hw_w32_write
#define close hw_w32_close
#endif

#endif
