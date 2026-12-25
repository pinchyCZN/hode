/*
 * Headless System for hode_mon.
 *
 * No window, no audio device, no input. Time is virtual: sleep()
 * advances the clock instead of waiting, so a run is as fast as the
 * host allows and the same arguments give the same run. Over a sleep
 * the audio callback is pulled for exactly that much 22050 Hz stereo,
 * so sound decoding and SSS loading still happen; the samples are
 * discarded. The last 256x192 frame and palette are kept for
 * mon_writeFrameBmp().
 */

#include "mon.h"
#include "system.h"
#include "util.h"

static const int kAudioHz = 22050;
static const int kW = 256;
static const int kH = 192;

struct System_Mon : System {
	uint32_t _clockMs;
	uint32_t _frames;
	uint32_t _frameLimit;
	uint32_t _audioFrac;	/* sub-sample remainder, in 1/1000 samples */
	AudioCallback _audioCb;
	bool _audioRunning;
	void (*_frameHook)(void *);
	void *_frameHookData;
	uint8_t _fb[kW * kH];
	uint8_t _pal[256 * 3];

	System_Mon();
	virtual ~System_Mon() {}

	virtual void init(const char *title, int w, int h, bool fullscreen, bool widescreen, bool yuv) {}
	virtual void destroy() {}
	virtual void setScaler(const char *name, int multiplier) {}
	virtual void setGamma(float gamma) {}
	virtual void setPalette(const uint8_t *pal, int n, int depth);
	virtual void clearPalette();
	virtual void copyRect(int x, int y, int w, int h, const uint8_t *buf, int pitch);
	virtual void copyYuv(int w, int h, const uint8_t *y, int ypitch, const uint8_t *u, int upitch, const uint8_t *v, int vpitch) {}
	virtual void fillRect(int x, int y, int w, int h, uint8_t color);
	virtual void copyRectWidescreen(int w, int h, const uint8_t *buf, const uint8_t *pal) {}
	virtual void shakeScreen(int dx, int dy) {}
	virtual void updateScreen(bool drawWidescreen) {}
	virtual void processEvents();
	virtual void sleep(int duration);
	virtual uint32_t getTimeStamp() { return _clockMs; }
	virtual void startAudio(AudioCallback callback);
	virtual void stopAudio() { _audioRunning = false; }
	virtual void lockAudio() {}
	virtual void unlockAudio() {}
	virtual AudioCallback setAudioCallback(AudioCallback callback);

	void pullAudio(int ms);
};

static System_Mon system_mon;
System *const g_system = &system_mon;

System_Mon::System_Mon()
	: _clockMs(0), _frames(0), _frameLimit(0), _audioFrac(0),
	  _audioRunning(false), _frameHook(0), _frameHookData(0) {
	memset(&inp, 0, sizeof(inp));
	memset(&pad, 0, sizeof(pad));
	memset(&_audioCb, 0, sizeof(_audioCb));
	memset(_fb, 0, sizeof(_fb));
	memset(_pal, 0, sizeof(_pal));
}

void System_Mon::setPalette(const uint8_t *pal, int n, int depth) {
	assert(n <= 256 && depth <= 8);
	const int shift = 8 - depth;
	for (int i = 0; i < n * 3; ++i) {
		int c = pal[i];
		if (shift != 0) {
			c = (c << shift) | (c >> (depth - shift));
		}
		_pal[i] = (uint8_t)c;
	}
}

void System_Mon::clearPalette() {
	memset(_pal, 0, sizeof(_pal));
}

void System_Mon::copyRect(int x, int y, int w, int h, const uint8_t *buf, int pitch) {
	for (int j = 0; j < h; ++j) {
		if (y + j < 0 || y + j >= kH) {
			continue;
		}
		for (int i = 0; i < w; ++i) {
			if (x + i >= 0 && x + i < kW) {
				_fb[(y + j) * kW + x + i] = buf[j * pitch + i];
			}
		}
	}
}

void System_Mon::fillRect(int x, int y, int w, int h, uint8_t color) {
	for (int j = y; j < y + h; ++j) {
		for (int i = x; i < x + w; ++i) {
			if (i >= 0 && i < kW && j >= 0 && j < kH) {
				_fb[j * kW + i] = color;
			}
		}
	}
}

void System_Mon::processEvents() {
	inp.prevMask = inp.mask;
	inp.mask = 0;
	++_frames;
	if (_frameHook) {
		_frameHook(_frameHookData);
	}
	if (_frameLimit != 0 && _frames >= _frameLimit) {
		inp.quit = true;
	}
}

static void (*_mixHook)();

void mon_setMixHook(void (*proc)()) {
	_mixHook = proc;
}

/*
 * Frame-driven audio, during a level (rec_format.h): the game's mixer
 * advances its sound scripts once per 1764 stereo samples, one 80 ms
 * game frame, and those scripts draw on the game's random generator.
 * Mixing exactly one frame per game frame, at the same point as
 * hode_pc does, keeps the two builds' random draws in step. While the
 * game's own mixer is the callback, sleep() pulls nothing.
 */
static bool _frameAudio;
static AudioCallback _frameAudioCb;

/* --mixwav: each frame's mix, 16-bit stereo at 22050 Hz, as the PC
 * plays it - to hear, or to set beside the Saturn's (saturn_sound.txt) */
static FILE *_mixWav;
static uint32_t _mixWavSamples;

static void wavPut32(FILE *fp, uint32_t v) {
	const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
	fwrite(b, 1, 4, fp);
}

