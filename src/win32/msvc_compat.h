/*
 * MSVC compatibility layer for the PC build.
 *
 * Force-included into every translation unit by hode_pc.vcxproj (/FI),
 * so the upstream sources compile unmodified. The headers next to this
 * one stand in for POSIX headers MSVC does not ship.
 */

#ifndef MSVC_COMPAT_H__
#define MSVC_COMPAT_H__

#ifdef _MSC_VER

#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>

/*
 * intern.h spells PACKED as __attribute__((packed)). Every struct it is
 * applied to is already naturally aligned, so dropping the attribute
 * changes no layout; packcheck.cpp asserts each size.
 */
#define __attribute__(x)

#define strcasecmp	_stricmp
#define strncasecmp	_strnicmp

#ifndef S_ISDIR
#define S_ISDIR(m)	(((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(m)	(((m) & _S_IFMT) == _S_IFREG)
#endif

#endif /* _MSC_VER */

#endif /* MSVC_COMPAT_H__ */
