/*
 * The memory box (arena.h, docs/arena.txt).
 *
 * Each pool is one region of blocks laid end to end, every block led by
 * a 16-byte header, the last a used sentinel. Free blocks are listed in
 * address order and the first that fits is taken, split if what is left
 * can hold a block; a freed block merges with free neighbours. The same
 * requests in the same order give the same layout, at the same
 * addresses when the platform can place the pools, on every run.
 *
 * What the box does not hold - samples, while outside (ArenaOutside),
 * requests before arena_init(), and overflow when measuring - comes from
 * the host with the same header, so arena_free() can tell every block
 * apart.
 */

#define ARENA_NO_HOOKS
#include "arena.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"

// hode_mon's forced include maps these onto its counting layer, which
// sits above the box; here they must be the host's own.
#undef malloc
#undef calloc
#undef realloc
#undef free
#undef strdup

// The pools' sizes, KB (docs/arena.txt 2). High work RAM's 1 MB also
// holds the boot ROM's 16 KB, the program, the C library's heap and the
// stack: hode_sat links to leave 613 KB after them (saturn_engine.txt),
// so the high pool is 608 KB on both builds.
static const uint32_t kHighReserveKb = 416;
static const uint32_t kPoolKb[kArenaPools] = { 1024 - kHighReserveKb, 1024, 4096 };
static const char *const kPoolName[kArenaPools] = { "high", "low", "cart" };

// A request this large or larger tries the cartridge first; a smaller
// one tries high work RAM first (docs/arena.txt 3).
static const uint32_t kLargeRequest = 16 * 1024;

enum {
	kMagicPool     = 0x41524E31,	// in a pool
	kMagicHost     = 0x41524E32,	// from the host: before arena_init
	kMagicOutside  = 0x41524E33,	// from the host: ArenaOutside
	kMagicOverflow = 0x41524E34,	// from the host: no pool could serve it
	kUsed = 1
};

struct Blk {
	uint32_t size;		// whole block, header included; bit 0 kUsed
	uint32_t prevSize;	// the block before it in the pool, 0 if first
	uint32_t magic;
	uint32_t req;		// bytes asked for
};

struct FreeLinks {
	Blk *next, *prev;
};

static const uint32_t kHdr = sizeof(Blk);
static const uint32_t kMinBlock = kHdr + ((sizeof(FreeLinks) + 15) & ~15u);

struct Pool {
	uint8_t *base;
	uint32_t size;
	Blk *freeHead;
	uint32_t used, peak, liveBlocks;
};

static Pool _pools[kArenaPools];
static bool _enabled;
static ArenaFail _fail;
static int _outsideDepth;
static uint32_t _boxUsed, _boxPeak;
static uint32_t _outsideLive, _outsidePeak;
static uint32_t _overflows, _overflowLive, _overflowPeak;
static uint32_t _firstOverflowSize, _firstOverflowFree;
static int _busy;	// the box is not for two threads at once

static inline uint32_t blkSize(const Blk *b) {
	return b->size & ~kUsed;
}

static inline FreeLinks *links(Blk *b) {
	return (FreeLinks *)(b + 1);
}

static inline Blk *nextBlk(Blk *b) {
	return (Blk *)((uint8_t *)b + blkSize(b));
}

static bool inPool(const Pool *p, const void *ptr) {
	return p->base && (const uint8_t *)ptr >= p->base && (const uint8_t *)ptr < p->base + p->size;
}

// Free list, in address order -----------------------------------------

static void listRemove(Pool *p, Blk *b) {
	FreeLinks *l = links(b);
	if (l->prev) {
		links(l->prev)->next = l->next;
	} else {
		p->freeHead = l->next;
	}
	if (l->next) {
		links(l->next)->prev = l->prev;
	}
}

static void listInsert(Pool *p, Blk *b) {
	Blk *prev = 0;
	Blk *cur = p->freeHead;
	while (cur && cur < b) {
		prev = cur;
		cur = links(cur)->next;
	}
	links(b)->prev = prev;
	links(b)->next = cur;
	if (prev) {
		links(prev)->next = b;
	} else {
		p->freeHead = b;
	}
	if (cur) {
		links(cur)->prev = b;
	}
}

// One pool --------------------------------------------------------------

static void poolInit(Pool *p, uint8_t *base, uint32_t size) {
	memset(p, 0, sizeof(*p));
	p->base = base;
	p->size = size;
	Blk *first = (Blk *)base;
	first->size = size - kHdr;
	first->prevSize = 0;
	first->magic = kMagicPool;
	first->req = 0;
	Blk *end = (Blk *)(base + size - kHdr);	// sentinel, never freed
	end->size = kHdr | kUsed;
	end->prevSize = first->size;
	end->magic = kMagicPool;
	end->req = 0;
	links(first)->next = links(first)->prev = 0;
	p->freeHead = first;
}

