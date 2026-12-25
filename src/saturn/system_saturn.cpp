/*
 * The engine's System on the Saturn, and what the C library and the
 * C++ runtime need beneath it (docs/saturn_engine.txt).
 *
 * The engine draws each frame into 8-bit buffers and hands them over
 * with copyRect(), which writes them into the VDP2 bitmap that is not
 * shown (sat_hw.cpp); updateScreen() sends the palette and shows it.
 * Video RAM holds both frames, so none is kept in work RAM. The pad
 * is read once a frame. Time is the SH-2's free-running timer at its
 * clock / 128, extended to 32 bits as it is read: the engine paces its
 * 80 ms frames by it. Sound is mixed one frame a game frame, as the PC
 * build does (rec_frame()), and played by the SCSP (sat_scsp.cpp).
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "game.h"
#include "system.h"
#include "util.h"
#include "video.h"
#include "rec_format.h"
#include "sat_cd.h"
extern int g_satSaveFailed;
#include "sat_font.h"
#include "sat_hw.h"
#include "sat_log.h"
#include "sat_menu.h"
#include "sat_scsp.h"
#include "sat_status.h"

// The log ------------------------------------------------------------------

extern "C" {
char g_satLog[kSatLogSize];
uint32_t g_satLogPos;
}

void satLogWrite(const char *s, int len) {
	for (int i = 0; i < len; ++i) {
		g_satLog[g_satLogPos++ % kSatLogSize] = s[i];
	}
}

void satLogf(const char *fmt, ...) {
	char buf[256];
	va_list va;
	va_start(va, fmt);
	const int n = vsnprintf(buf, sizeof(buf), fmt, va);
	va_end(va);
	satLogWrite(buf, (n < (int)sizeof(buf)) ? n : (int)sizeof(buf) - 1);
}

// The C library's system calls (newlib; the rest are libnosys's) ----------

extern "C" {

/* stdout and stderr go to the log */
int _write(int fd, const char *buf, int len) {
	if (fd == 1 || fd == 2) {
		satLogWrite(buf, len);
		return len;
	}
	errno = EBADF;
	return -1;
}

/* newlib's own allocations - a FILE and its lock, vsnprintf's work - come
   from this, not the memory box: they are the library's, not the game's */
extern char __lib_heap_start[], __lib_heap_end[];
static char *_libBrk = __lib_heap_start;

void *_sbrk(ptrdiff_t incr) {
	if (_libBrk + incr > __lib_heap_end) {
		satLogf("_sbrk: the C library's heap is full\n");
		errno = ENOMEM;
		return (void *)-1;
	}
	char *p = _libBrk;
	_libBrk += incr;
	return p;
}

int _fstat(int, struct stat *st) {
	st->st_mode = S_IFCHR;	/* unbuffered-friendly: a character device */
	return 0;
}

int _isatty(int fd) {
	return fd <= 2;
}

void __cxa_pure_virtual() {
	System_fatalError("pure virtual call");
}

}

// The C++ runtime: plain allocation, no exceptions --------------------------

void *operator new(size_t size) { return malloc(size); }
void *operator new[](size_t size) { return malloc(size); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }

// The memory box's pools (arena.h, docs/arena.txt) -------------------------

extern "C" char __heap_start[], __heap_end[];

void *arena_platformReserve(int num, uint32_t size, uint32_t) {
	switch (num) {
	case kArenaHigh: {
		/* after the program, below the stack (hode_sat_game.ld) */
		char *p = (char *)(((uintptr_t)__heap_start + 15) & ~(uintptr_t)15);
		if (p + size > __heap_end) {
			satLogf("arena: high pool %u KB does not fit: %u KB"
			        " between the program and the stack\n",
			        (unsigned)(size / 1024),
			        (unsigned)((__heap_end - p) / 1024));
			return 0;
		}
		return p;
	}
	case kArenaLow:
		return (void *)0x00200000;	/* low work RAM, cached */
	case kArenaCart:
		/* the 4 MB RAM cartridge, through the cache; a write-through
		   cache, and nothing else writes it. satMain() has checked it
		   is there, and stopped if not (satCartProblem()) */
		if (size > 0x400000 || satCartProblem()) {
			satLogf("arena: no 4 MB RAM cartridge\n");
			return 0;
		}
		return (void *)0x02400000;
	}
	return 0;
}

