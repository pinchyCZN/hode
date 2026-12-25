/*
 * The CD block, driven directly (sat_cd.h, docs/saturn_engine.txt).
 *
 * A command is four 16-bit words written to CR1-CR4, CR4 last; the
 * block answers in the same registers and sets CMOK in HIRQ. A bit of
 * HIRQ is cleared by writing 0 to it and 1 to the others. Sectors are
 * read by playing a range of the disc into buffer partition 0, through
 * filter 0, which takes every sector, and taking them out of the
 * partition as they arrive through the data transfer register. The
 * command formats follow Kronos's model of the block (cs2.c), which
 * cites Sega's CD block manual.
 */

#include <string.h>
#include "sat_cd.h"
#include "sat_hw.h"
#include "sat_log.h"

#define CDB_REG(o)	(*(volatile uint16_t *)(0x25890000u + (o)))
#define CDB_HIRQ	CDB_REG(0x08)
#define CDB_CR1		CDB_REG(0x18)
#define CDB_CR2		CDB_REG(0x1C)
#define CDB_CR3		CDB_REG(0x20)
#define CDB_CR4		CDB_REG(0x24)
#define CDB_DATA	(*(volatile uint32_t *)0x25818000u)

enum {
	kHirqCmok = 0x0001,	/* command done, registers hold the answer */
	kHirqDrdy = 0x0002,	/* data ready for transfer */
	kHirqEhst = 0x0080,	/* host I/O ended */
	kStatReject = 0xFF,
	kFadOffset = 150	/* FAD of LBA 0: the 2-second lead-in */
};

SatCdStats g_satCdStats;

static SatCdFile _files[kSatMaxFiles];
static int _fileCount;
static uint8_t _sector[kSatSector] __attribute__((aligned(4)));

/* Waits for any of the HIRQ bits, at most two seconds of the timer */
static bool waitHirq(uint16_t bits) {
	const uint32_t start = satTicks();
	while (!(CDB_HIRQ & bits)) {
		if (satTicks() - start > 2 * satTickHz()) {
			return false;
		}
	}
	return true;
}

static bool command(uint16_t cr1, uint16_t cr2, uint16_t cr3, uint16_t cr4,
                    uint16_t *out = 0, uint16_t clear = 0) {
	waitHirq(kHirqCmok);	/* the previous command's answer, if any */
	CDB_HIRQ = (uint16_t)~(kHirqCmok | clear);
	CDB_CR1 = cr1;
	CDB_CR2 = cr2;
	CDB_CR3 = cr3;
	CDB_CR4 = cr4;
	if (!waitHirq(kHirqCmok)) {
		satLogf("cd: command %04x: no answer\n", cr1);
		return false;
	}
	uint16_t r[4] = { CDB_CR1, CDB_CR2, CDB_CR3, CDB_CR4 };
	if (out) {
		memcpy(out, r, sizeof(r));
	}
	if ((r[0] >> 8) == kStatReject) {
		satLogf("cd: command %04x %04x %04x %04x rejected\n",
		        cr1, cr2, cr3, cr4);
		return false;
	}
	return true;
}

static void resetPartition0() {
	/* Reset Selector, partition 0 */
	command(0x4800, 0x0000, 0x0000, 0x0000);
}

/*
 * The drive streams: a read starts playing from its first sector to the
 * end it is given - the end of its file - and the sectors pile up in
 * partition 0 as the drive reads them, up to the block's 200. A read
 * that carries on where the last one stopped takes them from there, one
 * a little further on drops those between; any other read plays anew.
 * A new play costs a seek, which Kronos times as a drive would: about a
 * second of emulated time against 1/150 s a sector once it is reading.
 *
 * No timing is relied on to tell the plays apart. The partition is
 * emptied before Play Disc, so none of the new play's sectors is thrown
 * away with the last play's - Yabause 0.9.14 seeks in no time, and its
 * first sector could land before a reset sent after the play - and the
 * last play may still deliver a sector or two before the play command
 * stops it: those are dropped by their FAD (dropStale()).
 */
enum { kSkipMax = 64 };		/* sectors dropped rather than sought past */

static bool _streaming;
static uint32_t _next;		/* the sector the partition holds first */
static uint32_t _end;		/* the play's end, one past its last sector */
static bool _unchecked;		/* the play's first sector not seen yet */
static uint32_t _dropped;	/* the last play's sectors dropped before it */