static void *poolAlloc(Pool *p, uint32_t req) {
	uint32_t need = ((req + 15) & ~15u) + kHdr;
	if (need < kMinBlock) {
		need = kMinBlock;
	}
	for (Blk *b = p->freeHead; b; b = links(b)->next) {
		const uint32_t size = blkSize(b);
		if (size < need) {
			continue;
		}
		listRemove(p, b);
		if (size - need >= kMinBlock) {
			Blk *rest = (Blk *)((uint8_t *)b + need);
			rest->size = size - need;
			rest->prevSize = need;
			rest->magic = kMagicPool;
			rest->req = 0;
			nextBlk(rest)->prevSize = rest->size;
			listInsert(p, rest);
			b->size = need;
		}
		b->size |= kUsed;
		b->magic = kMagicPool;
		b->req = req;
		p->used += blkSize(b);
		++p->liveBlocks;
		if (p->used > p->peak) {
			p->peak = p->used;
		}
		_boxUsed += blkSize(b);
		if (_boxUsed > _boxPeak) {
			_boxPeak = _boxUsed;
		}
		return b + 1;
	}
	return 0;
}

static void poolFree(Pool *p, Blk *b) {
	if (b->magic != kMagicPool || !(b->size & kUsed)) {
		error("arena: bad free of %p in the %s pool", (void *)(b + 1), kPoolName[p - _pools]);
		return;
	}
	b->size &= ~kUsed;
	p->used -= b->size;
	_boxUsed -= b->size;
	--p->liveBlocks;
	Blk *next = nextBlk(b);
	if (!(next->size & kUsed)) {
		listRemove(p, next);
		b->size += next->size;
		nextBlk(b)->prevSize = b->size;
	}
	if (b->prevSize != 0) {
		Blk *prev = (Blk *)((uint8_t *)b - b->prevSize);
		if (!(prev->size & kUsed)) {
			prev->size += b->size;
			nextBlk(prev)->prevSize = prev->size;
			return;	// prev is listed already
		}
	}
	listInsert(p, b);
}

static uint32_t poolLargestFree(const Pool *p, uint32_t *count) {
	uint32_t largest = 0;
	*count = 0;
	for (Blk *b = p->freeHead; b; b = links(b)->next) {
		++*count;
		const uint32_t payload = blkSize(b) - kHdr;
		if (payload > largest) {
			largest = payload;
		}
	}
	return largest;
}

// From the host ---------------------------------------------------------

static void *hostAlloc(size_t req, uint32_t magic) {
	Blk *b = (Blk *)malloc(kHdr + req);
	if (!b) {
		return 0;
	}
	b->size = 0;
	b->prevSize = 0;
	b->magic = magic;
	b->req = (uint32_t)req;
	if (magic == kMagicOutside) {
		_outsideLive += b->req;
		if (_outsideLive > _outsidePeak) {
			_outsidePeak = _outsideLive;
		}
	} else if (magic == kMagicOverflow) {
		_overflowLive += b->req;
		if (_overflowLive > _overflowPeak) {
			_overflowPeak = _overflowLive;
		}
	}
	return b + 1;
}

static bool hostFree(Blk *b) {
	switch (b->magic) {
	case kMagicOutside:
		_outsideLive -= b->req;
		break;
	case kMagicOverflow:
		_overflowLive -= b->req;
		break;
	case kMagicHost:
		break;
	default:
		return false;
	}
	b->magic = 0;
	free(b);
	return true;
}

// The box ---------------------------------------------------------------

void arena_init(ArenaFail fail, uint32_t baseShift) {
	_fail = fail;
	for (int i = 0; i < kArenaPools; ++i) {
		const uint32_t size = kPoolKb[i] * 1024;
		uint8_t *base = (uint8_t *)arena_platformReserve(i, size, baseShift);
		if (!base) {
			error("arena: no memory for the %s pool (%u KB)", kPoolName[i], kPoolKb[i]);
			return;
		}
		poolInit(&_pools[i], base, size);
	}
	_enabled = true;
}

void arena_setFail(ArenaFail fail) {
	_fail = fail;
}

static uint32_t boxFree() {
	uint32_t total = 0;
	for (int i = 0; i < kArenaPools; ++i) {
		total += _pools[i].size - kHdr - _pools[i].used;
	}
	return total;
}

static void *boxAlloc(size_t req) {
	if (req > 0x7FFFFFFF) {
		return 0;
	}
	static const int kSmallOrder[kArenaPools] = { kArenaHigh, kArenaLow, kArenaCart };
	static const int kLargeOrder[kArenaPools] = { kArenaCart, kArenaLow, kArenaHigh };
	const int *order = (req >= kLargeRequest) ? kLargeOrder : kSmallOrder;
	for (int i = 0; i < kArenaPools; ++i) {
		void *p = poolAlloc(&_pools[order[i]], (uint32_t)req);
		if (p) {
			return p;
		}
	}
	if (_overflows++ == 0) {
		_firstOverflowSize = (uint32_t)req;
		_firstOverflowFree = boxFree();
	}
	if (_fail == kArenaFailFatal) {
		char buf[512];
		const int n = snprintf(buf, sizeof(buf), "Out of Saturn memory: %u bytes asked for.\n", (unsigned)req);
		arena_describe(buf + n, sizeof(buf) - n);
		error("%s", buf);
		return 0;
	}
	if (_fail == kArenaFailContinue) {
		// the game goes on with memory the Saturn does not have; the
		// first time says where the box stands, then a line each
		if (_overflows == 1) {
			char buf[512];
			const int n = snprintf(buf, sizeof(buf), "Out of Saturn memory: %u bytes asked for, taken from the PC instead (hode.ini [memory] when_full=continue).\n", (unsigned)req);
			arena_describe(buf + n, sizeof(buf) - n);
			warning("%s", buf);
		} else {
			warning("Out of Saturn memory: %u bytes asked for, taken from the PC (%u so far)", (unsigned)req, (unsigned)_overflows);
		}
	}
	return hostAlloc(req, kMagicOverflow);
}

