/*
 * The memory box: the Saturn's RAM, as pools every engine allocation
 * comes from (docs/arena.txt).
 *
 * intern.h maps malloc, calloc, realloc, strdup and free onto the
 * functions here for every engine file, and ZeroedNew objects come from
 * them too, so the engine cannot use memory a Saturn does not have.
 * Each pool is a first-fit allocator over one fixed region; a request
 * that fits none is fatal, as it would be on the console, unless
 * arena_init() or arena_setFail() asked for it to be counted and served
 * from the host instead (hode_mon --arena, hode_pc's hode.ini [memory]
 * when_full=continue).
 *
 * An allocation made while an ArenaOutside is alive comes from the host
 * and is counted apart; nothing uses one now.
 */

#ifndef ARENA_H__
#define ARENA_H__

#include <stddef.h>
#include <stdint.h>

enum {
	kArenaHigh,	// high work RAM: fast, shared with the code and stack
	kArenaLow,	// low work RAM: slower
	kArenaCart,	// the 4 MB RAM cartridge
	kArenaPools
};

enum ArenaFail {
	kArenaFailFatal,	// error(): the Saturn's behaviour
	kArenaFailHost,		// serve from the host and count it: measuring
	kArenaFailContinue	// as kArenaFailHost, with a warning each time:
				// hode_pc's hode.ini [memory] when_full=continue
};

struct ArenaPoolStats {
	const char *name;
	uint32_t size;		// bytes the pool holds
	uint32_t used;		// in live blocks, headers included
	uint32_t peak;		// most used at once
	uint32_t liveBlocks;
	uint32_t largestFree;	// now
	uint32_t freeBlocks;	// now
};

struct ArenaStats {
	bool enabled;
	ArenaPoolStats pool[kArenaPools];
	uint32_t boxUsed, boxPeak;	// all pools together
	uint32_t outsideLive, outsidePeak;	// ArenaOutside allocations
	uint32_t overflows;		// requests no pool could serve
	uint32_t overflowLive, overflowPeak;
	uint32_t firstOverflowSize;	// the first such request
	uint32_t firstOverflowFree;	// free bytes in the box at that moment
};

// Before this, and when never called, allocations come from the host.
void arena_init(ArenaFail fail, uint32_t baseShift);

// What a request the box cannot serve does from now on.
void arena_setFail(ArenaFail fail);

void *arena_alloc(size_t size);
void *arena_calloc(size_t count, size_t size);
void *arena_realloc(void *ptr, size_t size);
char *arena_strdup(const char *s);
void arena_free(void *ptr);

void arena_stats(ArenaStats *out);
void arena_resetPeaks();
// One line per pool and one for the box, for a fatal error or a report.
int arena_describe(char *buf, int size);

// The platform's memory for pool num: size bytes, at the same address
// every run when it can be (shifted by baseShift, so a run can be tried
// at another), or 0 if none.
void *arena_platformReserve(int num, uint32_t size, uint32_t baseShift);

// Allocations made while one is alive are outside the box.
struct ArenaOutside {
	ArenaOutside();
	~ArenaOutside();
};

#endif // ARENA_H__
