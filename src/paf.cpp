/*
 * Heart of Darkness engine rewrite
 * Copyright (C) 2009-2011 Gregory Montoir (cyx@users.sourceforge.net)
 */

#include "fs.h"
#include "paf.h"
#include "system.h"
#include "util.h"

static const char *const _filenames[] = {
	"hod.paf",
	"hod_demo.paf",
	"hod_demo2.paf",
	"hod_oem.paf",
	0
};

static bool openPaf(FileSystem *fs, File *f) {
	for (int i = 0; _filenames[i]; ++i) {
		FILE *fp = fs->openAssetFile(_filenames[i]);
		if (fp) {
			f->setFp(fp);
			return true;
		}
	}
	return false;
}

static void closePaf(FileSystem *fs, File *f) {
	if (f->_fp) {
		fs->closeFile(f->_fp);
		f->_fp = 0;
	}
}

PafPlayer::PafPlayer(FileSystem *fs)
	: _fs(fs) {
	_skipCutscenes = !openPaf(_fs, &_file);
	// the file's table of the cutscenes' offsets, 200 bytes, read once:
	// upstream read a cutscene's from it as it loaded, a seek to the
	// file's start on the Saturn and another back to the cutscene, some
	// 0.5 s more of its wait (docs/saturn_engine.txt 8)
	memset(_videoOffsets, 0, sizeof(_videoOffsets));
	if (!_skipCutscenes) {
		_file.seek(0, SEEK_SET);
		for (int i = 0; i < kMaxVideosCount; ++i) {
			_videoOffsets[i] = _file.readUint32();
		}
	}
	_videoNum = -1;
	memset(&_pafHdr, 0, sizeof(_pafHdr));
	memset(_pageBuffers, 0, sizeof(_pageBuffers));
	_demuxAudioFrameBlocks = 0;
	_demuxVideoFrameBlocks = 0;
	_audioQueue = _audioQueueTail = 0;
	_playedMask = 0;
	memset(&_pafCb, 0, sizeof(_pafCb));
	_volume = 128;
	_frameMs = kFrameDuration;
}

PafPlayer::~PafPlayer() {
	unload();
	closePaf(_fs, &_file);
}

void PafPlayer::setVolume(int volume) {
	_volume = volume;
}

// Levels preload a cutscene from their screen scripts, ahead of playing
// it, and upstream read its header and took its buffers then - some 650
// KB to 1 MB, held through the play in between, and in rock and isld,
// whose falls are preloaded again after each, through most of the level
// (docs/arena.txt 5). A cutscene is loaded as it starts to play instead
// (load(), from play()): its buffers are the box's only while it plays,
// and its header's read, a seek on the Saturn, falls at the cutscene's
// start and not in the middle of play.
void PafPlayer::preload(int num) {
	debug(kDebug_PAF, "preload %d", num);
	assert(num >= 0 && num < kMaxVideosCount);
}

void PafPlayer::load(int num) {
	debug(kDebug_PAF, "load %d", num);
	assert(num >= 0 && num < kMaxVideosCount);
	// Already loaded: nothing to do
	if (_videoNum == num && _pageBuffers[0]) {
		return;
	}
	if (_videoNum != num) {
		unload(_videoNum);
		_videoNum = num;
	}
	_videoOffset = _videoOffsets[num];
	_file.seek(_videoOffset, SEEK_SET);
	memset(&_pafHdr, 0, sizeof(_pafHdr));
	if (!readPafHeader()) {
		unload();
		return;
	}
	uint8_t *buffer = (uint8_t *)calloc(kPageBufferSize * 4 + 256 * 4, 1);
	if (!buffer) {
		warning("preloadPaf() Unable to allocate page buffers");
		unload();
		return;
	}
	for (int i = 0; i < 4; ++i) {
		_pageBuffers[i] = buffer + i * kPageBufferSize;
	}
	_demuxVideoFrameBlocks = (uint8_t *)calloc(_pafHdr.maxVideoFrameBlocksCount, _pafHdr.readBufferSize);
	if (_pafHdr.maxAudioFrameBlocksCount != 0) {
		// the sound's blocks come in order and are decoded as they
		// come (decodeAudioFrame()): what is held is the part of a
		// stride not yet whole and the block after it, 7 KB, not the
		// file's 128 KB of block offsets
		_demuxAudioFrameBlocks = (uint8_t *)calloc(kAudioStrideSize + kBufferBlockSize, 1);
		_flushAudioSize = (_pafHdr.maxAudioFrameBlocksCount - 1) * _pafHdr.readBufferSize;
	} else {
		_demuxAudioFrameBlocks = 0;
		_flushAudioSize = 0;
	}
	_audioBufferOffsetRd = 0;
	_audioBufferOffsetWr = 0;
	_audioQueue = _audioQueueTail = 0;
}

