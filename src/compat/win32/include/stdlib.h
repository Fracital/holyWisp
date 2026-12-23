// <stdlib.h> for Windows: the POSIX calls that the C runtime spells otherwise or lacks.
#ifndef HOLYWISP_COMPAT_STDLIB_H
#define HOLYWISP_COMPAT_STDLIB_H

// This file stands in front of the toolchain's header of the same name and passes on to it.
#pragma GCC system_header
// rand_s, for hw_sys_random: declared only if asked for before the first include of this header,
// and unistd.h is force-included ahead of the file that would ask.
#ifndef _CRT_RAND_S
#define _CRT_RAND_S
#endif
#include_next <stdlib.h>

// The C runtime spells environ as a call, which no `extern char **environ;` survives.
#undef environ
extern char **hw_w32_environ;
#define environ hw_w32_environ

char *realpath(const char *path, char *resolved);
char *mkdtemp(char *tmpl);
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);

#endif