extern Game *g_satGame;

// The System -----------------------------------------------------------------

struct System_Saturn : System {
	static const int kW = 256, kH = 192;
	/* where the engine's frame sits in the VDP2 bitmap: centred on the
	   320x224 screen */
	static const int kX = (kSatScreenW - kW) / 2, kY = (kSatScreenH - kH) / 2;

	uint8_t _pal[256 * 3];
	bool _palDirty;
	int _shakeDx, _shakeDy;
	uint16_t _lastPad;
	AudioCallback _audio;

	virtual void init(const char *, int w, int h, bool, bool, bool) {
		if (w != kW || h != kH) {
			satLogf("system: a %dx%d screen, not %dx%d\n", w, h, kW, kH);
		}
		memset(_pal, 0, sizeof(_pal));
		_palDirty = true;
		_picture = false;
		_pictureShown = false;
		_back = 1;	/* page 0 is shown (satVideoInit) */
		_flipPending = false;
		_fillPending = false;
		satSetDrawPage(_back);
		_backStale = true;
	}
	virtual void destroy() {}
	virtual void setScaler(const char *, int) {}
	virtual void setGamma(float) {}
	virtual void setPalette(const uint8_t *pal, int n, int depth) {
		/* as the PC build: a component of depth bits scaled to 8 */
		const int shift = 8 - depth;
		for (int i = 0; i < n * 3; ++i) {
			int c = pal[i];
			if (shift != 0) {
				c = (c << shift) | (c >> (depth - shift));
			}
			_pal[i] = (uint8_t)c;
		}
		_palDirty = true;
	}
	virtual void clearPalette() {
		memset(_pal, 0, sizeof(_pal));
		_palDirty = true;
	}
	/* The engine's back buffer is VRAM page _back, while page 1 - _back
	   is shown: the engine clears its back buffer right after a frame is
	   shown (Video::clearBackBuffer), which on the screen would blank it.
	   After a flip the back page holds the frame before the last; most
	   frames are drawn whole, and a partial update first copies the
	   shown frame across, so the back page is what the PC's off-screen
	   buffer would hold. */
	int _back;
	bool _backStale;
	/*
	 * The palette, the scroll and the page change in the vertical blank,
	 * so the whole of the next frame shows them. Changed while the
	 * screen is drawn, the lines above take the old page, which the
	 * engine clears to black right after (Video::clearBackBuffer): a
	 * black band down to wherever the beam was, now and then.
	 *
	 * So updateScreen() only makes the flip pending, and it is done in
	 * the next vertical blank: in sleep(), which waits out the rest of
	 * the 80 ms frame anyway, or before anything is drawn into the page
	 * still shown. The engine's clear right after is a fill of the whole
	 * screen, which the next frame's copy of the whole screen replaces:
	 * it is held back (_fillPending) and only done if something partial
	 * is drawn first.
	 */
	bool _flipPending;
	int _flipScrollX, _flipScrollY;
	bool _fillPending;
	uint8_t _fillColor;
	void flip() {
		const uint32_t t0 = satTicks();
		satWaitVblankIn();
		g_satStatus.vsyncWaitUs = satTicksToUs(satTicks() - t0);
		if (_palDirty) {
			satSetPalette(_pal, 0, 256);
			_palDirty = false;
		}
		satSetScroll(_flipScrollX, _flipScrollY);
		satShowPage(1 - _back);
		_flipPending = false;
		_pictureShown = false;
	}
	static bool whole(int x, int y, int w, int h) {
		return x == 0 && y == 0 && w == kW && h == kH;
	}
	/* Before drawing into the back page: the page must not be shown,
	   and must hold what the PC's off-screen buffer would */
	void beginDraw(int x, int y, int w, int h) {
		if (_flipPending) {
			flip();
		}
		if (whole(x, y, w, h)) {
			_fillPending = false;
			_backStale = false;
			return;
		}
		if (_fillPending) {
			satFillRect(kX, kY, kW, kH, _fillColor);
			_fillPending = false;
		} else if (_backStale) {
			satCopyPage(1 - _back, _back, kX, kY, kW, kH);
		}
		_backStale = false;
	}
	virtual void copyRect(int x, int y, int w, int h,
	                      const uint8_t *buf, int pitch) {
		beginDraw(x, y, w, h);
		satCopyRect(buf, pitch, kX + x, kY + y, w, h);
	}
	virtual void copyYuv(int, int, const uint8_t *, int,
	                     const uint8_t *, int, const uint8_t *, int) {}
	virtual void fillRect(int x, int y, int w, int h, uint8_t color) {
		if (whole(x, y, w, h)) {
			_fillPending = true;
			_fillColor = color;
			_backStale = false;
			return;
		}
		beginDraw(x, y, w, h);
		satFillRect(kX + x, kY + y, w, h, color);
	}
	virtual void copyRectWidescreen(int, int, const uint8_t *,
	                                const uint8_t *) {}
	virtual void shakeScreen(int dx, int dy) {
		_shakeDx = dx;
		_shakeDy = dy;
	}
	virtual void updateScreen(bool) {
		if (_flipPending) {
			flip();		/* two frames shown with no sleep between */
		}
		if (_fillPending) {
			/* shown as filled: nothing was drawn over it */
			satFillRect(kX, kY, kW, kH, _fillColor);
			_fillPending = false;
		}
		/* a shake moves NBG0 */
		_flipScrollX = -_shakeDx;
		_flipScrollY = -_shakeDy;
		_shakeDx = _shakeDy = 0;
		_flipPending = true;
		_back = 1 - _back;
		satSetDrawPage(_back);
		_backStale = true;
	}
	virtual void processEvents() {
		/* A run, B jump, C shoot, Start the exit menu (Esc on the PC);
		   X the pause menu, below */
		static const struct { uint16_t pad; uint8_t sys; } kMap[] = {
			{ kSatPadUp, SYS_INP_UP }, { kSatPadRight, SYS_INP_RIGHT },
			{ kSatPadDown, SYS_INP_DOWN }, { kSatPadLeft, SYS_INP_LEFT },
			{ kSatPadA, SYS_INP_RUN }, { kSatPadB, SYS_INP_JUMP },
			{ kSatPadC, SYS_INP_SHOOT }, { kSatPadStart, SYS_INP_ESC },
		};
		uint16_t buttons = satReadPad();
		const uint16_t pressed = buttons & ~_lastPad;	/* fresh, this frame */
		_lastPad = buttons;
		/* X in a level, not a replay, opens the pause menu (sat_menu.cpp),
		   the game stopped meanwhile. The buttons held when it closes are
		   not the game's until let go: the B that closed it is no jump */
		if ((pressed & kSatPadX) && g_satGame &&
		    g_satStatus.phase == kSatPhaseLevel && g_satStatus.replay != 1) {
			if (_flipPending) {
				flip();
			}
			satMenuRun(g_satGame);
			satSetDrawPage(_back);
			_palDirty = true;
			_backStale = true;
			buttons = satReadPad();
			_lastPad = buttons;
			_ignore = buttons;
			_lastWake = satTicks();	/* the pause is no frame's work */
		}
		/* a save the backup RAM had no room for: said once a boot */
		if (g_satSaveFailed == 1) {
			g_satSaveFailed = 2;
			showMessage("SAVE FAILED: BACKUP RAM FULL");
		}
		_ignore &= buttons;
		buttons &= ~_ignore;
		inp.prevMask = inp.mask;
		inp.mask = 0;
		for (unsigned i = 0; i < ARRAYSIZE(kMap); ++i) {
			if (buttons & kMap[i].pad) {
				inp.mask |= kMap[i].sys;
			}
		}
		if (inp.mask & ~inp.prevMask) {
			inp.freshPress = true;
		}
		pad = inp;
	}
	/* The game sleeps once a frame, after its work: the time since the
	   last sleep ended is the frame's work (g_satStatus) */
	uint32_t _lastWake;
	uint16_t _ignore;	/* held over the pause menu's close */
	uint32_t _audioMs;	/* the last sound tick out of a level */
	/* One 80 ms tick of the game's sound: its scripts run and the SCSP
	   plays the queue (satVoices). The mixer writes nothing to the buffer
	   it is given, so the buffer is VDP2 RAM no frame shows - page 0's
	   rows 224 to 255, 16 KB, 7 needed - not 7 KB of high work RAM
	   (docs/saturn_engine.txt 2). A cutscene's sound, which is written,
	   takes all 16 KB */
	void soundTick() {
		int16_t *const frame = (int16_t *)(0x25E00000u + 224 * kSatBitmapW);
		if (!_audio.proc) {
			return;
		}
		if (satScspStreaming()) {
			/* a cutscene's: its samples, a half of the SCSP's ring
			   each time one is free, paced by the chip and not by the
			   tick (sat_scsp.cpp); silence where it has none yet
			   (PafPlayer::mix() leaves the rest of the buffer). The
			   buffer's 16 KB is a half's 4096 stereo frames */
			while (satScspStreamWant()) {
				memset(frame, 0, kSatStreamHalf * 2 * sizeof(int16_t));
				_audio.proc(_audio.userdata, frame, kSatStreamHalf * 2);
				satScspStreamWrite(frame);
			}
			return;
		}
		_audio.proc(_audio.userdata, frame, 1764 * 2);
	}
	virtual void sleep(int duration) {
		const uint32_t now = satTicks();
		/* a cutscene played by sat_build.py --cutscene: its frame ends
		   here, as a level's at rec_frame(), and its work - the CD reads,
		   the decoding, the copy - goes to the frame log as a level's */
		if (g_satStatus.phase == kSatPhaseCutscene) {
			++g_satStatus.frames;
			g_satStatus.cdSectors = g_satCdStats.sectors;
			g_satStatus.cdMs = satTicksToUs(g_satCdStats.ticks) / 1000;
		}
		/* a cutscene played by the game: its frames timed apart, not as
		   the level frame it plays in (cutsceneEnd()) */
		if (g_satStatus.phase != kSatPhaseCutscene && satScspStreaming()) {
			const uint32_t us = satTicksToUs(now - _lastWake);
			if (_cutFrames == 0) {
				_cutFirstUs = us;
			} else if (us > _cutWorstUs) {
				_cutWorstUs = us;
			}
			++_cutFrames;
		} else if (g_satStatus.phase == kSatPhaseLevel ||
		    g_satStatus.phase == kSatPhaseCutscene) {
			const uint32_t us = satTicksToUs(now - _lastWake);
			g_satStatus.workUs = us;
			if (us > g_satStatus.maxWorkUs) {
				g_satStatus.maxWorkUs = us;
			}
			g_satStatus.sumWorkMs += us / 1000;
			const uint32_t f = g_satStatus.frames - 1;
			if (f < kSatFrameLogSize) {
				const uint32_t ms = us / 1000;
				SAT_VRAM_FRAMELOG[f] = (uint8_t)(ms >= 255 ? 255 : ms);
			}
		}
		const uint32_t end = getTimeStamp() + duration;
		/* Outside a level - the title and its menus - nothing ticks the
		   sound (rec_frame() does it once a level frame), so the wait
		   does: one 80 ms tick for each 80 ms gone, the tick a level frame
		   gets; the menu's sounds play so. After a long stretch with no
		   wait - a load - it starts over rather than catch up */
		/* A cutscene's sound, in a level as out of one, ticks here too:
		   rec_frame() does not run while it plays */
		if ((g_satStatus.phase != kSatPhaseLevel || satScspStreaming()) &&
		    _audio.proc) {
			const uint32_t ms = getTimeStamp();
			if (_audioMs == 0 || ms - _audioMs > 1000) {
				_audioMs = ms;
			}
			while (ms - _audioMs >= 80) {
				_audioMs += 80;
				soundTick();
			}
		} else {
			_audioMs = 0;
		}
		/* the frame just drawn is shown at the next vertical blank, in
		   time the frame waits out anyway (updateScreen()) */
		if (_flipPending) {
			flip();
		}
		/* the rest of the wait reads ahead what the game hinted it will
		   read soon (sat_cd.h satCdPump()), stopping 2 ms short; not in
		   a cutscene, which reads HOD.PAF as the drive streams it: the
		   level's screens, elsewhere on the disc, would seek it away and
		   back each frame, and the cutscene stall */
		const int32_t left = (int32_t)(end - getTimeStamp()) - 2;
		if (left > 0 && !satScspStreaming()) {
			const uint64_t ticks = (uint64_t)left * satTickHz() / 1000u;
			satCdPump(satTicks() + (uint32_t)ticks);
		}
		while ((int32_t)(end - getTimeStamp()) > 0) {
		}
		_lastWake = satTicks();
		_wakeSectors = g_satCdStats.sectors;
		_wakeCdTicks = g_satCdStats.ticks;
		_wakePlays = g_satCdStats.plays;
	}
	virtual uint32_t getTimeStamp() {
		return (uint32_t)(((uint64_t)satTicks() * 1000u) / satTickHz());
	}
	/* A line in a black band on the page shown, for 2 s, the game held */
	void showMessage(const char *text) {
		if (_flipPending) {
			flip();
		}
		static const uint8_t kBlack[] = { 0, 0, 0 };
		static const uint8_t kWhite[] = { 255, 255, 255 };
		satSetPalette(kBlack, 0, 1);
		satSetPalette(kWhite, 255, 1);
		satSetDrawPage(satShownPage());
		const int w = (int)strlen(text) * kSatFontW;
		satFillRect((kSatScreenW - w) / 2 - 4, 100, w + 8, 16, 0);
		satDrawText((kSatScreenW - w) / 2, 104, text, 255, 0);
		satSetDrawPage(_back);
		_pictureShown = false;	/* drawn over, and its palette changed */
		for (int i = 0; i < 120; ++i) {
			satWaitVblankIn();
			(void)satTicks();
		}
		_palDirty = true;
		_backStale = true;
		_lastWake = satTicks();
		satLogf("%s\n", text);
	}
	/* The loading picture, SETUP.DAT's PLEASE WAIT LOADING, decoded once
	   into video RAM (SAT_VRAM_PICTURE) by setLoadingPicture(), and its
	   palette; _pictureShown while it is on the page shown, until the
	   next flip */
	bool _picture;
	bool _pictureShown;
	uint8_t _picturePal[256 * 3];
	/* the picture's rows 138 to 191 are black: the line goes in them */
	static const int kPictureLineY = 160;
	/* an entry the picture leaves unused, white for the line */
	static const int kPictureWhite = 254;
	void setLoadingPicture(Resource *res) {
		uint8_t pal[256 * 3];
		if (!res->loadDatLoadingImage(SAT_VRAM_PICTURE, pal)) {
			return;
		}
		/* 6-bit components, scaled to 8 as setPalette() does */
		for (int i = 0; i < 256 * 3; ++i) {
			_picturePal[i] = (uint8_t)((pal[i] << 2) | (pal[i] >> 4));
		}
		memset(_picturePal + kPictureWhite * 3, 255, 3);
		_picture = true;
		_pictureShown = false;
	}
	/* The game waits on loading: the loading screen on the page shown,
	   at once, over whatever was there - the picture with the line below
	   it, or before the picture is decoded satDrawLoading() - and the
	   game's palette comes back with its next frame */
	virtual void showLoading(const char *what, int percent) {
		/* a wait's start and end in the log, with the time */
		if (percent <= 0 || percent == 100) {
			satLogf("loading %s %d%% at %u ms\n", what ? what : "-",
			        percent, (unsigned)(satTicksToUs(satTicks()) / 1000));
		}
		if (_flipPending) {
			flip();
		}
		satSetDrawPage(satShownPage());
		if (!_picture) {
			satDrawLoading(what, percent);
		} else {
			if (!_pictureShown) {
				/* entry 0 is black in the picture's palette, as the
				   border needs */
				satSetPalette(_picturePal, 0, 256);
				satFillRect(0, 0, kSatScreenW, kSatScreenH, 0);
				satCopyRect(SAT_VRAM_PICTURE, kW, kX, kY, kW, kH);
				_pictureShown = true;
			}
			/* the line's strip cleared: the last line may be longer */
			satFillRect(kX, kY + kPictureLineY, kW, kSatFontH, 0);
			satDrawLoadingLine(kY + kPictureLineY, what, percent,
			                   kPictureWhite, 0);
		}
		satSetDrawPage(_back);
		_palDirty = true;
		_backStale = true;
	}
	virtual void startAudio(AudioCallback callback) {
		_audio = callback;
		_gameAudio = callback;
	}
	virtual void stopAudio() {
		_audio.proc = 0;
	}
	virtual void lockAudio() {}
	virtual void unlockAudio() {}
	/* The game's own sound, the mixer whose queue the SCSP plays; any
	   other callback is a cutscene's (PafPlayer::mainLoop()), whose
	   sound is samples, streamed to the SCSP (sat_scsp.h) from its
	   setting until the game's is set back */
	AudioCallback _gameAudio;
	virtual AudioCallback setAudioCallback(AudioCallback callback) {
		const AudioCallback prev = _audio;
		_audio = callback;
		if (callback.proc && callback.proc != _gameAudio.proc) {
			cutsceneStart();
			satScspStreamStart();
			_audioMs = 0;	/* its ticks from now */
		} else {
			if (satScspStreaming()) {
				cutsceneEnd();
			}
			satScspStreamStop();
		}
		return prev;
	}
	/* A cutscene's wait and frames, in the log at its end: the lead, from
	   the level's last frame to its sound's start - the rest of that
	   frame, then PafPlayer::load(), its header's seek and read - and
	   the first frame, which reads the blocks the file has ahead of it
	   (PafHeader::preloadFrameBlocksCount); the two are the wait from
	   the level to the cutscene's first picture */
	uint32_t _cutStart, _cutLeadUs, _cutFirstUs, _cutWorstUs, _cutFrames;
	uint32_t _cutSectors, _cutCdTicks, _cutPlays;
	uint32_t _wakeSectors, _wakeCdTicks, _wakePlays;
	void cutsceneStart() {
		const uint32_t now = satTicks();
		_cutStart = now;
		_cutLeadUs = satTicksToUs(now - _lastWake);
		_cutSectors = g_satCdStats.sectors - _wakeSectors;
		_cutCdTicks = g_satCdStats.ticks - _wakeCdTicks;
		_cutPlays = g_satCdStats.plays - _wakePlays;
		_cutFirstUs = _cutWorstUs = _cutFrames = 0;
		_lastWake = now;	/* the first frame's work from here */
	}
	void cutsceneEnd() {
		/* sat_build.py --cutscene logs its own (sat_main.cpp) */
		if (g_satStatus.phase == kSatPhaseCutscene) {
			return;
		}
		satLogf("cutscene at frame %u: lead %u ms (%u sectors, %u ms,"
		        " %u seeks), first frame %u ms, then %u frames in %u ms,"
		        " worst %u ms\n", (unsigned)g_satStatus.frames,
		        (unsigned)(_cutLeadUs / 1000), (unsigned)_cutSectors,
		        (unsigned)(satTicksToUs(_cutCdTicks) / 1000),
		        (unsigned)_cutPlays, (unsigned)(_cutFirstUs / 1000),
		        (unsigned)(_cutFrames ? _cutFrames - 1 : 0),
		        (unsigned)(satTicksToUs(satTicks() - _cutStart) / 1000),
		        (unsigned)(_cutWorstUs / 1000));
	}
};