void PafPlayer::play(int num) {
	debug(kDebug_PAF, "play %d", num);
	if (_videoNum != num) {
		load(num);
	}
	if (_videoNum == num) {
		_playedMask |= 1 << num;
		mainLoop();
	}
}

void PafPlayer::unload(int num) {
	if (_videoNum < 0) {
		return;
	}
	free(_pageBuffers[0]);
	memset(_pageBuffers, 0, sizeof(_pageBuffers));
	free(_demuxVideoFrameBlocks);
	_demuxVideoFrameBlocks = 0;
	free(_demuxAudioFrameBlocks);
	_demuxAudioFrameBlocks = 0;
	free(_pafHdr.frameBlocksCountTable);
	free(_pafHdr.framesOffsetTable);
	free(_pafHdr.frameBlocksOffsetTable);
	memset(&_pafHdr, 0, sizeof(_pafHdr));
	_videoNum = -1;
	while (_audioQueue) {
		PafAudioQueue *next = _audioQueue->next;
		free(_audioQueue->buffer);
		free(_audioQueue);
		_audioQueue = next;
	}
	_audioQueueTail = 0;
}

bool PafPlayer::readPafHeader() {
	static const char *kSignature = "Packed Animation File V1.0\n(c) 1992-96 Amazing Studio\n";
	_file.read(_bufferBlock, kBufferBlockSize);
	if (memcmp(_bufferBlock, kSignature, strlen(kSignature)) != 0) {
		warning("readPafHeader() Unexpected signature");
		return false;
	}
	_pafHdr.frameDuration = READ_LE_UINT32(_bufferBlock + 0x88);
	_pafHdr.startOffset = READ_LE_UINT32(_bufferBlock + 0xA4);
	_pafHdr.preloadFrameBlocksCount = READ_LE_UINT32(_bufferBlock + 0x9C);
	_pafHdr.readBufferSize = READ_LE_UINT32(_bufferBlock + 0x98);
	assert(_pafHdr.readBufferSize == kBufferBlockSize);
	_pafHdr.framesCount = READ_LE_UINT32(_bufferBlock + 0x84);
	if (_pafHdr.framesCount <= 0) {
		warning("readPafHeader() Invalid number of frames %d", _pafHdr.framesCount);
		return false;
	}
	_pafHdr.maxVideoFrameBlocksCount = READ_LE_UINT32(_bufferBlock + 0xA8);
	_pafHdr.maxAudioFrameBlocksCount = READ_LE_UINT32(_bufferBlock + 0xAC);
	_pafHdr.frameBlocksCount = READ_LE_UINT32(_bufferBlock + 0xA0);
	if (_pafHdr.frameBlocksCount <= 0) {
		warning("readPafHeader() Invalid number of blocks %d", _pafHdr.frameBlocksCount);
		return false;
	}
	_pafHdr.frameBlocksCountTable = readPafHeaderTable(_pafHdr.framesCount);
	_pafHdr.framesOffsetTable = readPafHeaderTable(_pafHdr.framesCount);
	_pafHdr.frameBlocksOffsetTable = readPafHeaderTable(_pafHdr.frameBlocksCount);
	return _pafHdr.frameBlocksCountTable != 0 && _pafHdr.framesOffsetTable != 0 && _pafHdr.frameBlocksOffsetTable != 0;
}

uint32_t *PafPlayer::readPafHeaderTable(int count) {
	uint32_t *dst = (uint32_t *)malloc(count * sizeof(uint32_t));
	if (!dst) {
		warning("readPafHeaderTable() Unable to allocate %d bytes", count * sizeof(uint32_t));
		return 0;
	}
	for (int i = 0; i < count; ++i) {
		dst[i] = _file.readUint32();
	}
	const int align = (count * 4) & 0x7FF;
	if (align != 0) {
		_file.seek(0x800 - align, SEEK_CUR);
	}
	return dst;
}

