/*
 * The POSIX calls of the edge server that have a Windows answer (a real one where there is one,
 * an error where a process, a signal or a symbolic link would be needed), under their POSIX
 * names. The relay itself uses none of them; the npm, package-manager and MCP commands do.
 * See hw_w32.h.
 */
#ifndef HW_W32_NO_MACROS
#define HW_W32_NO_MACROS
#endif

#include <direct.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <pwd.h>
#include <regex.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <windows.h>

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

// ---------------------------------------------------------------- processes

pid_t fork(void) {
	errno = ENOSYS;
	return -1;
}

int execv(const char *path, char *const argv[]) {
	(void)path;
	(void)argv;
	errno = ENOSYS;
	return -1;
}

int execvp(const char *file, char *const argv[]) {
	(void)file;
	(void)argv;
	errno = ENOSYS;
	return -1;
}

int execve(const char *path, char *const argv[], char *const envp[]) {
	(void)path;
	(void)argv;
	(void)envp;
	errno = ENOSYS;
	return -1;
}

pid_t setsid(void) {
	errno = ENOSYS;
	return -1;
}

int setpgid(pid_t pid, pid_t pgid) {
	(void)pid;
	(void)pgid;
	errno = ENOSYS;
	return -1;
}

pid_t waitpid(pid_t pid, int *status, int options) {
	(void)pid;
	(void)status;
	(void)options;
	errno = ECHILD;
	return -1;
}

pid_t wait(int *status) {
	return waitpid(-1, status, 0);
}

int kill(pid_t pid, int signo) {
	if (signo == 0) {
		HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
		if (!h) {
			errno = ESRCH;
			return -1;
		}
		CloseHandle(h);
		return 0;
	}
	errno = EPERM;
	return -1;
}

int sigfillset(sigset_t *set) {
	*set = ~0UL;
	return 0;
}

int sigaddset(sigset_t *set, int signo) {
	*set |= 1UL << (signo & 31);
	return 0;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *old) {
	(void)how;
	(void)set;
	if (old) *old = 0;
	return 0;
}

uid_t geteuid(void) {
	return 1000;
}

uid_t getuid(void) {
	return 1000;
}

gid_t getegid(void) {
	return 1000;
}

struct passwd *getpwuid(uid_t uid) {
	(void)uid;
	return NULL;
}

struct passwd *getpwnam(const char *name) {
	(void)name;
	return NULL;
}

// ---------------------------------------------------------------- files

int fsync(int fd) {
	return _commit(fd);
}

ssize_t pread(int fd, void *buf, size_t n, off_t offset) {
	HANDLE h = (HANDLE)_get_osfhandle(fd);
	if (h == INVALID_HANDLE_VALUE) {
		errno = EBADF;
		return -1;
	}
	if (n > 0x7fffffffu) n = 0x7fffffffu;
	OVERLAPPED ov;
	memset(&ov, 0, sizeof ov);
	ov.Offset = (DWORD)((unsigned long long)offset & 0xffffffffu);
	ov.OffsetHigh = (DWORD)((unsigned long long)offset >> 32);
	DWORD got = 0;
	if (!ReadFile(h, buf, (DWORD)n, &got, &ov)) {
		if (GetLastError() == ERROR_HANDLE_EOF) return 0;
		errno = EIO;
		return -1;
	}
	return (ssize_t)got;
}

ssize_t pwrite(int fd, const void *buf, size_t n, off_t offset) {
	HANDLE h = (HANDLE)_get_osfhandle(fd);
	if (h == INVALID_HANDLE_VALUE) {
		errno = EBADF;
		return -1;
	}
	if (n > 0x7fffffffu) n = 0x7fffffffu;
	OVERLAPPED ov;
	memset(&ov, 0, sizeof ov);
	ov.Offset = (DWORD)((unsigned long long)offset & 0xffffffffu);
	ov.OffsetHigh = (DWORD)((unsigned long long)offset >> 32);
	DWORD put = 0;
	if (!WriteFile(h, buf, (DWORD)n, &put, &ov)) {
		errno = EIO;
		return -1;
	}
	return (ssize_t)put;
}

int lstat(const char *path, struct stat *st) {
	return stat(path, st);
}

ssize_t readlink(const char *path, char *buf, size_t n) {
	(void)path;
	(void)buf;
	(void)n;
	errno = EINVAL; // nothing here is a link
	return -1;
}

int symlink(const char *target, const char *linkpath) {
	(void)target;
	(void)linkpath;
	errno = ENOSYS;
	return -1;
}

