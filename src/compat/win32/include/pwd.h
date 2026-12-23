// <pwd.h> for Windows: the type, and lookups that find no one (the home directory is %USERPROFILE%).
#ifndef HOLYWISP_COMPAT_PWD_H
#define HOLYWISP_COMPAT_PWD_H

#include <unistd.h>

#include <sys/types.h>

struct passwd {
	char *pw_name;
	char *pw_passwd;
	uid_t pw_uid;
	gid_t pw_gid;
	char *pw_gecos;
	char *pw_dir;
	char *pw_shell;
};

struct passwd *getpwuid(uid_t uid);
struct passwd *getpwnam(const char *name);

#endif