void PafPlayer::decodeVideoFrame(const uint8_t *src) {
	const uint8_t *base = src;
	const int code = *src++;
	if (code & 0x20) {
		for (int i = 0; i < 4; ++i) {
			memset(_pageBuffers[i], 0, kPageBufferSize);
		}
		memset(_paletteBuffer, 0, sizeof(_paletteBuffer));
		_paletteChanged = true;
		_currentPageBuffer = 0;
	}
	if (code & 0x40) {
		const int index = src[0];
		const int count = (src[1] + 1) * 3;
		assert(index * 3 + count <= 768);
		src += 2;
		memcpy(_paletteBuffer + index * 3, src, count);
		_paletteChanged = true;
		src += count;
	}
	switch (code & 0xF) {
	case 0:
		decodeVideoFrameOp0(base, src, code);
		break;
	case 1:
		decodeVideoFrameOp1(src);
		break;
	case 2:
		decodeVideoFrameOp2(src);
		break;
	case 4:
		decodeVideoFrameOp4(src);
		break;
	}
}

// The decoder's inner copies, written for the SH-2 (docs/saturn_engine.txt
// 8): upstream copied each 4-byte row of a block with a call to memcpy,
// and tested a mask's bits by a shift by a count that varies, a libgcc
// call there; together most of a frame's decoding. A row is now one
// 32-bit or two 16-bit moves when both ends line up, four byte moves
// when not, and a mask's bits are tested one by one against constants.
// A block may be copied from the page it is written to, a pixel or so
// away, so the four bytes are all read before any is written: what the
// PC's memcpy of 4 bytes, a single 32-bit move, does
static inline void pafCopy4(uint8_t *dst, const uint8_t *src) {
	const uintptr_t align = (uintptr_t)dst | (uintptr_t)src;
	if ((align & 3) == 0) {
		*(uint32_t *)dst = *(const uint32_t *)src;
	} else if ((align & 1) == 0) {
		const uint16_t a = ((const uint16_t *)src)[0];
		const uint16_t b = ((const uint16_t *)src)[1];
		((uint16_t *)dst)[0] = a;
		((uint16_t *)dst)[1] = b;
	} else {
		const uint8_t a = src[0], b = src[1], c = src[2], d = src[3];
		dst[0] = a;
		dst[1] = b;
		dst[2] = c;
		dst[3] = d;
	}
}

static void pafCopy4x4h(uint8_t *dst, const uint8_t *src) {
	pafCopy4(dst, src);
	pafCopy4(dst + 256, src + 4);
	pafCopy4(dst + 512, src + 8);
	pafCopy4(dst + 768, src + 12);
}

static void pafCopy4x4v(uint8_t *dst, const uint8_t *src) {
	pafCopy4(dst, src);
	pafCopy4(dst + 256, src + 256);
	pafCopy4(dst + 512, src + 512);
	pafCopy4(dst + 768, src + 768);
}

// mask bit 3 is the row's first pixel, bit 0 its last. A full mask is one
// row's copy: upstream's byte by byte would differ only for a source 1 to
// 3 bytes before its destination, and every frame of HOD.PAF's 50
// cutscenes decodes the same either way
static inline void pafCopySrcMask(uint8_t mask, uint8_t *dst, const uint8_t *src) {
	if (mask == 15) {
		pafCopy4(dst, src);
		return;
	}
	if (mask & 8) {
		dst[0] = src[0];
	}
	if (mask & 4) {
		dst[1] = src[1];
	}
	if (mask & 2) {
		dst[2] = src[2];
	}
	if (mask & 1) {
		dst[3] = src[3];
	}
}

static inline void pafCopyColorMask(uint8_t mask, uint8_t *dst, uint8_t color) {
	if (mask & 8) {
		dst[0] = color;
	}
	if (mask & 4) {
		dst[1] = color;
	}
	if (mask & 2) {
		dst[2] = color;
	}
	if (mask & 1) {
		dst[3] = color;
	}
}

static const char *const updateSequences[] = {
	/* 0x0 */ "",
	/* 0x1 */ "\x02",
	/* 0x2 */ "\x05\x07",
	/* 0x3 */ "\x05",
	/* 0x4 */ "\x06",
	/* 0x5 */ "\x05\x07\x05\x07",
	/* 0x6 */ "\x05\x07\x05",
	/* 0x7 */ "\x05\x07\x06",
	/* 0x8 */ "\x05\x05",
	/* 0x9 */ "\x03",
	/* 0xa */ "\x06\x06",
	/* 0xb */ "\x02\x04",
	/* 0xc */ "\x02\x04\x05\x07",
	/* 0xd */ "\x02\x04\x05",
	/* 0xe */ "\x02\x04\x06",
	/* 0xf */ "\x02\x04\x05\x07\x05\x07"
};