int link(const char *from, const char *to) {
	return CreateHardLinkA(to, from, NULL) ? 0 : (errno = EPERM, -1);
}

int fchmod(int fd, int mode) {
	(void)fd;
	(void)mode;
	return 0; // a file here has no mode bits beyond read-only
}

int chown(const char *path, uid_t uid, gid_t gid) {
	(void)path;
	(void)uid;
	(void)gid;
	return 0;
}

int fchown(int fd, uid_t uid, gid_t gid) {
	(void)fd;
	(void)uid;
	(void)gid;
	return 0;
}

static int at_cwd(int dirfd, const char *path);

int openat(int dirfd, const char *path, int flags, ...) {
	int mode = 0;
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, int);
		va_end(ap);
	}
	if (!at_cwd(dirfd, path)) return -1;
	return _open(path, flags | _O_BINARY, mode);
}

static int at_cwd(int dirfd, const char *path) {
	if (dirfd == AT_FDCWD || path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':')) return 1;
	errno = ENOSYS;
	return 0;
}

int mkdirat(int dirfd, const char *path, int mode) {
	(void)mode;
	return at_cwd(dirfd, path) ? _mkdir(path) : -1;
}

int linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath, int flags) {
	(void)flags;
	return at_cwd(olddirfd, oldpath) && at_cwd(newdirfd, newpath) ? link(oldpath, newpath) : -1;
}

int symlinkat(const char *target, int newdirfd, const char *linkpath) {
	(void)target;
	(void)newdirfd;
	(void)linkpath;
	errno = ENOSYS;
	return -1;
}

char *realpath(const char *path, char *resolved) {
	char *out = resolved ? resolved : malloc(MAX_PATH * 4);
	if (!out) return NULL;
	if (!_fullpath(out, path, MAX_PATH * 4) || _access(out, 0) != 0) {
		if (!resolved) free(out);
		errno = ENOENT;
		return NULL;
	}
	return out;
}

char *mkdtemp(char *tmpl) {
	size_t n = strlen(tmpl);
	if (n < 6 || strcmp(tmpl + n - 6, "XXXXXX") != 0) {
		errno = EINVAL;
		return NULL;
	}
	if (_mktemp_s(tmpl, n + 1) != 0) {
		errno = EEXIST;
		return NULL;
	}
	if (_mkdir(tmpl) != 0) return NULL;
	return tmpl;
}

char **hw_w32_environ;

__attribute__((constructor)) static void environ_init(void) {
	hw_w32_environ = _environ;
}

int setenv(const char *name, const char *value, int overwrite) {
	if (!overwrite && getenv(name)) return 0;
	int rc = _putenv_s(name, value);
	hw_w32_environ = _environ;
	return rc == 0 ? 0 : (errno = EINVAL, -1);
}

int unsetenv(const char *name) {
	int rc = _putenv_s(name, "");
	hw_w32_environ = _environ;
	return rc == 0 ? 0 : (errno = EINVAL, -1);
}

time_t timegm(struct tm *tm) {
	return (time_t)_mkgmtime(tm);
}

int statvfs(const char *path, struct statvfs *buf) {
	ULARGE_INTEGER avail, total, freeb;
	if (!GetDiskFreeSpaceExA(path, &avail, &total, &freeb)) {
		errno = ENOENT;
		return -1;
	}
	memset(buf, 0, sizeof *buf);
	buf->f_bsize = buf->f_frsize = 4096;
	buf->f_blocks = total.QuadPart / 4096;
	buf->f_bfree = freeb.QuadPart / 4096;
	buf->f_bavail = avail.QuadPart / 4096;
	buf->f_namemax = 255;
	return 0;
}

int ioctl(int fd, unsigned long request, ...) {
	if (request == TIOCGWINSZ) {
		va_list ap;
		va_start(ap, request);
		struct winsize *ws = va_arg(ap, struct winsize *);
		va_end(ap);
		CONSOLE_SCREEN_BUFFER_INFO info;
		HANDLE h = (HANDLE)_get_osfhandle(fd);
		if (h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &info)) {
			ws->ws_col = (unsigned short)(info.srWindow.Right - info.srWindow.Left + 1);
			ws->ws_row = (unsigned short)(info.srWindow.Bottom - info.srWindow.Top + 1);
			ws->ws_xpixel = ws->ws_ypixel = 0;
			return 0;
		}
	}
	errno = ENOTTY;
	return -1;
}

