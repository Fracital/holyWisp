// <sys/mman.h> for Windows: mmap(2) for what the tree asks of it, which is a private copy of a
// file (read, then written if PROT_WRITE) or anonymous memory. The copy is not shared with the
// file: a MAP_SHARED write does not reach it. munmap frees either kind.
#ifndef HOLYWISP_COMPAT_SYS_MMAN_H
#define HOLYWISP_COMPAT_SYS_MMAN_H

#include <stddef.h>

#include <sys/types.h>

#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

#define MAP_SHARED    1
#define MAP_PRIVATE   2
#define MAP_ANONYMOUS 0x20
#define MAP_ANON      MAP_ANONYMOUS
#define MAP_FAILED    ((void *)-1)

#define MADV_NORMAL     0
#define MADV_RANDOM     1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED   3
#define MADV_DONTNEED   4

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t len);
int mprotect(void *addr, size_t len, int prot);
int madvise(void *addr, size_t len, int advice);

#endif
