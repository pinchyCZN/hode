/*
 * The engine's FileSystem on the Saturn: the game's files on the disc
 * (docs/saturn_engine.txt).
 *
 * The engine reads through stdio FILE pointers (fileio.cpp), so a file
 * here is a FILE from newlib's fopencookie() over the CD: reads go
 * through a cache of 8 sectors, 16 KB, read from the disc together;
 * a read that starts on a sector boundary and takes whole sectors goes
 * straight from the disc into its destination. The FILE has a buffer
 * of its own, 1 KB, from the C library's heap: before it refills an
 * unbuffered or line-buffered FILE, newlib flushes every open FILE, and
 * the engine reads a few bytes at a time. There are no save files yet:
 * setup.cfg is neither read nor written.
 */

#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include "fs.h"
#include "sat_bup.h"
#include "sat_cd.h"
#include "sat_log.h"

#ifdef __LARGE64_FILES
typedef _off64_t SeekOff;
#else
typedef off_t SeekOff;
#endif

static const int kCacheSectors = 8;

/* setup.cfg's name and comment in the backup RAM, as the boot ROM's
   memory manager shows them */
static const char *const kSaveName = "HODE_SETUP";
static const char *const kSaveComment = "HEART DARK";
extern int g_satSaveFailed;	/* 1: a save failed, not told yet */

/* in VDP1's video RAM, past the read-ahead cache (sat_cd.h), not in high
   work RAM, which the memory box needs (docs/saturn_engine.txt 2) */
static uint8_t *const _cache = (uint8_t *)kSatCdFsCache;
static uint32_t _cacheLba = 0xFFFFFFFF;	/* first sector held */
static uint32_t _cacheCount;

struct SatFile {
	const SatCdFile *f;
	uint32_t pos;
	FILE *fp;
};

/* The open files, to find a FILE's SatFile for prefetch() */
static const int kMaxOpen = 8;
static SatFile *_open[kMaxOpen];

/* A read the disc did not give is fatal: a short read hands the engine a
   file cut off where it expects data, which it does not check, and it
   then works on what it never read. sat_cd.cpp has logged why. */
static void readFailed(const SatFile *sf) {
	char line[54];
	snprintf(line, sizeof(line), "CD READ FAILED: %s AT %u", sf->f->name,
	         (unsigned)sf->pos);
	satLogf("FATAL: %s\n", line);
	extern void satHalt(const char *why);
	satHalt(line);
}

static ssize_t fileRead(void *cookie, char *buf, size_t size) {
	SatFile *sf = (SatFile *)cookie;
	const uint32_t size0 = sf->f->size;
	if (sf->pos >= size0) {
		return 0;
	}
	if (size > size0 - sf->pos) {
		size = size0 - sf->pos;
	}
	/* the drive may stream on to the end of the file (sat_cd.cpp) */
	const uint32_t fileEnd = sf->f->lba + (size0 + kSatSector - 1) / kSatSector;
	size_t done = 0;
	while (done < size) {
		const uint32_t sector = sf->f->lba + sf->pos / kSatSector;
		const uint32_t offset = sf->pos % kSatSector;
		const size_t left = size - done;
		const bool aligned = (((uintptr_t)(buf + done)) & 3) == 0;
		if (offset == 0 && left >= kSatSector && aligned) {
			const uint32_t count = left / kSatSector;
			if (!satCdRead(sector, count, buf + done, fileEnd)) {
				readFailed(sf);
			}
			done += count * kSatSector;
			sf->pos += count * kSatSector;
			continue;
		}
		if (sector < _cacheLba || sector >= _cacheLba + _cacheCount) {
			const uint32_t lastSector = sf->f->lba + (size0 - 1) / kSatSector;
			uint32_t count = lastSector - sector + 1;
			if (count > kCacheSectors) {
				count = kCacheSectors;
			}
			/* from the read-ahead cache, only what it holds: the sectors
			   past a background read ahead are the next screen's, which
			   the drive would seek to for nothing */
			const uint32_t cached = satCdCached(sector, count);
			if (cached) {
				count = cached;
			}
			if (!satCdRead(sector, count, _cache, fileEnd)) {
				_cacheLba = 0xFFFFFFFF;
				readFailed(sf);
			}
			_cacheLba = sector;
			_cacheCount = count;
		}
		const uint8_t *src = _cache + (sector - _cacheLba) * kSatSector
		                     + offset;
		size_t n = kSatSector - offset;
		if (n > left) {
			n = left;
		}
		memcpy(buf + done, src, n);
		done += n;
		sf->pos += n;
	}
	return (ssize_t)done;
}

static int fileSeek(void *cookie, SeekOff *off, int whence) {
	SatFile *sf = (SatFile *)cookie;
	int64_t pos = *off;
	if (whence == SEEK_CUR) {
		pos += sf->pos;
	} else if (whence == SEEK_END) {
		pos += sf->f->size;
	}
	if (pos < 0) {
		return -1;
	}
	sf->pos = (uint32_t)pos;
	*off = pos;
	return 0;
}

