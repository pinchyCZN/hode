/*
 * Stand-in for POSIX <sys/param.h>: the engine only wants MAXPATHLEN.
 */

#ifndef WIN32_SYS_PARAM_H__
#define WIN32_SYS_PARAM_H__

#include <stdlib.h>

#ifndef MAXPATHLEN
#define MAXPATHLEN	_MAX_PATH
#endif

#endif /* WIN32_SYS_PARAM_H__ */
