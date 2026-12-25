/*
 * hode_mon --replay: plays an hode_pc recording and checks it.
 *
 * The recording (src/rec_format.h) is handed to upstream's demo
 * player: the file system answers HOD.DEM with it, and Game::_playDemo
 * does the rest. Each frame the same checksum hode_pc recorded is
 * taken and compared; the first frame that differs is reported.
 *
 * In every other mode the per-frame checksums are still folded into a
 * trace hash, so two runs - say with and without --evict - can be shown
 * to have behaved identically.
 *
 * Built with MON_NO_HOOKS: nothing here is the engine's memory.
 */

#include "mon.h"
#include "fs.h"
#include "rec_format.h"

static uint32_t *_expected;
static uint32_t _expectedCount;
static uint32_t _frames;
static uint32_t _mismatches;
static int32_t _firstMismatch = -1;
static uint32_t _traceHash = 2166136261u;
static uint32_t _levelStarts;

static uint32_t get32(const uint8_t *p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool mon_replayLoad(const char *path, MonReplayInfo *info) {
	/* one recording at a time: a chain (--replay given more than once)
	 * loads each in turn, and each is checked on its own */
	free(_expected);
	_expected = 0;
	_expectedCount = 0;
	_frames = 0;
	_mismatches = 0;
	_firstMismatch = -1;
	_traceHash = 2166136261u;
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		return false;
	}
	fseek(fp, 0, SEEK_END);
	const long size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	uint8_t *buf = (uint8_t *)malloc(size);
	const bool ok = buf && fread(buf, 1, size, fp) == (size_t)size;
	fclose(fp);
	if (!ok || size < kRecHeaderSize || get32(buf) != kRecTag) {
		free(buf);
		return false;
	}
	memset(info, 0, sizeof(*info));
	info->ours = get32(buf + 4) == kRecOurs;
	info->frames = get32(buf + 12);
	info->level = buf[16];
	info->checkpoint = buf[17];
	info->difficulty = buf[18];
	info->rounds = buf[19];
	info->cheats = info->ours ? get32(buf + 20) : 0;
	/* version 1 files carry no flag: they were all made with cutscenes */
	const uint32_t version = info->ours ? get32(buf + 24) : 0;
	info->cutscenes = (version & kRecVersionMask) < 2 || (version & kRecFlagCutscenes) != 0;
	const long chk = kRecHeaderSize + 2 * (long)info->frames;
	if (info->ours && chk + 8 <= size && get32(buf + chk) == kRecChecksumTag) {
		_expectedCount = get32(buf + chk + 4);
		if (chk + 8 + (long)_expectedCount * 4 <= size) {
			_expected = (uint32_t *)malloc(_expectedCount * sizeof(uint32_t));
			for (uint32_t i = 0; i < _expectedCount; ++i) {
				_expected[i] = get32(buf + chk + 8 + i * 4);
			}
		} else {
			_expectedCount = 0;
		}
	}
	info->checksums = _expectedCount;
	free(buf);
	return true;
}

/* Upstream's demo player asks the file system for HOD.DEM. */
struct FileSystem_Replay : FileSystem {
	FileSystem *_inner;
	const char *_path;

	FileSystem_Replay(FileSystem *inner, const char *path) : _inner(inner), _path(path) {}
	virtual FILE *openAssetFile(const char *name) {
		if (_stricmp(name, "HOD.DEM") == 0) {
			return fopen(_path, "rb");
		}
		return _inner->openAssetFile(name);
	}
	virtual FILE *openSaveFile(const char *name, bool write) {
		return _inner->openSaveFile(name, write);
	}
	virtual int closeFile(FILE *fp) {
		return _inner->closeFile(fp);
	}
	virtual void prefetch(FILE *fp, const uint32_t *offsets, const uint32_t *sizes, int count) {
		_inner->prefetch(fp, offsets, sizes, count);
	}
	virtual uint32_t readable(FILE *fp, uint32_t offset, uint32_t size) {
		return _inner->readable(fp, offset, size);
	}
};

static FileSystem_Replay *_replayFs;

FileSystem *mon_replayFileSystem(FileSystem *inner, const char *path) {
	_replayFs = new FileSystem_Replay(inner, path);
	return _replayFs;
}

void mon_replaySetPath(const char *path) {
	if (_replayFs) {
		_replayFs->_path = path;
	}
}

void rec_levelStart(Game *g, int rounds) {
	(void)rounds;
	++_levelStarts;
	_frames = 0;
	/* both builds start the level's sound ticks from an empty buffer */
	g->_snd_bufferSize = 0;
	g->_snd_bufferOffset = 0;
	g->_snd_mixTicks = 0;
	mon_frameAudioBegin();
}

void rec_frame(Game *g) {
	mon_frameAudioTick();
	const uint32_t h = recChecksum(g);
	_traceHash = recFnv(_traceHash, h);
	if (_expected && _frames < _expectedCount && h != _expected[_frames]) {
		if (_firstMismatch < 0) {
			_firstMismatch = (int32_t)_frames;
		}
		++_mismatches;
	}
	++_frames;
}

void rec_levelEnd(Game *g) {
	(void)g;
	mon_frameAudioEnd();
}

void mon_replayReport(FILE *out) {
	const uint32_t checked = _expected ? MIN(_frames, _expectedCount) : 0;
	fprintf(out, "REPLAY frames=%u checked=%u expected=%u mismatches=%u first_mismatch=%d trace_hash=%08x level_starts=%u\n",
	        _frames, checked, _expectedCount, _mismatches, _firstMismatch, _traceHash, _levelStarts);
}
