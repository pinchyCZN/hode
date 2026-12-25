/*
 * Sound on the SCSP (sat_scsp.h, docs/saturn_sound.txt).
 *
 * With the 68000 stopped, the SH-2 drives the SCSP directly: 32 slots,
 * each a voice playing 8-bit PCM from sound RAM at its own pitch,
 * level and pan, summed by the chip. Each game frame the engine's mixer
 * queue (Mixer::_voices) says what plays: a sound found again at the
 * place the last frame left it keeps its voice and has its level and
 * pan set again; any other starts a voice, at its place; a voice whose
 * sound is gone is keyed off. A sample is copied into sound RAM the
 * first time it plays and stays until room is wanted, the one played
 * longest ago that nothing plays going first (residency.txt 3). A
 * stereo sample is two voices, its channels copied apart.
 *
 * Register layouts and level steps follow Sega's SCSP manual
 * (ST-077-R2), as Kronos's model of the chip (scsp.c) reads them.
 */

#include <string.h>
#include "mixer.h"
#include "sat_hw.h"
#include "sat_log.h"
#include "sat_regs.h"
#include "sat_scsp.h"

#define SCSP_RAM	((volatile uint8_t *)0x25A00000u)
#define SCSP_SLOT(n, r)	SAT_REG16(0x25B00000u + (n) * 0x20 + (r))
#define SCSP_COMMON	SAT_REG16(0x25B00400u)	/* MEM4MB, DAC18B, VER, MVOL */

enum {
	kSlots = 32,
	kRamSize = 0x80000,		/* 512 KB */
	kMaxResident = 128,
	kFramesPerTick = 1764,		/* a sound's progress each game frame */
	kMaxLea = 0xFFFF,		/* a slot's 16-bit sample count */
	/* register bits */
	kMem4mb = 1 << 9,
	kKyonex = 1 << 12,
	kKyonb = 1 << 11,
	kPcm8b = 1 << 4
};

SatScspStats g_satScspStats;

/* A sample in sound RAM; the key is its data in the memory box */
struct Resident {
	const int8_t *data;
	uint32_t offset;	/* in sound RAM */
	uint32_t size;		/* bytes: frames x channels */
	uint32_t frames;
	uint32_t lastTick;
	uint16_t users;		/* voices playing it */
	bool stereo;
};

struct Voice {
	bool active;
	bool seen;
	const int8_t *data;
	uint32_t nextPos;	/* the place, in 22050 Hz frames, next frame */
	int resident;
	int nslots;
	uint8_t slot[2];
};

static Resident _res[kMaxResident];
static int _resCount;
static Voice _voices[kSlots];
static bool _slotUsed[kSlots];
static uint16_t _reg0[kSlots];		/* each slot's register 0, unkeyed */
static uint32_t _tick;
static bool _muted;
/* the samples' sound RAM ends here: all of it, but a cutscene's ring
   while it streams (the stream, below) */
static uint32_t _ramTop = kRamSize;
static bool _streaming;
static bool _streamKeyed;
static uint32_t _streamWr;	/* halves written, all told */

/* SMPC SNDOFF: the 68000 stops, and its programs with it */
static void soundCpuOff() {
	int guard = 100000;
	while ((SMPC_SF & 1) && --guard) {
	}
	SMPC_SF = 1;
	SMPC_COMREG = 0x07;
	guard = 100000;
	while ((SMPC_SF & 1) && --guard) {
	}
}

static void keyonex(uint32_t keyed) {
	/* KYONEX in any slot applies every slot's KYONB at once */
	for (int i = 0; i < kSlots; ++i) {
		SCSP_SLOT(i, 0x00) = _reg0[i] | ((keyed >> i) & 1 ? kKyonb : 0);
	}
	SCSP_SLOT(0, 0x00) = _reg0[0] | ((keyed & 1) ? kKyonb : 0) | kKyonex;
}

static uint32_t _keyed;	/* the slots keyed on */

void satScspInit() {
	soundCpuOff();
	for (int i = 0; i < kSlots; ++i) {
		for (int r = 0; r < 0x20; r += 2) {
			SCSP_SLOT(i, r) = 0;
		}
		_reg0[i] = 0;
	}
	_keyed = 0;
	keyonex(0);
	/* MEM4MB (bit 9) set: all 512 KB of sound RAM. Clear, the SCSP
	   addresses 128 KB, repeated every 128 KB, and a sample copied
	   above 128 KB overwrote one below (saturn_sound.txt 4) */
	SCSP_COMMON = kMem4mb | 0x000F;	/* master volume 15 */
	satScspReset();
	satLogf("scsp: on, 68000 off\n");
}