Game *g_satGame;	/* set by satMain(), for the test buttons */

static System_Saturn _system;
System *const g_system = &_system;

/* satMain(), once SETUP.DAT is read: loading screens show its picture */
void satSetLoadingPicture(Resource *res) {
	_system.setLoadingPicture(res);
}

void System_earlyInit() {}

void System_printLog(FILE *, const char *s) {
	satLogWrite(s, strlen(s));
	satLogWrite("\n", 1);
}

void System_fatalError(const char *s) {
	satLogf("FATAL: %s\n", s);
	extern void satHalt(const char *why);
	satHalt(s);
}

bool System_hasCommandLine() {
	return false;
}

// Sound ------------------------------------------------------------------

/* The mixer's queue each tick (Mixer::_voices): the sounds playing, which
   the SCSP's voices play (sat_scsp.cpp). The PC sums it in software,
   three quarters of a busy frame's work on the SH-2
   (docs/saturn_engine.txt 8). */
void satVoices(void *, const MixerChannel *channels, int count) {
	g_satStatus.voices = count;
	if ((uint32_t)count > g_satStatus.voicesMax) {
		g_satStatus.voicesMax = count;
	}
	satScspFrame(channels, count);
	g_satStatus.scspMisses = g_satScspStats.misses;
	g_satStatus.scspResidentKb = g_satScspStats.residentKb;
	g_satStatus.scspUploadKb = g_satScspStats.uploadKb;
	g_satStatus.scspUploadUsMax = g_satScspStats.uploadUsMax;
}

