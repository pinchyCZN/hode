/*
 * hode_sat's skeleton: the boot, the video, the pad and the timer,
 * before the engine (docs/saturn_boot.txt).
 *
 * Every frame it fills a 256x192 8-bit buffer, the size of the
 * engine's, with 32-bit stores, then draws a moving pattern into it
 * with a box the pad moves; copies it into
 * the VDP2 bitmap as the engine's frame will be; and shows the frame
 * count, frames a second and how long each step took. The same
 * figures are in g_satStatus, for tools/kronos.py to read.
 */

#include "sat_font.h"
#include "sat_hw.h"

enum {
	kW = 256,	/* the engine's frame */
	kH = 192,
	kX = (kSatScreenW - kW) / 2,
	kY = (kSatScreenH - kH) / 2,
	kColorText = 250,
	kColorTextBg = 251,
	kColorBox = 252
};

/* Read by tools/kronos.py: keep the layout, append only */
struct SatStatus {
	uint32_t magic;		/* 'HSAT' once running */
	uint32_t frames;
	uint32_t fps100;	/* frames a second x 100, over the last second */
	uint32_t drawUs;	/* the pattern into the RAM buffer */
	uint32_t copyUs;	/* the buffer into VRAM */
	uint32_t textUs;	/* the text */
	uint32_t busyUs;	/* all of a frame's work */
	uint32_t pad;		/* kSatPad*, held */
	uint32_t fill32Us;	/* 48 KB of 32-bit stores into RAM */
};

extern "C" {
SatStatus g_satStatus;	/* _g_satStatus in the map */
}

static uint8_t _frame[kW * kH] __attribute__((aligned(4)));

static void setPalette() {
	uint8_t rgb[256 * 3];
	for (int i = 0; i < 256; ++i) {
		/* a hue ramp over 1..249: red, yellow, green, cyan, blue, magenta */
		const int h = (i * 6 * 256) / 250;
		const int seg = h >> 8, f = h & 255;
		int r = 0, g = 0, b = 0;
		switch (seg) {
		case 0: r = 255; g = f; break;
		case 1: r = 255 - f; g = 255; break;
		case 2: g = 255; b = f; break;
		case 3: g = 255 - f; b = 255; break;
		case 4: r = f; b = 255; break;
		default: r = 255; b = 255 - f; break;
		}
		rgb[i * 3 + 0] = (uint8_t)r;
		rgb[i * 3 + 1] = (uint8_t)g;
		rgb[i * 3 + 2] = (uint8_t)b;
	}
	static const uint8_t kFixed[][3] = {
		{ 255, 255, 255 },	/* kColorText */
		{ 24, 24, 40 },		/* kColorTextBg */
		{ 255, 255, 255 },	/* kColorBox */
	};
	for (int i = 0; i < 3; ++i) {
		for (int c = 0; c < 3; ++c) {
			rgb[(kColorText + i) * 3 + c] = kFixed[i][c];
		}
	}
	rgb[0] = rgb[1] = rgb[2] = 0;
	satSetPalette(rgb, 0, 256);
}

static void drawPattern(uint32_t frame, int boxX, int boxY) {
	/* colors 1..249 on diagonals; one division a row, as the SH-2 has
	   no fast divide, so this costs what writing 48 KB costs */
	uint8_t *p = _frame;
	for (int y = 0; y < kH; ++y) {
		uint32_t c = 1 + (frame + (uint32_t)y) % 249;
		for (int x = 0; x < kW; ++x) {
			*p++ = (uint8_t)c;
			if (++c > 249) {
				c = 1;
			}
		}
	}
	for (int y = 0; y < 16; ++y) {
		for (int x = 0; x < 16; ++x) {
			_frame[(boxY + y) * kW + boxX + x] = kColorBox;
		}
	}
}

/* 48 KB as 32-bit stores: what RAM takes when nothing else is done */
static void fill32(uint32_t frame) {
	uint32_t *p = (uint32_t *)_frame;
	const uint32_t v = 0x01010101u * (1 + frame % 249);
	for (int i = 0; i < kW * kH / 4; ++i) {
		p[i] = v;
	}
}

static char *append(char *p, const char *s) {
	while (*s) {
		*p++ = *s++;
	}
	*p = 0;
	return p;
}

static void drawStatus(const SatStatus &st) {
	char line[64];
	char *p = append(line, "HODE SAT  FRAME ");
	p = satFormatUint(p, st.frames, 7);
	p = append(p, "  FPS ");
	p = satFormatUint(p, st.fps100 / 100, 2);
	*p++ = '.';
	p = satFormatUint(p, (st.fps100 / 10) % 10, 1);
	satDrawText(kX, 4, line, kColorText, kColorTextBg);

	/* microseconds: the pattern, the 32-bit fill, the copy, the frame */
	p = append(line, "DRAW");
	p = satFormatUint(p, st.drawUs, 6);
	p = append(p, " FILL");
	p = satFormatUint(p, st.fill32Us, 5);
	p = append(p, " COPY");
	p = satFormatUint(p, st.copyUs, 5);
	p = append(p, " ALL");
	p = satFormatUint(p, st.busyUs, 6);
	p = append(p, " PAD ");
	static const char kHex[] = "0123456789ABCDEF";
	for (int i = 12; i >= 0; i -= 4) {
		*p++ = kHex[(st.pad >> i) & 15];
	}
	*p = 0;
	satDrawText(4, kY + kH + 4, line, kColorText, kColorTextBg);
}

extern "C" void satMain() {
	satVideoInit();
	setPalette();
	satTimerInit();
	SatStatus &st = g_satStatus;
	st.magic = 0x48534154;	/* 'HSAT' */
	int boxX = (kW - 16) / 2, boxY = (kH - 16) / 2;
	uint32_t secondStart = satTicks(), secondFrames = 0;
	for (;;) {
		satWaitVblankIn();
		const uint32_t t0 = satTicks();
		st.pad = satReadPad();
		if (st.pad & kSatPadLeft) boxX -= 2;
		if (st.pad & kSatPadRight) boxX += 2;
		if (st.pad & kSatPadUp) boxY -= 2;
		if (st.pad & kSatPadDown) boxY += 2;
		boxX = boxX < 0 ? 0 : (boxX > kW - 16 ? kW - 16 : boxX);
		boxY = boxY < 0 ? 0 : (boxY > kH - 16 ? kH - 16 : boxY);
		const uint32_t t0f = satTicks();
		fill32(st.frames);
		const uint32_t t1 = satTicks();
		drawPattern(st.frames, boxX, boxY);
		const uint32_t t2 = satTicks();
		satCopyRect(_frame, kW, kX, kY, kW, kH);
		const uint32_t t3 = satTicks();
		drawStatus(st);
		const uint32_t t4 = satTicks();
		st.fill32Us = satTicksToUs(t1 - t0f);
		st.drawUs = satTicksToUs(t2 - t1);
		st.copyUs = satTicksToUs(t3 - t2);
		st.textUs = satTicksToUs(t4 - t3);
		st.busyUs = satTicksToUs(t4 - t0);
		++st.frames;
		++secondFrames;
		const uint32_t elapsed = t4 - secondStart;
		if (elapsed >= satTickHz()) {
			const uint64_t n = (uint64_t)secondFrames * satTickHz() * 100;
			st.fps100 = (uint32_t)(n / elapsed);
			secondStart = t4;
			secondFrames = 0;
		}
	}
}