static bool startPlay(uint32_t lba, uint32_t end) {
	/* the partition emptied of what the last play read */
	resetPartition0();
	/* Play Disc: from FAD (bit 23 set) for a count of sectors (bit 23
	   set), play mode 00H: no repeat, the head position follows */
	const uint32_t fad = lba + kFadOffset, count = end - lba;
	const uint16_t cr1 = (uint16_t)(0x1000 | 0x80 | ((fad >> 16) & 0x7F));
	const uint16_t cr3 = (uint16_t)(0x0080 | ((count >> 16) & 0x7F));
	_streaming = command(cr1, (uint16_t)fad, cr3, (uint16_t)count);
	_next = lba;
	_end = end;
	_unchecked = _streaming;
	_dropped = 0;
	++g_satCdStats.plays;
	return _streaming;
}

/* Of the ready sectors at the partition's head, drops those before the
   play's first: the last play's, which it delivered between the reset
   and the play command. Asked once a play, by Get Sector Info, which
   gives a sector's FAD; once the first is found the rest follow it in
   order. Returns the sectors left, the play's; ok false if the block
   did not answer. */
static uint32_t dropStale(uint32_t ready, bool *ok) {
	*ok = true;
	while (_unchecked && ready) {
		uint16_t r[4];
		/* Get Sector Info (54H; 52H is Calculate Actual Size):
		   partition 0, its first sector */
		if (!command(0x5400, 0x0000, 0x0000, 0x0000, r)) {
			*ok = false;
			return 0;
		}
		const uint32_t fad = ((uint32_t)(r[0] & 0xFF) << 16) | r[1];
		if (fad == _next + kFadOffset) {
			_unchecked = false;
			break;
		}
		command(0x6200, 0x0000, 0x0000, 1);	/* Delete Sector Data: it */
		--ready;
		++_dropped;
		++g_satCdStats.dropped;
	}
	if (!_unchecked && _dropped) {
		satLogf("cd: %u sectors of the last play before %u\n",
		        (unsigned)_dropped, (unsigned)_next);
		_dropped = 0;
	}
	return ready;
}

/* The sectors in partition 0, at least one; 0 after five seconds */
static uint32_t waitSectors() {
	const uint32_t start = satTicks();
	for (;;) {
		uint16_t r[4];
		/* Get Sector Number */
		if (!command(0x5100, 0x0000, 0x0000, 0x0000, r)) {
			return 0;
		}
		if (r[3] != 0) {
			return r[3];
		}
		if (satTicks() - start > 5 * satTickHz()) {
			satLogf("cd: no sector %u from the drive\n", (unsigned)_next);
			return 0;
		}
	}
}

/* The play's sectors in partition 0, at least one; 0 if none came */
static uint32_t playSectors() {
	for (;;) {
		const uint32_t ready = waitSectors();
		if (!ready) {
			return 0;
		}
		bool ok;
		const uint32_t left = dropStale(ready, &ok);
		if (!ok) {
			return 0;
		}
		if (left) {
			return left;
		}
	}
}

/* count sectors from the drive's stream, waiting for them */
static bool streamRead(uint32_t lba, uint32_t count, uint32_t *p,
                       uint32_t end) {
	if (end < lba + count) {
		end = lba + count;
	}
	if (!_streaming || lba < _next || lba > _next + kSkipMax ||
	    lba + count > _end) {
		if (!startPlay(lba, end)) {
			return false;
		}
	}
	while (_next < lba) {
		const uint32_t ready = playSectors();
		if (!ready) {
			_streaming = false;
			return false;
		}
		const uint32_t n = (ready < lba - _next) ? ready : lba - _next;
		command(0x6200, 0x0000, 0x0000, (uint16_t)n);	/* Delete Sector Data */
		_next += n;
	}
	uint32_t got = 0;
	while (got < count) {
		const uint32_t ready = playSectors();
		if (!ready) {
			_streaming = false;
			return false;
		}
		const uint32_t take = (ready < count - got) ? ready : count - got;
		/* Get Then Delete Sector Data: partition 0, from its first sector */
		if (!command(0x6300, 0x0000, 0x0000, (uint16_t)take, 0,
		             kHirqDrdy | kHirqEhst) || !waitHirq(kHirqDrdy)) {
			satLogf("cd: no data for sector %u\n", (unsigned)_next);
			_streaming = false;
			return false;
		}
		for (uint32_t i = 0; i < take * (kSatSector / 4); ++i) {
			*p++ = CDB_DATA;
		}
		command(0x0600, 0x0000, 0x0000, 0x0000);	/* End Data Transfer */
		got += take;
		_next += take;
	}
	return true;
}

/*
 * Read ahead (FileSystem::prefetch, docs/saturn_engine.txt 9): ranges the
 * game is likely to read soon are fetched while it waits out its frames
 * (satCdPump(), from System::sleep()), into a cache of sectors in VDP1's
 * video RAM, which the port leaves idle: 244 sectors from 25C02000H, past
 * VDP1's command table, up to sat_fs.cpp's cache (sat_cd.h). A read
 * takes what the cache holds and asks the drive only for the rest.
 */