static void wavHeader(FILE *fp, uint32_t frames) {
	fseek(fp, 0, SEEK_SET);
	fwrite("RIFF", 1, 4, fp);
	wavPut32(fp, 36 + frames * 4);
	fwrite("WAVEfmt ", 1, 8, fp);
	wavPut32(fp, 16);
	wavPut32(fp, 1 | (2 << 16));
	wavPut32(fp, 22050);
	wavPut32(fp, 22050 * 4);
	wavPut32(fp, 4 | (16 << 16));
	fwrite("data", 1, 4, fp);
	wavPut32(fp, frames * 4);
}

bool mon_mixWavOpen(const char *path) {
	_mixWav = fopen(path, "wb");
	if (_mixWav) {
		wavHeader(_mixWav, 0);
	}
	return _mixWav != 0;
}

void mon_mixWavClose() {
	if (_mixWav) {
		wavHeader(_mixWav, _mixWavSamples);
		fclose(_mixWav);
		_mixWav = 0;
	}
}

void mon_frameAudioBegin() {
	_frameAudio = true;
	_frameAudioCb = system_mon._audioCb;
}

void mon_frameAudioEnd() {
	_frameAudio = false;
}

void mon_frameAudioTick() {
	if (!_frameAudio || !system_mon._audioRunning || system_mon._audioCb.proc != _frameAudioCb.proc) {
		return;
	}
	if (_mixHook) {
		_mixHook();
	}
	static int16_t buf[1764 * 2];
	memset(buf, 0, sizeof(buf));
	system_mon._audioCb.proc(system_mon._audioCb.userdata, buf, 1764 * 2);
	if (_mixWav) {
		/* little-endian, as WAV is */
		fwrite(buf, sizeof(int16_t), 1764 * 2, _mixWav);
		_mixWavSamples += 1764;
	}
}

void System_Mon::pullAudio(int ms) {
	if (!_audioRunning || !_audioCb.proc || ms <= 0) {
		return;
	}
	if (_frameAudio && _audioCb.proc == _frameAudioCb.proc) {
		return;
	}
	if (_mixHook) {
		_mixHook();
	}
	enum { kChunkFrames = 1024 };
	static int16_t buf[kChunkFrames * 2];
	const uint32_t total = (uint32_t)ms * kAudioHz + _audioFrac;
	uint32_t frames = total / 1000;
	_audioFrac = total % 1000;
	while (frames != 0) {
		const uint32_t n = frames < kChunkFrames ? frames : kChunkFrames;
		memset(buf, 0, n * 2 * sizeof(int16_t));
		_audioCb.proc(_audioCb.userdata, buf, (int)(n * 2));
		frames -= n;
	}
}

void System_Mon::sleep(int duration) {
	if (duration > 0) {
		pullAudio(duration);
		_clockMs += (uint32_t)duration;
	}
}

void System_Mon::startAudio(AudioCallback callback) {
	_audioCb = callback;
	_audioRunning = true;
}

AudioCallback System_Mon::setAudioCallback(AudioCallback callback) {
	const AudioCallback prev = _audioCb;
	_audioCb = callback;
	return prev;
}

/* Upstream's platform entry points (system.h) ------------------------ */

void System_earlyInit() {
}

void System_printLog(FILE *fp, const char *s) {
	if (fp == stderr) {
		fprintf(stderr, "WARNING: %s\n", s);
	} else {
		fprintf(fp, "%s\n", s);
	}
}

void System_fatalError(const char *s) {
	fprintf(stderr, "ERROR: %s\n", s);
	fprintf(stdout, "RESULT status=fatal frames=%u clock_ms=%u\n", system_mon._frames, system_mon._clockMs);
	fflush(stdout);
	exit(2);
}

bool System_hasCommandLine() {
	return true;
}

/* mon.h --------------------------------------------------------------- */

uint32_t mon_clockMs() {
	return system_mon._clockMs;
}

void mon_setFrameLimit(uint32_t frames) {
	system_mon._frames = 0;
	system_mon._frameLimit = frames;
}

uint32_t mon_framesRun() {
	return system_mon._frames;
}

void mon_setFrameHook(void (*proc)(void *), void *userdata) {
	system_mon._frameHook = proc;
	system_mon._frameHookData = userdata;
}

static void putLE16(FILE *fp, uint16_t v) {
	fputc(v & 255, fp);
	fputc(v >> 8, fp);
}

static void putLE32(FILE *fp, uint32_t v) {
	putLE16(fp, v & 0xFFFF);
	putLE16(fp, v >> 16);
}

bool mon_writeFrameBmp(const char *path) {
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		return false;
	}
	const uint32_t palSize = 256 * 4;
	const uint32_t dataOffset = 14 + 40 + palSize;
	fputc('B', fp);
	fputc('M', fp);
	putLE32(fp, dataOffset + kW * kH);
	putLE32(fp, 0);
	putLE32(fp, dataOffset);
	putLE32(fp, 40);
	putLE32(fp, kW);
	putLE32(fp, kH);	/* positive: rows stored bottom-up */
	putLE16(fp, 1);
	putLE16(fp, 8);
	putLE32(fp, 0);
	putLE32(fp, kW * kH);
	putLE32(fp, 2835);
	putLE32(fp, 2835);
	putLE32(fp, 256);
	putLE32(fp, 0);
	for (int i = 0; i < 256; ++i) {
		fputc(system_mon._pal[i * 3 + 2], fp);
		fputc(system_mon._pal[i * 3 + 1], fp);
		fputc(system_mon._pal[i * 3 + 0], fp);
		fputc(0, fp);
	}
	for (int y = kH - 1; y >= 0; --y) {
		fwrite(system_mon._fb + y * kW, 1, kW, fp);
	}
	fclose(fp);
	return true;
}
