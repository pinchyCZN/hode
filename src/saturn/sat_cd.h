/*
 * Reading the disc: the CD block driven directly, and the ISO 9660
 * root directory mkiso.py writes (docs/saturn_engine.txt).
 */

#ifndef SAT_CD_H__
#define SAT_CD_H__

#include <stdint.h>

enum {
	kSatSector = 2048,
	kSatMaxFiles = 64
};

/* VDP1's video RAM, which the port does not draw with: its command
   table, the read-ahead cache's 244 sectors (sat_cd.cpp), then the 8 of
   sat_fs.cpp's cache */
#define kSatCdFsCache	0x25C7C000u

struct SatCdFile {
	char name[13];		/* 8.3, upper case, no ";1" */
	uint32_t lba;		/* first sector */
	uint32_t size;		/* bytes */
};

/* Takes the CD block over and reads the root directory; false if it
   cannot, with the reason in the log (sat_log.h). */
bool satCdInit();
/* count sectors from lba to dst, which is 4-byte aligned. end, one past
   the last sector worth reading ahead - the end of the file - lets the
   drive stream on for the next read (sat_cd.cpp). */
bool satCdRead(uint32_t lba, uint32_t count, void *dst, uint32_t end = 0);
const SatCdFile *satCdFind(const char *name);
/* Read ahead: these n ranges of sectors, in order, replacing the last;
   satCdPump() fetches them into a cache until untilTicks (satTicks()),
   without waiting on the drive, and satCdRead() takes from the cache */
void satCdPrefetch(const uint32_t *lbas, const uint32_t *counts, int n);
void satCdPump(uint32_t untilTicks);
/* How many sectors from lba, up to max, the cache holds in a row */
uint32_t satCdCached(uint32_t lba, uint32_t max);

/* Since the start: sectors read, reads, the time spent in satCdRead
   (satTicks), and the plays - each a seek - they started */
struct SatCdStats {
	uint32_t sectors;
	uint32_t reads;
	uint32_t ticks;
	uint32_t plays;
	uint32_t prefetched;	/* sectors read ahead into the cache */
	uint32_t cacheHits;	/* sectors a read took from it */
	uint32_t dropped;	/* a last play's sectors found at a play's head */
};
extern SatCdStats g_satCdStats;

#endif /* SAT_CD_H__ */
