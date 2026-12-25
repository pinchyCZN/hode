/*
 * Heart of Darkness engine rewrite
 * Copyright (C) 2009-2011 Gregory Montoir (cyx@users.sourceforge.net)
 */

#ifndef INTERN_H__
#define INTERN_H__

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>

#if defined(_WIN32) || defined(PSP)
#define le16toh(x) x
#define le32toh(x) x
#define htole16(x) x
#define htole32(x) x
static const bool kByteSwapData = false; // no byteswap needed on little endian
#elif defined(WII) // big endian
#include <sys/types.h>
#define le16toh(x) __bswap16(x)
#define le32toh(x) __bswap32(x)
#define htole16(x) __bswap16(x)
#define htole32(x) __bswap32(x)
static const bool kByteSwapData = true;
#else
#include <endian.h>
static const bool kByteSwapData = (__BYTE_ORDER == __BIG_ENDIAN);
#endif

#define ARRAYSIZE(a) (sizeof(a)/sizeof(a[0]))

// Every engine allocation comes from the memory box, the Saturn's RAM
// (arena.h, docs/arena.txt). The C library's headers are included
// above, so their declarations are not rewritten. A platform file whose
// memory is not the game's - the PC's window and scaler buffers -
// defines ARENA_NO_HOOKS first; hode_mon's own hooks, which count each
// allocation, sit above the box and lead into it.
#include "arena.h"
#if !defined(ARENA_NO_HOOKS) && !defined(MON_HOOKS_H__)
#define malloc(n)	arena_alloc(n)
#define calloc(n, s)	arena_calloc((n), (s))
#define realloc(p, n)	arena_realloc((p), (n))
#define strdup(s)	arena_strdup(s)
#define free(p)		arena_free(p)
#endif

// The engine's long-lived objects (Game, Resource, Video, PafPlayer,
// Level, Menu) start zeroed, as the original game's static data did.
// Upstream leaves members unset that play reads - the plasma cannon's
// point table, Game::_plasmaCannonPosY - so the game depended on what
// the heap happened to hold, and a Debug build played differently
// from a Release one. On the Saturn GCC removes this memset, a store
// before the constructor (changes.txt 2): a constructor sets every
// member it needs zero there.
#ifdef HODE_MON
// hode_mon --new-fill=HEX: the byte the objects start filled with, 0
// unless given, so that a member read before it is set shows itself
extern uint8_t g_monNewFill;
#endif
struct ZeroedNew {
	// from the memory box, like every other engine allocation
	static void *operator new(size_t size) {
		void *p = malloc(size);
		if (!p) {
			abort();	// the box failing is fatal before this returns
		}
#ifdef HODE_MON
		memset(p, g_monNewFill, size);
#else
		memset(p, 0, size);
#endif
		return p;
	}
	static void operator delete(void *p) {
		free(p);
	}
};
#define PACKED __attribute__((packed))

inline uint16_t READ_LE_UINT16(const void *ptr) {
	if (1 && (((uintptr_t)ptr) & 1) != 0) {
		uint16_t value;
		memcpy(&value, ptr, sizeof(uint16_t));
		return le16toh(value);
	} else {
		return le16toh(*(const uint16_t *)ptr);
	}
}

inline uint32_t READ_LE_UINT32(const void *ptr) {
	if (1 && (((uintptr_t)ptr) & 3) != 0) {
		uint32_t value;
		memcpy(&value, ptr, sizeof(uint32_t));
		return le32toh(value);
	} else {
		return le32toh(*(const uint32_t *)ptr);
	}
}

inline void WRITE_LE_UINT16(void *ptr, uint16_t v) {
	if (1 && (((uintptr_t)ptr) & 1) != 0) {
		const uint16_t value = htole16(v);
		memcpy(ptr, &value, sizeof(uint16_t));
	} else {
		*((uint16_t *)ptr) = htole16(v);
	}
}

inline void WRITE_LE_UINT32(void *ptr, uint32_t v) {
	if (1 && (((uintptr_t)ptr) & 3) != 0) {
		const uint32_t value = htole32(v);
		memcpy(ptr, &value, sizeof(uint32_t));
	} else {
		*((uint32_t *)ptr) = htole32(v);
	}
}

#undef MIN
template<typename T>
inline T MIN(T v1, T v2) {
	return (v1 < v2) ? v1 : v2;
}

#undef MAX
template<typename T>
inline T MAX(T v1, T v2) {
	return (v1 > v2) ? v1 : v2;
}

template<typename T>
inline T ABS(T t) {
	return (t < 0) ? -t : t;
}

template<typename T>
inline T CLIP(T t, T tmin, T tmax) {
	return (t < tmin ? tmin : (t > tmax ? tmax : t));
}

template<typename T>
inline void SWAP(T &a, T &b) {
	T tmp = a; a = b; b = tmp;
}

inline uint32_t merge_bits(uint32_t dst, uint32_t src, uint32_t mask) {
//	return (dst & ~mask) | (src & mask);
	return ((src ^ dst) & mask) ^ dst;
}

inline bool compare_bits(uint32_t a, uint32_t b, uint32_t mask) {
//	return (a & mask) == (b & mask);
	return ((a ^ b) & mask) == 0;
}

inline bool rect_contains(int left, int top, int right, int bottom, int x, int y) {
	return x >= left && x <= right && y >= top && y <= bottom;
}

inline bool rect_intersects(int left1, int top1, int right1, int bottom1, int left2, int top2, int right2, int bottom2) {
	return right2 >= left1 && left2 <= right1 && bottom2 >= top1 && top2 <= bottom1;
}

#endif // INTERN_H__
