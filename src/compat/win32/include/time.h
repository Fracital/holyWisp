// <time.h> for Windows: timegm(3).
#ifndef HOLYWISP_COMPAT_TIME_H
#define HOLYWISP_COMPAT_TIME_H

// This file stands in front of the toolchain's header of the same name and passes on to it.
#pragma GCC system_header
#include_next <time.h>

time_t timegm(struct tm *tm);

#endif