void satScspSetMute(bool mute) {
	_muted = mute;
	SCSP_COMMON = kMem4mb | (mute ? 0x0000 : 0x000F);
}

bool satScspMuted() {
	return _muted;
}

void satScspReset() {
	_keyed = 0;
	keyonex(0);
	memset(_voices, 0, sizeof(_voices));
	memset(_slotUsed, 0, sizeof(_slotUsed));
	_resCount = 0;
	_streaming = false;	/* a stream's slots are off with the rest */
	_ramTop = kRamSize;
	g_satScspStats.residentKb = 0;
	g_satScspStats.voices = 0;
}

// Sound RAM ---------------------------------------------------------------

static uint32_t residentBytes() {
	uint32_t n = 0;
	for (int i = 0; i < _resCount; ++i) {
		n += _res[i].size;
	}
	return n;
}

/* The first gap of size bytes below _ramTop, in address order; kRamSize
   if none */
static uint32_t findGap(uint32_t size) {
	uint32_t at = 0;
	for (;;) {
		bool moved = false;
		for (int i = 0; i < _resCount; ++i) {
			const Resident &r = _res[i];
			if (at < r.offset + r.size && r.offset < at + size) {
				at = (r.offset + r.size + 3) & ~3u;
				moved = true;
			}
		}
		if (!moved) {
			return (at + size <= _ramTop) ? at : (uint32_t)kRamSize;
		}
	}
}

static void evict(int i) {
	_res[i] = _res[--_resCount];
	for (int v = 0; v < kSlots; ++v) {
		if (_voices[v].active && _voices[v].resident == _resCount) {
			_voices[v].resident = i;	/* the entry moved */
		}
	}
	++g_satScspStats.evictions;
}

/* Copies count bytes to sound RAM, 16 bits a write; the SCSP's bus */
static void copyToRam(uint32_t at, const int8_t *src, uint32_t count,
                      int step) {
	volatile uint16_t *d = (volatile uint16_t *)(SCSP_RAM + at);
	uint32_t i = 0;
	for (; i + 1 < count; i += 2, src += 2 * step) {
		*d++ = (uint16_t)(((uint8_t)src[0] << 8) | (uint8_t)src[step]);
	}
	if (i < count) {
		SCSP_RAM[at + i] = (uint8_t)src[0];
	}
}

/* The sample's place in sound RAM, copied in if it is not there; -1 if
   there is no room even when everything not playing is dropped */
static int resident(const MixerChannel *c) {
	for (int i = 0; i < _resCount; ++i) {
		if (_res[i].data == c->data) {
			_res[i].lastTick = _tick;
			return i;
		}
	}
	const int channels = c->stereo ? 2 : 1;
	const uint32_t size = c->frames * channels;
	uint32_t at;
	while ((at = findGap(size)) == (uint32_t)kRamSize ||
	       _resCount == kMaxResident) {
		int lru = -1;
		for (int i = 0; i < _resCount; ++i) {
			const bool older = lru < 0 ||
			                   _res[i].lastTick < _res[lru].lastTick;
			if (_res[i].users == 0 && older) {
				lru = i;
			}
		}
		if (lru < 0) {
			return -1;
		}
		evict(lru);
	}
	const uint32_t t0 = satTicks();
	if (c->stereo) {
		/* the channels apart: left, then right */
		copyToRam(at, c->data, c->frames, 2);
		copyToRam(at + ((c->frames + 1) & ~1u), c->data + 1, c->frames, 2);
	} else {
		copyToRam(at, c->data, c->frames, 1);
	}
	const uint32_t us = satTicksToUs(satTicks() - t0);
	if (us > g_satScspStats.uploadUsMax) {
		g_satScspStats.uploadUsMax = us;
	}
	Resident &r = _res[_resCount];
	r.data = c->data;
	r.offset = at;
	r.size = c->stereo ? 2 * ((c->frames + 1) & ~1u) : size;
	r.frames = c->frames;
	r.lastTick = _tick;
	r.users = 0;
	r.stereo = c->stereo;
	++g_satScspStats.uploads;
	g_satScspStats.uploadKb += size / 1024;
	return _resCount++;
}

// Levels ------------------------------------------------------------------

/* 16 x log2(1 + i/16), rounded */
static const uint8_t kLog2Frac[16] = {
	0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16
};