ssize_t getline(char **line, size_t *cap, FILE *in) {
	size_t n = 0;
	int c;
	if (!line || !cap) {
		errno = EINVAL;
		return -1;
	}
	if (!*line || *cap == 0) {
		*cap = 128;
		*line = malloc(*cap);
		if (!*line) return -1;
	}
	while ((c = fgetc(in)) != EOF) {
		if (n + 2 > *cap) {
			char *bigger = realloc(*line, *cap * 2);
			if (!bigger) return -1;
			*line = bigger;
			*cap *= 2;
		}
		(*line)[n++] = (char)c;
		if (c == '\n') break;
	}
	if (n == 0) return -1;
	(*line)[n] = 0;
	return (ssize_t)n;
}

// ---------------------------------------------------------------- memory

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset) {
	(void)addr;
	(void)prot;
	if (len == 0) {
		errno = EINVAL;
		return MAP_FAILED;
	}
	void *p = VirtualAlloc(NULL, len, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!p) {
		errno = ENOMEM;
		return MAP_FAILED;
	}
	if (!(flags & MAP_ANONYMOUS)) {
		char *dst = p;
		size_t left = len;
		while (left > 0) {
			ssize_t r = pread(fd, dst, left, offset);
			if (r < 0) {
				VirtualFree(p, 0, MEM_RELEASE);
				return MAP_FAILED;
			}
			if (r == 0) break; // past the end of the file reads as zero, as a map's last page does
			dst += r;
			left -= (size_t)r;
			offset += r;
		}
	}
	if (!(prot & PROT_WRITE)) {
		DWORD old;
		VirtualProtect(p, len, (prot & PROT_EXEC) ? PAGE_EXECUTE_READ : PAGE_READONLY, &old);
	}
	return p;
}

int munmap(void *addr, size_t len) {
	(void)len;
	if (!VirtualFree(addr, 0, MEM_RELEASE)) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}

int mprotect(void *addr, size_t len, int prot) {
	DWORD np = PAGE_NOACCESS, old;
	if (prot & PROT_EXEC)
		np = (prot & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
	else if (prot & PROT_WRITE)
		np = PAGE_READWRITE;
	else if (prot & PROT_READ)
		np = PAGE_READONLY;
	if (!VirtualProtect(addr, len, np, &old)) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}

int madvise(void *addr, size_t len, int advice) {
	(void)addr;
	(void)len;
	(void)advice;
	return 0;
}

// ---------------------------------------------------------------- dlopen

static char dl_error[160];

void *dlopen(const char *path, int flags) {
	(void)flags;
	HMODULE m = path ? LoadLibraryA(path) : GetModuleHandleA(NULL);
	if (!m) snprintf(dl_error, sizeof dl_error, "LoadLibrary failed (%lu)", (unsigned long)GetLastError());
	return (void *)m;
}

void *dlsym(void *handle, const char *name) {
	HMODULE m = handle ? (HMODULE)handle : GetModuleHandleA(NULL);
	FARPROC f = GetProcAddress(m, name);
	if (!f) snprintf(dl_error, sizeof dl_error, "symbol not found: %.100s", name);
	void *p;
	memcpy(&p, &f, sizeof p);
	return p;
}

int dlclose(void *handle) {
	return handle && FreeLibrary((HMODULE)handle) ? 0 : -1;
}

char *dlerror(void) {
	if (!dl_error[0]) return NULL;
	static char out[sizeof dl_error];
	memcpy(out, dl_error, sizeof out);
	dl_error[0] = 0;
	return out;
}

// ---------------------------------------------------------------- regex

int regcomp(regex_t *re, const char *pattern, int flags) {
	(void)pattern;
	(void)flags;
	re->re_nsub = 0;
	re->re_impl = NULL;
	return REG_ESPACE;
}

int regexec(const regex_t *re, const char *s, size_t nmatch, regmatch_t *m, int flags) {
	(void)re;
	(void)s;
	(void)nmatch;
	(void)m;
	(void)flags;
	return REG_NOMATCH;
}

size_t regerror(int code, const regex_t *re, char *buf, size_t size) {
	(void)re;
	const char *msg = code == REG_NOMATCH ? "no match" : "regular expressions are not supported on Windows";
	size_t n = strlen(msg) + 1;
	if (size > 0) {
		size_t c = n < size ? n : size - 1;
		memcpy(buf, msg, c);
		buf[c] = 0;
	}
	return n;
}

void regfree(regex_t *re) {
	(void)re;
}
