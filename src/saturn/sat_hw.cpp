/*
 * The Saturn hardware layer (sat_hw.h, docs/saturn_boot.txt).
 */

#include "sat_hw.h"
#include "sat_regs.h"

/* The back screen's one color sits in the last word of VDP2 VRAM, out
   of the bitmap's 128 KB at the start. */
static const uint32_t kBackColorAddr = VDP2_VRAM + 0x7FFFE;

/* where satCopyRect() and satFillRect() write: a page of VRAM */
static uint8_t *_drawBase = (uint8_t *)VDP2_VRAM;

void satVideoInit() {
	VDP2_TVMD = 0;				/* display off while it is set up */

	/* VDP1 draws nothing: an end command first in its table, plotting
	   idle. Its framebuffer stays hidden with every sprite priority 0. */
	SAT_REG16(VDP1_VRAM) = 0x8000;
	VDP1_PTMR = 0;
	VDP2_PRISA = 0;
	VDP2_PRISB = 0;
	VDP2_PRISC = 0;
	VDP2_PRISD = 0;

	VDP2_EXTEN = 0;
	VDP2_RAMCTL = 0;			/* color RAM mode 0: 1024 RGB555 colors */
	/* NBG0's bitmap reads bank A0 on four of its eight access cycles
	   (code 4, NBG0 character pattern data); nothing else reads VRAM */
	VDP2_CYCA0L = 0x4444;
	VDP2_CYCA0U = 0xFFFF;
	VDP2_CYCA1L = 0xFFFF;
	VDP2_CYCA1U = 0xFFFF;
	VDP2_CYCB0L = 0xFFFF;
	VDP2_CYCB0U = 0xFFFF;
	VDP2_CYCB1L = 0xFFFF;
	VDP2_CYCB1U = 0xFFFF;

	/* NBG0: bitmap, 256 colors (bits 6-4 = 1), 512x256 (bits 3-2 = 0),
	   at VRAM 0, palette 0 */
	VDP2_CHCTLA = (1 << 4) | (1 << 1);
	VDP2_BMPNA = 0;
	VDP2_MPOFN = 0;
	VDP2_SCXIN0 = 0;
	VDP2_SCXDN0 = 0;
	VDP2_SCYIN0 = 0;
	VDP2_SCYDN0 = 0;
	VDP2_ZMXIN0 = 1;			/* one bitmap pixel a screen pixel */
	VDP2_ZMXDN0 = 0;
	VDP2_ZMYIN0 = 1;
	VDP2_ZMYDN0 = 0;
	VDP2_PRINA = 7;				/* NBG0 on top; 0 would hide it */
	/* back screen: one color, black */
	SAT_REG16(kBackColorAddr) = 0;
	VDP2_BKTAU = (uint16_t)(((kBackColorAddr - VDP2_VRAM) >> 1) >> 16);
	VDP2_BKTAL = (uint16_t)((kBackColorAddr - VDP2_VRAM) >> 1);

	satSetDrawPage(1);
	satFillRect(0, 0, kSatBitmapW, kSatBitmapH, 0);
	satSetDrawPage(0);
	satFillRect(0, 0, kSatBitmapW, kSatBitmapH, 0);
	satShowPage(0);
	/* NBG0 on (bit 0), color 0 opaque rather than transparent (bit 8) */
	VDP2_BGON = (1 << 8) | (1 << 0);
	/* display on, 320 x 224, non-interlaced */
	VDP2_TVMD = 0x8000;
}

void satSetPalette(const uint8_t *rgb, int start, int count) {
	volatile uint16_t *cram = (volatile uint16_t *)VDP2_CRAM + start;
	for (int i = 0; i < count; ++i, rgb += 3) {
		const int r = rgb[0] >> 3, g = rgb[1] >> 3, b = rgb[2] >> 3;
		cram[i] = (uint16_t)((b << 10) | (g << 5) | r);
	}
}

void satCopyRect(const uint8_t *src, int pitch, int x, int y, int w, int h) {
	uint8_t *dst = _drawBase + y * kSatBitmapW + x;
	/* 32 bits at a time when both ends line up, as the engine's are */
	if (((x | w | pitch | (uint32_t)src) & 3) == 0) {
		for (int j = 0; j < h; ++j) {
			const uint32_t *s = (const uint32_t *)src;
			volatile uint32_t *d = (volatile uint32_t *)dst;
			for (int i = 0; i < w / 4; ++i) {
				d[i] = s[i];
			}
			src += pitch;
			dst += kSatBitmapW;
		}
		return;
	}
	for (int j = 0; j < h; ++j) {
		volatile uint8_t *d = dst;
		for (int i = 0; i < w; ++i) {
			d[i] = src[i];
		}
		src += pitch;
		dst += kSatBitmapW;
	}
}

