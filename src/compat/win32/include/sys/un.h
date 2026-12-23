// <sys/un.h> for Windows: the address type only. Winsock has AF_UNIX, but no code here opens one.
#ifndef HOLYWISP_COMPAT_SYS_UN_H
#define HOLYWISP_COMPAT_SYS_UN_H

#include <sys/socket.h>

struct sockaddr_un {
	unsigned short sun_family;
	char sun_path[108];
};

#endif