// The recording hooks (rec_format.h) -------------------------------------

/* Every level mixes one frame of sound per game frame, from an empty
   buffer and the mixer's tick phase at 0, as the PC build does
   (src/win32/rec_pc.cpp): the sound scripts draw on the game's random
   generator, so the game plays the same. The mix is not played yet. */
/* The checkpoint the run last saved at: a new one reached saves, so a
   console switched off keeps it (docs/saturn_engine.txt 4); -1 in a
   replay, which saves nothing */
static int _savedCheckpoint = -1;

void rec_levelStart(Game *g, int) {
	g->_snd_bufferSize = 0;
	g->_snd_bufferOffset = 0;
	g->_snd_mixTicks = 0;
	/* the level's samples are new: none of sound RAM's is theirs */
	satScspReset();
	g_satStatus.phase = kSatPhaseLevel;
	_savedCheckpoint = (g_satStatus.replay == 1) ? -1 :
	                   g->_currentLevelCheckpoint;
	g_satStatus.level = g->_currentLevel;
	g_satStatus.levelFrames = 0;
	g_satStatus.maxWorkUs = 0;
	g_satStatus.sumWorkMs = 0;
	const SatCdStats &cd = g_satCdStats;
	satLogf("level %d started; cd so far: %u sectors, %u reads,"
	        " %u seeks, %u ms\n", g->_currentLevel,
	        (unsigned)cd.sectors, (unsigned)cd.reads, (unsigned)cd.plays,
	        (unsigned)(satTicksToUs(cd.ticks) / 1000));
	_system._lastWake = satTicks();
}