#define CACHE_RAM	((volatile uint32_t *)0x25C02000u)
enum {
	kCacheSlots = (kSatCdFsCache - 0x25C02000u) / kSatSector,	/* 244 */
	kMaxPrefetch = 16
};

static uint32_t _cacheLba[kCacheSlots];		/* 0xFFFFFFFF: empty */
static uint32_t _cacheUse[kCacheSlots];		/* last use, for LRU */
static uint32_t _cacheClock;

struct PrefetchRange {
	uint32_t cur;	/* the next sector to fetch */
	uint32_t end;
};
static PrefetchRange _prefetch[kMaxPrefetch];
static int _prefetchCount, _prefetchHead;

static int cacheFind(uint32_t lba) {
	for (int i = 0; i < kCacheSlots; ++i) {
		if (_cacheLba[i] == lba) {
			return i;
		}
	}
	return -1;
}

/* A slot for lba: an empty one, else the one used longest ago */
static int cacheSlot(uint32_t lba) {
	int best = 0;
	for (int i = 0; i < kCacheSlots; ++i) {
		if (_cacheLba[i] == 0xFFFFFFFF) {
			best = i;
			break;
		}
		if (_cacheUse[i] < _cacheUse[best]) {
			best = i;
		}
	}
	_cacheLba[best] = lba;
	_cacheUse[best] = ++_cacheClock;
	return best;
}

static volatile uint32_t *cacheData(int slot) {
	return CACHE_RAM + slot * (kSatSector / 4);
}

bool satCdRead(uint32_t lba, uint32_t count, void *dst, uint32_t end) {
	if (count == 0) {
		return true;
	}
	const uint32_t t0 = satTicks();
	uint32_t *p = (uint32_t *)dst;
	uint32_t i = 0;
	while (i < count) {
		const int slot = cacheFind(lba + i);
		if (slot >= 0) {
			const volatile uint32_t *c = cacheData(slot);
			for (int k = 0; k < kSatSector / 4; ++k) {
				p[k] = c[k];
			}
			_cacheUse[slot] = ++_cacheClock;
			p += kSatSector / 4;
			++i;
			++g_satCdStats.cacheHits;
			continue;
		}
		/* a run the cache does not hold, from the drive */
		uint32_t j = i + 1;
		while (j < count && cacheFind(lba + j) < 0) {
			++j;
		}
		if (!streamRead(lba + i, j - i, p, end)) {
			return false;
		}
		p += (j - i) * (kSatSector / 4);
		i = j;
	}
	g_satCdStats.sectors += count;
	++g_satCdStats.reads;
	g_satCdStats.ticks += satTicks() - t0;
	return true;
}

/* The ranges are taken in order up to what the cache holds, the last
   cut short: the sectors fetched last are the ones kept, so a longer
   list would push out its own first, likeliest, ranges */
/* A range read ahead lies mostly in slots one after another: the next
   slot is tried before the whole cache */
uint32_t satCdCached(uint32_t lba, uint32_t max) {
	uint32_t n = 0;
	int slot = -1;
	while (n < max) {
		if (slot >= 0 && slot + 1 < kCacheSlots &&
		    _cacheLba[slot + 1] == lba + n) {
			++slot;
		} else {
			slot = cacheFind(lba + n);
			if (slot < 0) {
				break;
			}
		}
		++n;
	}
	return n;
}

void satCdPrefetch(const uint32_t *lbas, const uint32_t *counts, int n) {
	_prefetchCount = 0;
	_prefetchHead = 0;
	uint32_t budget = kCacheSlots;
	for (int i = 0; i < n && _prefetchCount < kMaxPrefetch && budget; ++i) {
		const uint32_t count = (counts[i] < budget) ? counts[i] : budget;
		if (count == 0) {
			continue;
		}
		_prefetch[_prefetchCount].cur = lbas[i];
		_prefetch[_prefetchCount].end = lbas[i] + count;
		++_prefetchCount;
		budget -= count;
	}
	/* what the cache holds of them already counts as just used, not to
	   be pushed out by the rest */
	for (int s = 0; s < kCacheSlots; ++s) {
		for (int i = 0; i < _prefetchCount; ++i) {
			const PrefetchRange &r = _prefetch[i];
			if (_cacheLba[s] - r.cur < r.end - r.cur) {
				_cacheUse[s] = ++_cacheClock;
				break;
			}
		}
	}
}

/* Moves sectors the drive has read into the cache, until untilTicks; it
   never waits on the drive, which reads on by itself in between */
