// <sys/wait.h> for Windows: the status macros. Nothing here forks (see unistd.h): waitpid is only
// ever handed a process id this port did not make, so it reports no such child.
#ifndef HOLYWISP_COMPAT_SYS_WAIT_H
#define HOLYWISP_COMPAT_SYS_WAIT_H

#include <sys/types.h>

#define WNOHANG        1
#define WUNTRACED      2
#define WIFEXITED(s)   (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WTERMSIG(s)    ((s) & 0x7f)
#define WIFSTOPPED(s)  (((s) & 0xff) == 0x7f)
#define WSTOPSIG(s)    (((s) >> 8) & 0xff)

pid_t waitpid(pid_t pid, int *status, int options);
pid_t wait(int *status);

#endif