/*
 * The PC mixer plays a sample at (s8 * gain / 256) * pan / 16384 x
 * 1.1875 (mixer.cpp); a slot plays it at (s8 << 8) x 2^(-TL/16) at
 * DISDL 7, TL in 0.375 dB steps. So TL = -16 log2(gain x pan x 1.1875 /
 * 2^30): 480 - 16 log2(the product), from the product's top bit and the
 * four below it. 255 for silence.
 */
static int totalLevel(int gain, int pan) {
	if (gain <= 0 || pan <= 0) {
		return 255;
	}
	uint32_t p = (uint32_t)gain * (uint32_t)pan;
	p += p / 8 + p / 16;
	int n = 31;
	while (!(p & 0x80000000u)) {
		p <<= 1;
		--n;
	}
	const int log16 = 16 * n + kLog2Frac[(p >> 27) & 15];
	const int tl = 480 - log16;
	return tl < 0 ? 0 : (tl > 255 ? 255 : tl);
}

/* DIPAN for a sound whose sides want levels tlL and tlR: the quieter
   side attenuated in 3 dB steps (8 TL steps), bit 4 set to quieten the
   right; 15 for silent */
static int panFor(int tlL, int tlR) {
	const int quiet = (tlL > tlR) ? tlL : tlR;
	const int loud = (tlL > tlR) ? tlR : tlL;
	int steps = (quiet >= 255) ? 15 : (quiet - loud + 4) / 8;
	if (steps > 15) {
		steps = 15;
	}
	return (tlR > tlL) ? (0x10 | steps) : steps;
}

static void setLevels(const Voice &v, const MixerChannel *c) {
	const int panL = (c->panType == 1) ? 0 : c->panL;
	const int panR = (c->panType == 2) ? 0 : c->panR;
	const int tlL = totalLevel(c->gain, panL);
	const int tlR = totalLevel(c->gain, panR);
	if (v.nslots == 2) {
		/* left channel all left, right channel all right */
		SCSP_SLOT(v.slot[0], 0x0C) = (uint16_t)tlL;
		SCSP_SLOT(v.slot[0], 0x16) = (uint16_t)((7 << 13) | (0x1F << 8));
		SCSP_SLOT(v.slot[1], 0x0C) = (uint16_t)tlR;
		SCSP_SLOT(v.slot[1], 0x16) = (uint16_t)((7 << 13) | (0x0F << 8));
	} else {
		SCSP_SLOT(v.slot[0], 0x0C) = (uint16_t)(tlL < tlR ? tlL : tlR);
		const int pan = panFor(tlL, tlR);
		SCSP_SLOT(v.slot[0], 0x16) = (uint16_t)((7 << 13) | (pan << 8));
	}
}

/* One slot set to play count samples from sound RAM at, 8-bit, at the
   sample's rate, once */
static void program(int slot, uint32_t at, uint32_t count, int rateShift) {
	_reg0[slot] = (uint16_t)(kPcm8b | ((at >> 16) & 0xF));
	SCSP_SLOT(slot, 0x00) = _reg0[slot];
	SCSP_SLOT(slot, 0x02) = (uint16_t)at;
	SCSP_SLOT(slot, 0x04) = 0;					/* LSA */
	SCSP_SLOT(slot, 0x06) = (uint16_t)count;			/* LEA */
	SCSP_SLOT(slot, 0x08) = 0x001F;		/* AR fastest, no decay */
	SCSP_SLOT(slot, 0x0A) = 0x3C1F;		/* no key scaling, RR fastest */
	SCSP_SLOT(slot, 0x0E) = 0;			/* no modulation */
	/* 44100 Hz >> 1, 2 or 3: OCT -1, -2, -3, FNS 0 */
	SCSP_SLOT(slot, 0x10) = (uint16_t)(((-(1 + rateShift)) & 0xF) << 11);
	SCSP_SLOT(slot, 0x12) = 0;			/* no LFO */
	SCSP_SLOT(slot, 0x14) = 0;
}

// The frame -----------------------------------------------------------------

static int freeSlot() {
	for (int i = 0; i < kSlots; ++i) {
		if (!_slotUsed[i]) {
			return i;
		}
	}
	return -1;
}

static void stop(Voice &v) {
	for (int s = 0; s < v.nslots; ++s) {
		_keyed &= ~(1u << v.slot[s]);
		_slotUsed[v.slot[s]] = false;
	}
	if (v.resident >= 0 && v.resident < _resCount) {
		--_res[v.resident].users;
	}
	v.active = false;
}