void *arena_alloc(size_t size) {
	++_busy;
	assert(_busy == 1);
	void *p;
	if (!_enabled) {
		p = hostAlloc(size, kMagicHost);
	} else if (_outsideDepth > 0) {
		p = hostAlloc(size, kMagicOutside);
	} else {
		p = boxAlloc(size);
	}
	--_busy;
	return p;
}

void *arena_calloc(size_t count, size_t size) {
	const size_t total = count * size;
	void *p = arena_alloc(total);
	if (p) {
		memset(p, 0, total);
	}
	return p;
}

void arena_free(void *ptr) {
	if (!ptr) {
		return;
	}
	++_busy;
	assert(_busy == 1);
	Blk *b = (Blk *)ptr - 1;
	bool done = false;
	for (int i = 0; i < kArenaPools && !done; ++i) {
		if (inPool(&_pools[i], ptr)) {
			poolFree(&_pools[i], b);
			done = true;
		}
	}
	if (!done && !hostFree(b)) {
		free(ptr);	// not ours: the C library's
	}
	--_busy;
}

void *arena_realloc(void *ptr, size_t size) {
	if (!ptr) {
		return arena_alloc(size);
	}
	if (size == 0) {
		arena_free(ptr);
		return 0;
	}
	const Blk *b = (const Blk *)ptr - 1;
	bool ours = (b->magic == kMagicOutside || b->magic == kMagicOverflow || b->magic == kMagicHost);
	for (int i = 0; i < kArenaPools; ++i) {
		ours = ours || inPool(&_pools[i], ptr);
	}
	if (!ours) {
		return realloc(ptr, size);
	}
	// an outside block stays outside
	const bool outside = (b->magic == kMagicOutside);
	if (outside) {
		++_outsideDepth;
	}
	void *fresh = arena_alloc(size);
	if (outside) {
		--_outsideDepth;
	}
	if (fresh) {
		memcpy(fresh, ptr, b->req < size ? b->req : size);
		arena_free(ptr);
	}
	return fresh;
}

char *arena_strdup(const char *s) {
	const size_t len = strlen(s) + 1;
	char *p = (char *)arena_alloc(len);
	if (p) {
		memcpy(p, s, len);
	}
	return p;
}

ArenaOutside::ArenaOutside() {
	++_outsideDepth;
}

ArenaOutside::~ArenaOutside() {
	--_outsideDepth;
}

// Reports ---------------------------------------------------------------

void arena_stats(ArenaStats *out) {
	memset(out, 0, sizeof(*out));
	out->enabled = _enabled;
	for (int i = 0; i < kArenaPools; ++i) {
		const Pool *p = &_pools[i];
		ArenaPoolStats *s = &out->pool[i];
		s->name = kPoolName[i];
		s->size = p->size;
		s->used = p->used;
		s->peak = p->peak;
		s->liveBlocks = p->liveBlocks;
		s->largestFree = _enabled ? poolLargestFree(p, &s->freeBlocks) : 0;
	}
	out->boxUsed = _boxUsed;
	out->boxPeak = _boxPeak;
	out->outsideLive = _outsideLive;
	out->outsidePeak = _outsidePeak;
	out->overflows = _overflows;
	out->overflowLive = _overflowLive;
	out->overflowPeak = _overflowPeak;
	out->firstOverflowSize = _firstOverflowSize;
	out->firstOverflowFree = _firstOverflowFree;
}

void arena_resetPeaks() {
	for (int i = 0; i < kArenaPools; ++i) {
		_pools[i].peak = _pools[i].used;
	}
	_boxPeak = _boxUsed;
	_outsidePeak = _outsideLive;
	_overflowPeak = _overflowLive;
}

int arena_describe(char *buf, int size) {
	ArenaStats st;
	arena_stats(&st);
	int n = 0;
	for (int i = 0; i < kArenaPools && n < size; ++i) {
		const ArenaPoolStats *s = &st.pool[i];
		n += snprintf(buf + n, size - n, "%-4s %4u KB: %4u KB used, %4u KB peak, largest free %4u KB\n",
		              s->name, s->size / 1024, s->used / 1024, s->peak / 1024, s->largestFree / 1024);
	}
	if (n < size) {
		n += snprintf(buf + n, size - n, "outside the box: %u KB; taken from the PC: %u KB\n", st.outsideLive / 1024, st.overflowLive / 1024);
	}
	return n;
}
