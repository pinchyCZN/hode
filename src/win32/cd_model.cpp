/*
 * A CD drive's speed on the PC (cd_model.h, docs/menu.txt 5).
 *
 * The drive reads one hinted range at a time: from the first byte the
 * last FileSystem::prefetch() named, after a seek, at a constant rate.
 * readable() gives what it has read by now, by the game's own clock
 * (System::getTimeStamp(), hode_mon's virtual one). A hint carrying on
 * from where the drive is keeps it reading; any other starts it again.
 * Reads that were never hinted are not slowed: the model times the
 * background reads the game paces by readable(), not every read.
 */

#include "cd_model.h"
#include "system.h"

/* the drive's speed; 0: no model, reads come at once */
static uint32_t _bytesPerSec;
static uint32_t _seekMs;

void cdModel_setSpeed(uint32_t kbs, uint32_t seekMs) {
	_bytesPerSec = kbs * 1024;
	_seekMs = seekMs;
}

struct FileSystem_CdModel : FileSystem {
	FileSystem *_inner;
	FILE *_fp;		/* the file the drive reads, 0: idle */
	uint32_t _start;	/* where it started */
	uint32_t _t0;		/* when it started, after its seek */

	FileSystem_CdModel(FileSystem *inner)
		: _inner(inner), _fp(0), _start(0), _t0(0) {
	}
	/* how far the drive has read */
	uint32_t position() const {
		const uint32_t now = g_system->getTimeStamp();
		if ((int32_t)(now - _t0) <= 0) {
			return _start;
		}
		return _start + (uint32_t)((uint64_t)(now - _t0) * _bytesPerSec / 1000);
	}
	virtual FILE *openAssetFile(const char *name) {
		return _inner->openAssetFile(name);
	}
	virtual FILE *openSaveFile(const char *name, bool write) {
		return _inner->openSaveFile(name, write);
	}
	virtual int closeFile(FILE *fp) {
		if (fp == _fp) {
			_fp = 0;
		}
		return _inner->closeFile(fp);
	}
	virtual void prefetch(FILE *fp, const uint32_t *offsets,
	                      const uint32_t *sizes, int count) {
		_inner->prefetch(fp, offsets, sizes, count);
		if (count == 0) {
			_fp = 0;
			return;
		}
		if (fp == _fp && offsets[0] >= _start && offsets[0] <= position()) {
			return;	/* carrying on */
		}
		_fp = fp;
		_start = offsets[0];
		_t0 = g_system->getTimeStamp() + _seekMs;
	}
	virtual uint32_t readable(FILE *fp, uint32_t offset, uint32_t size) {
		if (_bytesPerSec == 0 || fp != _fp || offset < _start) {
			return size;
		}
		const uint32_t pos = position();
		if (pos <= offset) {
			return 0;
		}
		return (pos - offset < size) ? pos - offset : size;
	}
};

FileSystem *cdModel_create(FileSystem *inner) {
	return new FileSystem_CdModel(inner);
}