static bool start(Voice &v, const MixerChannel *c) {
	const int r = resident(c);
	if (r < 0) {
		return false;
	}
	const int nslots = c->stereo ? 2 : 1;
	int slots[2] = { -1, -1 };
	for (int s = 0; s < nslots; ++s) {
		slots[s] = freeSlot();
		if (slots[s] < 0) {
			for (int k = 0; k < s; ++k) {
				_slotUsed[slots[k]] = false;
			}
			return false;
		}
		_slotUsed[slots[s]] = true;
	}
	/* from the sound's place, in the sample's own frames */
	const uint32_t first = c->pos >> c->rateShift;
	uint32_t count = (first < c->frames) ? c->frames - first : 0;
	if (count > kMaxLea) {
		count = kMaxLea;
	}
	if (count == 0) {
		for (int s = 0; s < nslots; ++s) {
			_slotUsed[slots[s]] = false;
		}
		return false;
	}
	const Resident &res = _res[r];
	const uint32_t half = (res.frames + 1) & ~1u;
	for (int s = 0; s < nslots; ++s) {
		program(slots[s], res.offset + s * half + first, count, c->rateShift);
		v.slot[s] = (uint8_t)slots[s];
		_keyed |= 1u << slots[s];
	}
	v.active = true;
	v.data = c->data;
	v.resident = r;
	v.nslots = nslots;
	++_res[r].users;
	return true;
}

void satScspStopVoices() {
	for (int v = 0; v < kSlots; ++v) {
		if (_voices[v].active) {
			stop(_voices[v]);
		}
	}
	keyonex(_keyed);
}

void satScspFrame(const MixerChannel *channels, int count) {
	++_tick;
	for (int i = 0; i < kSlots; ++i) {
		_voices[i].seen = false;
	}
	bool fresh[32] = { false };
	/* the sounds that carry on where they were */
	for (int i = 0; i < count; ++i) {
		const MixerChannel *c = &channels[i];
		if (c->pos >= c->frames22) {
			fresh[i] = false;
			continue;
		}
		fresh[i] = true;
		for (int v = 0; v < kSlots; ++v) {
			Voice &vo = _voices[v];
			if (vo.active && !vo.seen && vo.data == c->data &&
			    vo.nextPos == c->pos) {
				vo.seen = true;
				vo.nextPos = c->pos + kFramesPerTick;
				setLevels(vo, c);
				_res[vo.resident].lastTick = _tick;
				fresh[i] = false;
				break;
			}
		}
	}
	/* the voices whose sound is gone, or went elsewhere, stop */
	bool stopped = false;
	for (int v = 0; v < kSlots; ++v) {
		if (_voices[v].active && !_voices[v].seen) {
			stop(_voices[v]);
			stopped = true;
		}
	}
	if (stopped) {
		keyonex(_keyed);
	}
	/* the new ones start */
	bool started = false;
	for (int i = 0; i < count; ++i) {
		if (!fresh[i]) {
			continue;
		}
		const MixerChannel *c = &channels[i];
		int v = 0;
		while (v < kSlots && _voices[v].active) {
			++v;
		}
		if (v == kSlots || !start(_voices[v], c)) {
			++g_satScspStats.misses;
			continue;
		}
		_voices[v].seen = true;
		_voices[v].nextPos = c->pos + kFramesPerTick;
		setLevels(_voices[v], c);
		started = true;
	}
	if (started) {
		keyonex(_keyed);
	}
	uint32_t playing = 0;
	for (int i = 0; i < kSlots; ++i) {
		playing += _slotUsed[i] ? 1 : 0;
	}
	g_satScspStats.voices = playing;
	g_satScspStats.residentKb = residentBytes() / 1024;
}

// A cutscene's sound -------------------------------------------------------

/*
 * PafPlayer decodes a cutscene's sound to 16-bit stereo at 22050 Hz
 * (system_saturn.cpp soundTick() takes it). Two slots play it, left and
 * right, each looping over its channel's ring of kSatStreamFrames
 * samples at the top of sound RAM. The ring is filled a half at a time,
 * paced by the slots themselves: both halves before they key on, then
 * each half as soon as the left slot is seen to have left it for the
 * other. So the writing keeps to the chip's own 22050 Hz, whatever the
 * SH-2's timer makes of time - in Kronos the two differ by 0.1%, and a
 * ring written by the timer's 80 ms was overrun two minutes in. A check
 * needs to come at least once a half, 186 ms; the frame's wait checks
 * every 80 ms. The PC copies this sound to its output as it is, so the
 * slots play it as it is: TL 0, DISDL 7, hard left and right, as a
 * stereo sample's two voices (setLevels()).
 */