void satFillRect(int x, int y, int w, int h, uint8_t color) {
	uint8_t *dst = _drawBase + y * kSatBitmapW + x;
	if (((x | w) & 3) == 0) {
		const uint32_t v = 0x01010101u * color;
		for (int j = 0; j < h; ++j) {
			volatile uint32_t *d = (volatile uint32_t *)dst;
			for (int i = 0; i < w / 4; ++i) {
				d[i] = v;
			}
			dst += kSatBitmapW;
		}
		return;
	}
	for (int j = 0; j < h; ++j) {
		volatile uint8_t *d = dst;
		for (int i = 0; i < w; ++i) {
			d[i] = color;
		}
		dst += kSatBitmapW;
	}
}

void satSetDrawPage(int page) {
	_drawBase = (uint8_t *)VDP2_VRAM + page * kSatPageBytes;
}

/* the page shown: VDP2's registers cannot be read back, so this is what
   tools/kronos.py vshot reads too */
extern "C" {
uint32_t g_satShownPage;
}

void satShowPage(int page) {
	VDP2_MPOFN = (uint16_t)page;	/* N0MP: the bitmap's 128 KB unit */
	g_satShownPage = (uint32_t)page;
}

int satShownPage() {
	return (int)g_satShownPage;
}

void satCopyPage(int from, int to, int x, int y, int w, int h) {
	const uint32_t at = y * kSatBitmapW + x;
	const uint8_t *src = (const uint8_t *)VDP2_VRAM + from * kSatPageBytes + at;
	uint8_t *dst = (uint8_t *)VDP2_VRAM + to * kSatPageBytes + at;
	for (int j = 0; j < h; ++j) {
		const volatile uint32_t *s = (const volatile uint32_t *)src;
		volatile uint32_t *d = (volatile uint32_t *)dst;
		for (int i = 0; i < w / 4; ++i) {
			d[i] = s[i];
		}
		src += kSatBitmapW;
		dst += kSatBitmapW;
	}
}

/* A zoom's step, the bitmap's pixels a screen pixel advances, and its
   origin, the bitmap point at the screen's top left, both in 256ths,
   and the screen's width, 320 or 640 pixels a line. The step's fraction
   has 8 bits: 7/6 is 219 across, 220 down, which reaches the frame's
   last row by the screen's last line (223 x 220 / 256 = 191.6 rows);
   FILL is 205 across (320 x 205 / 256 = 256.25 columns). At 640, FILL
   and WIDE are 102 (640 x 102 / 256 = 255 columns, half of one lost
   at each side rather than a sliver of border shown) and 7/6 is 110.
   The origin centres the frame: 32 px less half of the zoomed line's
   excess over the frame, 256 x (32 - (width x step / 256 - 256) / 2),
   and down the same with 16 and 224. */
struct SatZoomRegs {
	int16_t stepX, stepY;
	int16_t originX, originY;
	bool hi;
	const char *name;
};
static const SatZoomRegs kZooms[kSatZoomCount] = {
	{ 256, 256,    0,    0, false, "OFF" },
	{ 205, 220, 8160, 4032, false, "FILL" },
	{ 219, 220, 5920, 4032, false, "7/6" },
	{ 102, 220, 8320, 4032, true,  "FILL HI" },
	{ 110, 220, 5760, 4032, true,  "7/6 HI" },
	{ 102, 256, 8320,    0, true,  "WIDE HI" }
};
/* TVMD: display on (bit 15), 224 lines, not interlaced; HRESO in bits
   2-0, 0 for 320 pixels, 2 for 640. Both are the 26.8 MHz clock's, the
   SH-2's included, so the timer's rate holds (satTickHz()) */
static const uint16_t kTvmd320 = 0x8000, kTvmd640 = 0x8002;
static int _zoom = kSatZoomOff;
static int _scrollX, _scrollY;

/* the zoom's origin moved by the scroll; integer parts 11 bits, the
   bitmap wrapping at its 512x256, fractions in bits 15-8 */
static void writeScroll() {
	const SatZoomRegs &z = kZooms[_zoom];
	const int32_t x = z.originX + _scrollX * 256;
	const int32_t y = z.originY + _scrollY * 256;
	VDP2_SCXIN0 = (uint16_t)((x >> 8) & 0x7FF);
	VDP2_SCXDN0 = (uint16_t)((x & 0xFF) << 8);
	VDP2_SCYIN0 = (uint16_t)((y >> 8) & 0x7FF);
	VDP2_SCYDN0 = (uint16_t)((y & 0xFF) << 8);
}

void satSetScroll(int x, int y) {
	_scrollX = x;
	_scrollY = y;
	writeScroll();
}

/* the step: integer part bits 2-0, fraction bits 15-8; under 1 is an
   enlargement, which takes no more of VRAM's access cycles */
