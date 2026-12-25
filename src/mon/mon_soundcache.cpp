/*
 * hode_mon --sound-cache: sound RAM as a cache of samples.
 *
 * The Saturn design under test (docs/residency.txt 3): the level's
 * samples are kept, as 8-bit PCM, in main or cartridge RAM; the sound
 * chip mixes from its own 512 KB, which holds only what has been
 * copied in. A sample is copied in when a sound object starts using
 * it, evicting the least recently used samples not in use.
 *
 * Before every audio pull (system_mon.cpp) the samples referenced by
 * live sound objects are taken as "in use"; a short sample started and
 * finished within one game frame is still seen, because the pull
 * happens after the frame's logic and before mixing. Several cache
 * sizes are simulated at once. Sizes are the samples as converted
 * (docs/samples.txt).
 */

#include "mon.h"
#include "game.h"
#include "resource.h"

enum {
	kMaxSamples = 2048,
	kCacheSizes = 3
};

static const uint32_t kCapacities[kCacheSizes] = { 256 * 1024, 512 * 1024, 1024 * 1024 };

struct CacheSim {
	uint32_t capacity;
	uint32_t used;
	bool cached[kMaxSamples];
	uint32_t lastUse[kMaxSamples];
	uint32_t misses;
	uint64_t copied;
	uint32_t frameCopied;
	uint32_t maxFrameCopied;
	uint32_t overflowTicks;		/* in use alone exceeded capacity */
	uint32_t framesWithMiss;
	bool frameMissed;
};

static CacheSim _sims[kCacheSizes];
static bool _enabled;
static Game *_game;
static uint32_t _tick;
static bool _inUse[kMaxSamples];
static bool _prevInUse[kMaxSamples];
static uint32_t _starts;
static uint32_t _peakInUse;
static bool _peakSet[kMaxSamples];	/* the samples in use at _peakInUse */
static uint32_t _peakTick;
static uint32_t _frames;

void mon_cacheEnable(Game *g) {
	_enabled = true;
	_game = g;
	for (int i = 0; i < kCacheSizes; ++i) {
		memset(&_sims[i], 0, sizeof(_sims[i]));
		_sims[i].capacity = kCapacities[i];
	}
}

/* As converted (docs/samples.txt); a sample not loaded counts at 8 bits
   and 22 kHz, its largest. */
static uint32_t sampleSize(const Resource *res, int p) {
	const SssPcm &pcm = res->_sssPcmTable[p];
	return pcm.ptr ? pcm.dataSize : pcm.pcmSize / 2;
}

/* Called before each audio pull. */
void mon_cacheTick() {
	if (!_enabled || !_game || !_game->_res->_sssPcmTable.ptr) {
		return;
	}
	const Resource *res = _game->_res;
	const int count = MIN<int>(res->_sssPcmTable.count, kMaxSamples);
	++_tick;
	memset(_inUse, 0, sizeof(_inUse));
	uint32_t inUseBytes = 0;
	for (int i = 0; i < Game::kMaxSssObjects; ++i) {
		const SssObject *so = &_game->_sssObjectsTable[i];
		if (!so->pcm) {
			continue;
		}
		const int p = (int)(so->pcm - res->_sssPcmTable.ptr);
		if (p >= 0 && p < count && !_inUse[p]) {
			_inUse[p] = true;
			inUseBytes += sampleSize(res, p);
			if (!_prevInUse[p]) {
				++_starts;
			}
		}
	}
	if (inUseBytes > _peakInUse) {
		_peakInUse = inUseBytes;
		_peakTick = _tick;
		memcpy(_peakSet, _inUse, sizeof(_peakSet));
	}
	memcpy(_prevInUse, _inUse, sizeof(_inUse));

	for (int k = 0; k < kCacheSizes; ++k) {
		CacheSim &c = _sims[k];
		for (int p = 0; p < count; ++p) {
			if (!_inUse[p]) {
				continue;
			}
			c.lastUse[p] = _tick;
			if (c.cached[p]) {
				continue;
			}
			const uint32_t size = sampleSize(res, p);
			++c.misses;
			c.copied += size;
			c.frameCopied += size;
			c.frameMissed = true;
			c.cached[p] = true;
			c.used += size;
			/* Evict least recently used samples not in use now. */
			while (c.used > c.capacity) {
				int victim = -1;
				for (int q = 0; q < count; ++q) {
					if (c.cached[q] && !_inUse[q] && (victim < 0 || c.lastUse[q] < c.lastUse[victim])) {
						victim = q;
					}
				}
				if (victim < 0) {
					break;
				}
				c.cached[victim] = false;
				c.used -= sampleSize(res, victim);
			}
		}
		if (c.used > c.capacity) {
			++c.overflowTicks;
		}
	}
}

/* Called once per game frame, from the frame hook. */
void mon_cacheFrame() {
	if (!_enabled) {
		return;
	}
	++_frames;
	for (int k = 0; k < kCacheSizes; ++k) {
		CacheSim &c = _sims[k];
		c.maxFrameCopied = MAX(c.maxFrameCopied, c.frameCopied);
		c.frameCopied = 0;
		c.framesWithMiss += c.frameMissed;
		c.frameMissed = false;
	}
}

void mon_cacheReport(FILE *out) {
	if (!_enabled) {
		return;
	}
	for (int k = 0; k < kCacheSizes; ++k) {
		const CacheSim &c = _sims[k];
		fprintf(out, "CACHE capacity=%u frames=%u starts=%u misses=%u copied=%u max_frame_copied=%u "
		        "frames_with_miss=%u overflow_ticks=%u peak_in_use=%u\n",
		        c.capacity, _frames, _starts, c.misses, (uint32_t)c.copied, c.maxFrameCopied,
		        c.framesWithMiss, c.overflowTicks, _peakInUse);
	}
	/* PEAKSET: what was playing at the peak, as num:bytes converted:s|m */
	const Resource *res = _game->_res;
	fprintf(out, "PEAKSET tick=%u bytes=%u samples=", _peakTick, _peakInUse);
	const char *sep = "";
	for (int p = 0; p < kMaxSamples && res->_sssPcmTable.ptr && p < (int)res->_sssPcmTable.count; ++p) {
		if (_peakSet[p]) {
			fprintf(out, "%s%d:%u:%c", sep, p, sampleSize(res, p), (res->_sssPcmTable[p].flags & 1) ? 's' : 'm');
			sep = ",";
		}
	}
	fprintf(out, "\n");
}