static int fileClose(void *cookie) {
	for (int i = 0; i < kMaxOpen; ++i) {
		if (_open[i] == cookie) {
			_open[i] = 0;
		}
	}
	free(cookie);
	return 0;
}

struct FileSystem_Saturn : FileSystem {
	virtual FILE *openAssetFile(const char *name) {
		/* a replay: the game's demo player plays REPLAY.DEM for HOD.DEM,
		   as hode_mon --replay does (sat_main.cpp) */
		if (strcmp(name, "HOD.DEM") == 0 && satCdFind("REPLAY.DEM")) {
			name = "REPLAY.DEM";
		}
		const SatCdFile *f = satCdFind(name);
		if (!f) {
			return 0;
		}
		SatFile *sf = (SatFile *)malloc(sizeof(SatFile));
		sf->f = f;
		sf->pos = 0;
		cookie_io_functions_t io;
		io.read = fileRead;
		io.write = 0;
		io.seek = fileSeek;
		io.close = fileClose;
		FILE *fp = fopencookie(sf, "rb", io);
		if (!fp) {
			satLogf("fs: cannot open %s\n", name);
			free(sf);
			return 0;
		}
		setvbuf(fp, 0, _IOFBF, 1024);
		sf->fp = fp;
		for (int i = 0; i < kMaxOpen; ++i) {
			if (!_open[i]) {
				_open[i] = sf;
				break;
			}
		}
		return fp;
	}
	/* the bytes the read-ahead cache holds from offset on: a read of
	   them waits on no drive. Up to 64 sectors are looked at, enough
	   for a frame's read (docs/menu.txt 3) */
	virtual uint32_t readable(FILE *fp, uint32_t offset, uint32_t size) {
		const SatFile *sf = find(fp);
		if (!sf || size == 0) {
			return size;
		}
		const uint32_t skip = offset % kSatSector;
		uint32_t want = (skip + size + kSatSector - 1) / kSatSector;
		if (want > 64) {
			want = 64;
		}
		const uint32_t n = satCdCached(sf->f->lba + offset / kSatSector, want);
		if (n == 0) {
			return 0;
		}
		const uint32_t bytes = n * kSatSector - skip;
		return (bytes < size) ? bytes : size;
	}
	/* byte ranges of the file, sector aligned, to sectors of the disc
	   for the CD's read-ahead (sat_cd.h satCdPrefetch()) */
	virtual void prefetch(FILE *fp, const uint32_t *offsets,
	                      const uint32_t *sizes, int count) {
		const SatFile *sf = find(fp);
		if (!sf) {
			return;
		}
		enum { kMax = 16 };
		uint32_t lbas[kMax], counts[kMax];
		int n = 0;
		const uint32_t sectors = (sf->f->size + kSatSector - 1) / kSatSector;
		for (int i = 0; i < count && n < kMax; ++i) {
			const uint32_t first = offsets[i] / kSatSector;
			uint32_t last = (offsets[i] + sizes[i] + kSatSector - 1)
			                / kSatSector;
			if (last > sectors) {
				last = sectors;
			}
			if (first >= last) {
				continue;
			}
			lbas[n] = sf->f->lba + first;
			counts[n] = last - first;
			++n;
		}
		satCdPrefetch(lbas, counts, n);
	}
	/* setup.cfg - players, progress, options - kept in RAM, read from
	   the backup RAM at boot and written back to it each time the game
	   saves it (sat_bup.h), as HODE_SETUP. No other file is saved. */
	virtual FILE *openSaveFile(const char *name, bool write) {
		if (strcmp(name, "setup.cfg") != 0) {
			return 0;
		}
		if (write) {
			_saveWrite = fmemopen(_save, sizeof(_save), "wb");
			return _saveWrite;
		}
		return _saveSize ? fmemopen(_save, _saveSize, "rb") : 0;
	}
	virtual int closeFile(FILE *fp) {
		if (fp && fp == _saveWrite) {
			fflush(fp);
			_saveSize = (uint32_t)ftell(fp);
			_saveWrite = 0;
			if (satBupWrite(kSaveName, kSaveComment, _save, _saveSize) != 0) {
				/* the RAM copy stands; the player is told once
				   (system_saturn.cpp) */
				if (g_satSaveFailed == 0) {
					g_satSaveFailed = 1;
				}
			}
		}
		return fclose(fp);
	}
	static SatFile *find(FILE *fp) {
		for (int i = 0; i < kMaxOpen; ++i) {
			if (_open[i] && _open[i]->fp == fp) {
				return _open[i];
			}
		}
		return 0;
	}
	uint8_t _save[512];
	uint32_t _saveSize;
	FILE *_saveWrite;
};

int g_satSaveFailed;

FileSystem *FileSystem_Saturn_create() {
	FileSystem_Saturn *fs = new FileSystem_Saturn;
	fs->_saveWrite = 0;
	const int n = satBupRead(kSaveName, fs->_save, sizeof(fs->_save));
	fs->_saveSize = (n > 0) ? (uint32_t)n : 0;
	satLogf("bup: %s %d bytes, %d blocks free\n", kSaveName, n,
	        satBupFreeBlocks());
	return fs;
}