void satCdPump(uint32_t untilTicks) {
	while ((int32_t)(untilTicks - satTicks()) > 0) {
		/* the range to fetch, past what the cache holds already */
		PrefetchRange *r = 0;
		while (_prefetchHead < _prefetchCount) {
			PrefetchRange *q = &_prefetch[_prefetchHead];
			while (q->cur < q->end && cacheFind(q->cur) >= 0) {
				++q->cur;
			}
			if (q->cur < q->end) {
				r = q;
				break;
			}
			++_prefetchHead;
		}
		if (!r) {
			return;
		}
		if (!_streaming || _next != r->cur || r->cur >= _end) {
			if (!startPlay(r->cur, r->end)) {
				return;
			}
		}
		uint16_t res[4];
		/* Get Sector Number: what the drive has read so far */
		if (!command(0x5100, 0x0000, 0x0000, 0x0000, res)) {
			return;
		}
		bool ok;
		uint32_t take = dropStale(res[3], &ok);
		if (!ok) {
			_streaming = false;
			return;
		}
		if (take == 0) {
			continue;	/* seeking or reading: ask again */
		}
		if (take > r->end - r->cur) {
			take = r->end - r->cur;
		}
		if (take > 4) {
			take = 4;	/* a few at a time, to keep to untilTicks */
		}
		if (!command(0x6300, 0x0000, 0x0000, (uint16_t)take, 0,
		             kHirqDrdy | kHirqEhst) || !waitHirq(kHirqDrdy)) {
			_streaming = false;
			return;
		}
		for (uint32_t k = 0; k < take; ++k) {
			volatile uint32_t *c = cacheData(cacheSlot(r->cur + k));
			for (int w = 0; w < kSatSector / 4; ++w) {
				c[w] = CDB_DATA;
			}
		}
		command(0x0600, 0x0000, 0x0000, 0x0000);	/* End Data Transfer */
		r->cur += take;
		_next += take;
		g_satCdStats.prefetched += take;
	}
}

static uint32_t le32(const uint8_t *p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool satCdInit() {
	for (int i = 0; i < kCacheSlots; ++i) {
		_cacheLba[i] = 0xFFFFFFFF;
	}
	command(0x7500, 0x0000, 0x0000, 0x0000);	/* Abort File: the boot ROM's */
	command(0x0600, 0x0000, 0x0000, 0x0000);	/* End Data Transfer */
	command(0x6000, 0x0000, 0x0000, 0x0000);	/* Set Sector Length: 2048 */
	resetPartition0();
	/* Set CD Device Connection: the drive into filter 0, whose sectors go
	   to partition 0 */
	if (!command(0x3000, 0x0000, 0x0000, 0x0000)) {
		return false;
	}
	/* the primary volume descriptor, then the root directory it names */
	if (!satCdRead(16, 1, _sector) || memcmp(_sector + 1, "CD001", 5) != 0) {
		satLogf("cd: no ISO 9660 volume descriptor\n");
		return false;
	}
	const uint32_t rootLba = le32(_sector + 156 + 2);
	const uint32_t rootSize = le32(_sector + 156 + 10);
	const uint32_t rootSectors = (rootSize + kSatSector - 1) / kSatSector;
	_fileCount = 0;
	for (uint32_t s = 0; s < rootSectors; ++s) {
		if (!satCdRead(rootLba + s, 1, _sector)) {
			return false;
		}
		for (int i = 0; i < kSatSector && _sector[i] != 0; i += _sector[i]) {
			const uint8_t *rec = _sector + i;
			const int nameLen = rec[32];
			if ((rec[25] & 2) || nameLen < 1 ||
			    (nameLen == 1 && rec[33] <= 1)) {
				continue;	/* a directory, "." or ".." */
			}
			if (_fileCount == kSatMaxFiles) {
				satLogf("cd: more than %d files\n", kSatMaxFiles);
				break;
			}
			SatCdFile *f = &_files[_fileCount++];
			int n = 0;
			while (n < nameLen && n < 12 && rec[33 + n] != ';') {
				f->name[n] = (char)rec[33 + n];
				++n;
			}
			f->name[n] = 0;
			f->lba = le32(rec + 2);
			f->size = le32(rec + 10);
		}
	}
	satLogf("cd: %d files in the root directory\n", _fileCount);
	return true;
}

const SatCdFile *satCdFind(const char *name) {
	for (int i = 0; i < _fileCount; ++i) {
		const char *a = _files[i].name, *b = name;
		while (*a && *b && *a == ((*b >= 'a' && *b <= 'z') ? *b - 32 : *b)) {
			++a;
			++b;
		}
		if (!*a && !*b) {
			return &_files[i];
		}
	}
	return 0;
}