uint8_t *PafPlayer::getVideoPageOffset(uint16_t val) {
	const int x = val & 0x7F; val >>= 7;
	const int y = val & 0x7F; val >>= 7;
	return _pageBuffers[val] + (y * kVideoWidth + x) * 2;
}

void PafPlayer::decodeVideoFrameOp0(const uint8_t *base, const uint8_t *src, uint8_t code) {
	const int count = *src++;
	if (count != 0) {
		if ((code & 0x10) != 0) {
			const int align = (src - base) & 3;
			if (align != 0) {
				src += 4 - align;
			}
		}
		for (int i = 0; i < count; ++i) {
			uint8_t *dst = getVideoPageOffset((src[0] << 8) | src[1]);
			uint32_t offset = (src[1] & 0x7F) * 2;
			const uint32_t end = READ_LE_UINT16(src + 2) + offset; src += 4;
			do {
				++offset;
				pafCopy4x4h(dst, src);
				src += 16;
				if ((offset & 0x3F) == 0) {
					dst += kVideoWidth * 3;
				}
				dst += 4;
			} while (offset < end);
		}
	}

	uint8_t *dst = _pageBuffers[_currentPageBuffer];
	for (int y = 0; y < kVideoHeight; y += 4, dst += kVideoWidth * 3) {
		for (int x = 0; x < kVideoWidth; x += 4, dst += 4) {
			const uint8_t *src2 = getVideoPageOffset((src[0] << 8) | src[1]); src += 2;
			pafCopy4x4v(dst, src2);
		}
	}

	const uint32_t opcodesSize = READ_LE_UINT16(src); src += 4;
	const uint8_t *opcodesData = src;
	src += opcodesSize;

	uint8_t mask = 0;
	uint8_t color = 0;
	const uint8_t *src2 = 0;
	const char *seq;

	dst = _pageBuffers[_currentPageBuffer];
	for (int y = 0; y < kVideoHeight; y += 4, dst += kVideoWidth * 3) {
		for (int x = 0; x < kVideoWidth; x += 4, dst += 4) {
			if (x & 4) {
				seq = updateSequences[*opcodesData & 15];
				++opcodesData;
			} else {
				seq = updateSequences[*opcodesData >> 4];
			}
			for (; (code = *seq) != 0; ++seq) {
				uint32_t offset = kVideoWidth * 2;
				switch (code) {
				case 2:
					offset = 0;
					/* fall-through */
				case 3:
					color = *src++;
					/* fall-through */
				case 4:
					mask = *src++;
					pafCopyColorMask(mask >> 4, dst + offset, color);
					offset += kVideoWidth;
					pafCopyColorMask(mask & 15, dst + offset, color);
					break;
				case 5:
					offset = 0;
					/* fall-through */
				case 6:
					src2 = getVideoPageOffset((src[0] << 8) | src[1]); src += 2;
					/* fall-through */
				case 7:
					mask = *src++;
					pafCopySrcMask(mask >> 4, dst + offset, src2 + offset);
					offset += kVideoWidth;
					pafCopySrcMask(mask & 15, dst + offset, src2 + offset);
					break;
				}
			}
		}
	}
}

void PafPlayer::decodeVideoFrameOp1(const uint8_t *src) {
	memcpy(_pageBuffers[_currentPageBuffer], src + 2, kVideoWidth * kVideoHeight);
}

void PafPlayer::decodeVideoFrameOp2(const uint8_t *src) {
	const int page = *src++;
	if (page != _currentPageBuffer) {
		memcpy(_pageBuffers[_currentPageBuffer], _pageBuffers[page], kVideoWidth * kVideoHeight);
	}
}

void PafPlayer::decodeVideoFrameOp4(const uint8_t *src) {
	uint8_t *dst = _pageBuffers[_currentPageBuffer];
	src += 2; // compressed size
	const uint8_t *end = dst + kVideoWidth * kVideoHeight;
	while (dst < end) {
		const int8_t code = *src++;
		int count;
		if (code < 0) {
			count = 1 - code;
			const uint8_t color = *src++;
			memset(dst, color, count);
		} else {
			count = code + 1;
			memcpy(dst, src, count);
			src += count;
		}
		dst += count;
	}
}

