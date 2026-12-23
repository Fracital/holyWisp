// <sys/ioctl.h> for Windows: TIOCGWINSZ, answered by the console (stubs.c); anything else fails.
#ifndef HOLYWISP_COMPAT_SYS_IOCTL_H
#define HOLYWISP_COMPAT_SYS_IOCTL_H

#define TIOCGWINSZ 0x5413

struct winsize {
	unsigned short ws_row;
	unsigned short ws_col;
	unsigned short ws_xpixel;
	unsigned short ws_ypixel;
};

int ioctl(int fd, unsigned long request, ...);

#endif
