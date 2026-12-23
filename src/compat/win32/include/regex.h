// <regex.h> for Windows: the interface, with no engine behind it. regcomp fails (REG_ESPACE), so
// a pattern that needs a regular expression is refused at the point it is compiled.
#ifndef HOLYWISP_COMPAT_REGEX_H
#define HOLYWISP_COMPAT_REGEX_H

#include <stddef.h>

#define REG_EXTENDED 1
#define REG_ICASE    2
#define REG_NOSUB    4
#define REG_NEWLINE  8
#define REG_NOTBOL   1
#define REG_NOMATCH  1
#define REG_ESPACE   12

typedef long regoff_t;
typedef struct {
	size_t re_nsub;
	void *re_impl;
} regex_t;
typedef struct {
	regoff_t rm_so;
	regoff_t rm_eo;
} regmatch_t;

int regcomp(regex_t *re, const char *pattern, int flags);
int regexec(const regex_t *re, const char *s, size_t nmatch, regmatch_t *m, int flags);
size_t regerror(int code, const regex_t *re, char *buf, size_t size);
void regfree(regex_t *re);

#endif