void satSetZoom(int zoom) {
	if (zoom < 0 || zoom >= kSatZoomCount) {
		zoom = kSatZoomOff;
	}
	const SatZoomRegs &z = kZooms[zoom];
	/* a change of width changes the dot clock: in a vertical blank, so
	   that no line is drawn half in each */
	if (z.hi != kZooms[_zoom].hi) {
		satWaitVblankIn();
		VDP2_TVMD = z.hi ? kTvmd640 : kTvmd320;
	}
	_zoom = zoom;
	VDP2_ZMXIN0 = (uint16_t)(z.stepX >> 8);
	VDP2_ZMXDN0 = (uint16_t)((z.stepX & 0xFF) << 8);
	VDP2_ZMYIN0 = (uint16_t)(z.stepY >> 8);
	VDP2_ZMYDN0 = (uint16_t)((z.stepY & 0xFF) << 8);
	writeScroll();
}

int satZoom() {
	return _zoom;
}

const char *satZoomName(int zoom) {
	return kZooms[(zoom >= 0 && zoom < kSatZoomCount) ? zoom : 0].name;
}

/* A cartridge answers an ID byte at the A-bus's 24FFFFFFH: 5CH the 32
   Mbit RAM one (and the Action Replay 4M Plus, which has its RAM), 5AH
   the 8 Mbit, 21H-24H a backup RAM one, which holds saves and no RAM
   the box can use; FFH or 00H none. The RAM, at 22400000H, its address
   past the cache so that a write the cache keeps cannot pass for one
   the cartridge kept, is then tried at each megabyte's start and its
   last word, each with its own value: a smaller RAM seen again further
   on, or none, does not read back what was written. */
const char *satCartProblem() {
	const uint8_t id = *(volatile uint8_t *)0x24FFFFFFu;
	if (id == 0x5A) {
		return "1MB RAM CART: REQUIRES 4MB RAM CART";
	}
	if (id >= 0x21 && id <= 0x24) {
		return "BACKUP RAM CART: REQUIRES 4MB RAM CART";
	}
	if (id != 0x5C) {
		return "REQUIRES 4MB RAM CART";
	}
	static const uint32_t kMb = 0x100000 / 4;	/* words */
	volatile uint32_t *const ram = (volatile uint32_t *)0x22400000u;
	for (uint32_t i = 0; i < 4; ++i) {
		ram[i * kMb] = 0x5A5A0000u | i;
	}
	ram[4 * kMb - 1] = 0xA5A5FFFFu;
	for (uint32_t i = 0; i < 4; ++i) {
		if (ram[i * kMb] != (0x5A5A0000u | i)) {
			return "4MB RAM CART: RAM TEST FAILED";
		}
	}
	if (ram[4 * kMb - 1] != 0xA5A5FFFFu) {
		return "4MB RAM CART: RAM TEST FAILED";
	}
	return 0;
}

void satWaitVblankIn() {
	while (VDP2_TVSTAT & 8) {
	}
	while (!(VDP2_TVSTAT & 8)) {
	}
}

/*
 * One INTBACK, peripheral data only (ST-169-R1): IREG0 0 asks for no
 * status, IREG1 bit 3 for the peripherals in 15-byte mode, IREG2 must
 * be F0H. With one pad on port 1 the result is OREG0 = F1H (directly
 * connected), OREG1 = 02H (digital pad, 2 bytes), then the buttons,
 * 0 when held; nothing is left over, so no continue request is needed.
 */
uint16_t satReadPad() {
	int guard = 100000;
	while ((SMPC_SF & 1) && --guard) {
	}
	SMPC_SF = 1;
	SMPC_IREG(0) = 0x00;
	SMPC_IREG(1) = 0x08;
	SMPC_IREG(2) = 0xF0;
	SMPC_COMREG = SMPC_INTBACK;
	guard = 100000;
	while ((SMPC_SF & 1) && --guard) {
	}
	if (!guard || SMPC_OREG(0) != 0xF1 || SMPC_OREG(1) != 0x02) {
		return 0;
	}
	return (uint16_t)~((SMPC_OREG(2) << 8) | SMPC_OREG(3)) & 0xFFF8;
}

static uint16_t _lastFrc;
static uint32_t _ticks;
static uint32_t _tickHz = 838957;

void satTimerInit(int divider) {
	FRT_TIER = 0x01;	/* no timer interrupts */
	FRT_TCR = (uint8_t)divider;
	_tickHz = (divider == kSatTimerDiv128) ? 209739 : 838957;
	_lastFrc = 0;
	_ticks = 0;
	satTicks();
}

uint32_t satTickHz() {
	return _tickHz;
}

/* The counter is read a byte at a time, high first. The SH-2 latches the
   low byte when the high one is read; Kronos does not, so a carry
   between the two reads gave a count 256 low, which the extension below
   took for a whole wrap - 312 ms added. The high byte read again, and
   the read retried when it moved, is right on both. */
uint32_t satTicks() {
	uint8_t hi, lo;
	do {
		hi = FRT_FRCH;
		lo = FRT_FRCL;
	} while (FRT_FRCH != hi);
	const uint16_t frc = (uint16_t)((hi << 8) | lo);
	_ticks += (uint16_t)(frc - _lastFrc);
	_lastFrc = frc;
	return _ticks;
}