enum {
	kStreamBytes = kSatStreamFrames * 2,		/* a channel's ring */
	kStreamAt = kRamSize - 2 * kStreamBytes,	/* 78000H */
	kStreamSlotL = kSlots - 2,
	kStreamSlotR = kSlots - 1,
	kLpctlLoop = 1 << 5
};

#define SCSP_MONITOR	SAT_REG16(0x25B00408u)	/* MSLC; CA, SGC, EG */

bool satScspStreaming() {
	return _streaming;
}

/* A slot to loop over a ring of 16-bit samples at 22050 Hz */
static void programStream(int slot, uint32_t at, int pan) {
	_reg0[slot] = (uint16_t)(kLpctlLoop | ((at >> 16) & 0xF));
	SCSP_SLOT(slot, 0x00) = _reg0[slot];
	SCSP_SLOT(slot, 0x02) = (uint16_t)at;
	SCSP_SLOT(slot, 0x04) = 0;				/* LSA */
	SCSP_SLOT(slot, 0x06) = (uint16_t)kSatStreamFrames;	/* LEA */
	SCSP_SLOT(slot, 0x08) = 0x001F;		/* AR fastest, no decay */
	SCSP_SLOT(slot, 0x0A) = 0x3C1F;		/* no key scaling, RR fastest */
	SCSP_SLOT(slot, 0x0C) = 0;			/* TL 0: as it is */
	SCSP_SLOT(slot, 0x0E) = 0;			/* no modulation */
	SCSP_SLOT(slot, 0x10) = (uint16_t)((-1 & 0xF) << 11);	/* 22050 Hz */
	SCSP_SLOT(slot, 0x12) = 0;			/* no LFO */
	SCSP_SLOT(slot, 0x14) = 0;
	SCSP_SLOT(slot, 0x16) = (uint16_t)((7 << 13) | (pan << 8));
}

void satScspStreamStart() {
	if (_streaming) {
		return;
	}
	/* the game's sounds stop, as on the PC, whose mixer the cutscene's
	   takes the place of; the samples in the ring's room go */
	satScspStopVoices();
	for (int i = 0; i < _resCount;) {
		if (_res[i].offset + _res[i].size > (uint32_t)kStreamAt) {
			evict(i);
		} else {
			++i;
		}
	}
	_ramTop = kStreamAt;
	_slotUsed[kStreamSlotL] = _slotUsed[kStreamSlotR] = true;
	programStream(kStreamSlotL, kStreamAt, 0x1F);
	programStream(kStreamSlotR, kStreamAt + kStreamBytes, 0x0F);
	/* the left slot's place read back: MSLC selects it, and CA is then
	   the top four bits of its sample offset - bit 12, 4096, the half */
	SCSP_MONITOR = (uint16_t)(kStreamSlotL << 11);
	_streaming = true;
	_streamKeyed = false;
	_streamWr = 0;
}

/* the half the left slot plays */
static uint32_t playingHalf() {
	return (SCSP_MONITOR >> 7) & 1;
}

bool satScspStreamWant() {
	if (!_streaming) {
		return false;
	}
	if (!_streamKeyed) {
		return true;	/* both halves before it plays */
	}
	/* the next half to fill is free once the slot plays the other */
	return playingHalf() != (_streamWr & 1);
}

void satScspStreamWrite(const int16_t *stereo) {
	if (!_streaming) {
		return;
	}
	const uint32_t at = (_streamWr & 1) * kSatStreamHalf;
	volatile int16_t *const ring = (volatile int16_t *)(SCSP_RAM + kStreamAt);
	volatile int16_t *l = ring + at;
	volatile int16_t *r = ring + kSatStreamFrames + at;
	for (int i = 0; i < kSatStreamHalf; ++i) {
		l[i] = stereo[2 * i];
		r[i] = stereo[2 * i + 1];
	}
	++_streamWr;
	g_satScspStats.streamFrames += kSatStreamHalf;
	if (!_streamKeyed && _streamWr == 2) {
		_keyed |= (1u << kStreamSlotL) | (1u << kStreamSlotR);
		keyonex(_keyed);
		_streamKeyed = true;
	}
}

void satScspStreamStop() {
	if (!_streaming) {
		return;
	}
	_keyed &= ~((1u << kStreamSlotL) | (1u << kStreamSlotR));
	keyonex(_keyed);
	_slotUsed[kStreamSlotL] = _slotUsed[kStreamSlotR] = false;
	_ramTop = kRamSize;
	_streaming = false;
}