static void decodeAudioFrame2205(const uint8_t *src, int len, int16_t *dst, int volume) {
	static const int offset = 256 * sizeof(int16_t);
	if (volume == 128) {
		// full volume, the default: (sample * 128 + 64) >> 7 is the
		// sample itself, so no multiply, shift or clip
		for (int i = 0; i < len * 2; ++i) { // stereo
			dst[i] = (int16_t)READ_LE_UINT16(src + src[offset + i] * sizeof(int16_t));
		}
		return;
	}
	for (int i = 0; i < len * 2; ++i) { // stereo
		const int16_t sample = READ_LE_UINT16(src + src[offset + i] * sizeof(int16_t));
		// (sample * volume + 64) >> 7, the shift of a value made positive:
		// the SH-2 shifts an unsigned value by 7 in line, a signed one
		// by a libgcc call
		const int v = (int)(((uint32_t)(sample * volume + 64 + (1 << 23))) >> 7) - (1 << 16);
		dst[i] = CLIP(v, -32768, 32767);
	}
}

// The sound's blocks: _audioBufferOffsetRd and Wr are offsets in the
// file's reassembly area, as upstream's, but only the bytes between them
// are kept, from _demuxAudioFrameBlocks on: under a stride, waiting for
// the rest of it, and the block just read after them.
uint8_t *PafPlayer::audioBlockPtr(uint32_t offset) {
	// copy should be sequential
	if (offset != _audioBufferOffsetWr) {
		warning("Unexpected offset 0x%x wr 0x%x rd 0x%x num %d", offset, _audioBufferOffsetWr, _audioBufferOffsetRd, _videoNum);
		assert(offset == 0);
		// this happens in paf #3 of Italian release, there is a flush at 0x16800 instead of 0x1f000
		_audioBufferOffsetWr = 0;
		_audioBufferOffsetRd = 0;
	}
	return _demuxAudioFrameBlocks + (_audioBufferOffsetWr - _audioBufferOffsetRd);
}

void PafPlayer::decodeAudioFrame(uint32_t offset, uint32_t size) {
	assert(size == _pafHdr.readBufferSize);
	const uint8_t *src = _demuxAudioFrameBlocks;

	_audioBufferOffsetWr = offset + size;

	const int count = (_audioBufferOffsetWr - _audioBufferOffsetRd) / kAudioStrideSize;
	if (count != 0) {
		PafAudioQueue *sq = (PafAudioQueue *)malloc(sizeof(PafAudioQueue));
		if (sq) {
			sq->offset = 0;
			sq->size = count * kAudioSamples * 2;
			sq->buffer = (int16_t *)malloc(sq->size * sizeof(int16_t));
			if (sq->buffer) {
				for (int i = 0; i < count; ++i) {
					decodeAudioFrame2205(src + i * kAudioStrideSize, kAudioSamples, sq->buffer + i * kAudioSamples * 2, _volume);
				}
			}
			sq->next = 0;

			g_system->lockAudio();
			if (_audioQueueTail) {
				_audioQueueTail->next = sq;
			} else {
				assert(!_audioQueue);
				_audioQueue = sq;
			}
			_audioQueueTail = sq;
			g_system->unlockAudio();
		}

		_audioBufferOffsetRd += count * kAudioStrideSize;
		// what is left of a stride to the buffer's start
		memmove(_demuxAudioFrameBlocks, _demuxAudioFrameBlocks + count * kAudioStrideSize, _audioBufferOffsetWr - _audioBufferOffsetRd);
	}
	if (_audioBufferOffsetWr == _flushAudioSize) {
		_audioBufferOffsetWr = 0;
		_audioBufferOffsetRd = 0;
	}
}

void PafPlayer::mix(int16_t *buf, int samples) {
	while (_audioQueue && samples > 0) {
		assert(_audioQueue->size != 0);
		const int count = MIN(samples, _audioQueue->size - _audioQueue->offset);
		memcpy(buf, _audioQueue->buffer + _audioQueue->offset, count * sizeof(int16_t));
		buf += count;
		_audioQueue->offset += count;
		if (_audioQueue->offset >= _audioQueue->size) {
			assert(_audioQueue->offset == _audioQueue->size);
			PafAudioQueue *next = _audioQueue->next;
			free(_audioQueue->buffer);
			free(_audioQueue);
			_audioQueue = next;
		}
		samples -= count;
	}
	if (!_audioQueue) {
		_audioQueueTail = 0;
	}
	if (samples > 0) {
		debug(kDebug_PAF, "audioQueue underrun %d", samples);
	}
}

