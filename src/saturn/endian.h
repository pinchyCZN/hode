/*
 * <endian.h> for the Saturn build.
 *
 * intern.h includes <endian.h> on every platform it does not name, and
 * expects the glibc set: __BYTE_ORDER, __BIG_ENDIAN and the le*toh /
 * htole* conversions. newlib ships none of them. The SH-2 is
 * big-endian and the game data little-endian, so every conversion is a
 * byte swap, which GCC emits as SH-2 swap.b / swap.w.
 */

#ifndef SATURN_ENDIAN_H__
#define SATURN_ENDIAN_H__

#include <stdint.h>

#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN	1234
#endif
#ifndef __BIG_ENDIAN
#define __BIG_ENDIAN	4321
#endif
#ifndef __BYTE_ORDER
#define __BYTE_ORDER	__BIG_ENDIAN
#endif

#define le16toh(x)	__builtin_bswap16(x)
#define le32toh(x)	__builtin_bswap32(x)
#define htole16(x)	__builtin_bswap16(x)
#define htole32(x)	__builtin_bswap32(x)

#endif /* SATURN_ENDIAN_H__ */