void rec_frame(Game *g) {
	if (_savedCheckpoint >= 0 &&
	    g->_currentLevelCheckpoint != _savedCheckpoint) {
		_savedCheckpoint = g->_currentLevelCheckpoint;
		g->saveSetupCfg();
		satLogf("saved at checkpoint %d\n", _savedCheckpoint);
	}
	_system.soundTick();
	SatGameStatus &rs = g_satStatus;
	if (rs.replay == 1) {
		/* the same checksum, at the same point, as hode_pc recorded */
		const uint32_t n = rs.replayFrames++;
		if (n < rs.replayChecked) {
			if (recChecksum(g) != SAT_VRAM_CHECKSUMS[n]) {
				if (rs.replayMismatches++ == 0) {
					rs.replayFirstMismatch = n;
					satLogf("replay: frame %u differs from the PC's\n",
					        (unsigned)n);
				}
			}
		}
		/* the recording's last frame: the run ends after this one */
		if (g->_res->_demOffset >= g->_res->_dem.keyMaskLen) {
			g_system->inp.quit = true;
		}
	}
	++g_satStatus.frames;
	++g_satStatus.levelFrames;
	g_satStatus.pad = _system._lastPad;
	g_satStatus.cdSectors = g_satCdStats.sectors;
	g_satStatus.cdMs = satTicksToUs(g_satCdStats.ticks) / 1000;
	g_satStatus.cdPrefetched = g_satCdStats.prefetched;
	g_satStatus.cdCacheHits = g_satCdStats.cacheHits;
	ArenaStats st;
	arena_stats(&st);
	g_satStatus.boxUsedKb = st.boxUsed / 1024;
	g_satStatus.boxPeakKb = st.boxPeak / 1024;
}

void rec_levelEnd(Game *) {
	/* the samples are about to be freed */
	satScspReset();
	const SatGameStatus &st = g_satStatus;
	satLogf("level ended: %u frames, work mean %u ms, most %u ms\n",
	        (unsigned)st.levelFrames,
	        (unsigned)(st.levelFrames ? st.sumWorkMs / st.levelFrames : 0),
	        (unsigned)(st.maxWorkUs / 1000));
}