static void mixAudio(void *userdata, int16_t *buf, int len) {
	((PafPlayer *)userdata)->mix(buf, len);
}

void PafPlayer::mainLoop() {
	_file.seek(_videoOffset + _pafHdr.startOffset, SEEK_SET);
	for (int i = 0; i < 4; ++i) {
		memset(_pageBuffers[i], 0, kPageBufferSize);
	}
	memset(_paletteBuffer, 0, sizeof(_paletteBuffer));
	_paletteChanged = true;
	_currentPageBuffer = 0;
	int currentFrameBlock = 0;

	AudioCallback prevAudioCb;
	if (_demuxAudioFrameBlocks) {
		AudioCallback audioCb;
		audioCb.proc = mixAudio;
		audioCb.userdata = this;
		prevAudioCb = g_system->setAudioCallback(audioCb);
	}

	// keep original frame rate for audio
	const uint32_t frameMs = (_demuxAudioFrameBlocks != 0) ? _pafHdr.frameDuration : (_pafHdr.frameDuration * _frameMs / kFrameDuration);
	uint32_t frameTime = g_system->getTimeStamp() + frameMs;

	// any fresh press of a mapped key or button skips (system.h);
	// presses before the cutscene began do not count
	g_system->inp.freshPress = false;

	uint32_t blocksCountForFrame = _pafHdr.preloadFrameBlocksCount;
	for (int i = 0; i < (int)_pafHdr.framesCount; ++i) {
		// read buffering blocks
		blocksCountForFrame += _pafHdr.frameBlocksCountTable[i];
		while (blocksCountForFrame != 0) {
			// each block read straight to its place, not read and copied
			const uint32_t dstOffset = _pafHdr.frameBlocksOffsetTable[currentFrameBlock] & ~(1 << 31);
			if (_pafHdr.frameBlocksOffsetTable[currentFrameBlock] & (1 << 31)) {
				assert(dstOffset + _pafHdr.readBufferSize <= _pafHdr.maxAudioFrameBlocksCount * _pafHdr.readBufferSize);
				_file.read(audioBlockPtr(dstOffset), _pafHdr.readBufferSize);
				decodeAudioFrame(dstOffset, _pafHdr.readBufferSize);
			} else {
				assert(dstOffset + _pafHdr.readBufferSize <= _pafHdr.maxVideoFrameBlocksCount * _pafHdr.readBufferSize);
				_file.read(_demuxVideoFrameBlocks + dstOffset, _pafHdr.readBufferSize);
			}
			++currentFrameBlock;
			--blocksCountForFrame;
		}
		// decode video data
		decodeVideoFrame(_demuxVideoFrameBlocks + _pafHdr.framesOffsetTable[i]);

		if (_pafCb.frameProc) {
			_pafCb.frameProc(_pafCb.userdata, i, _pageBuffers[_currentPageBuffer]);
		} else {
			g_system->copyRect(0, 0, kVideoWidth, kVideoHeight, _pageBuffers[_currentPageBuffer], kVideoWidth);
		}
		if (_paletteChanged) {
			_paletteChanged = false;
			g_system->setPalette(_paletteBuffer, 256, 6);
		}
		g_system->updateScreen(false);
		g_system->processEvents();
		if (g_system->inp.quit || g_system->inp.keyPressed(SYS_INP_ESC)) {
			break;
		}
		if (g_system->inp.freshPress) {
			g_system->inp.freshPress = false;
			break;
		}

		const int delay = MAX<int>(10, frameTime - g_system->getTimeStamp());
		g_system->sleep(delay);
		frameTime = g_system->getTimeStamp() + frameMs;

		// set next decoding video page
		++_currentPageBuffer;
		_currentPageBuffer &= 3;
	}

	if (_pafCb.endProc) {
		_pafCb.endProc(_pafCb.userdata);
	}

	// restore audio callback
	if (_demuxAudioFrameBlocks) {
		g_system->setAudioCallback(prevAudioCb);
	}

	unload();
}

void PafPlayer::setCallback(const PafCallback *pafCb) {
	if (pafCb) {
		_pafCb = *pafCb;
	} else {
		memset(&_pafCb, 0, sizeof(_pafCb));
	}
}
