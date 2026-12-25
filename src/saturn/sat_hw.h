/*
 * The Saturn hardware layer: video, pads, time (docs/saturn_boot.txt).
 *
 * Only what the engine needs: it draws every frame itself into 8-bit
 * buffers, so the video is one VDP2 bitmap screen, NBG0, 512x256 at 8
 * bits a pixel, shown at 320x224, and a 256-color palette. VDP1 is
 * left idle.
 */

#ifndef SAT_HW_H__
#define SAT_HW_H__

#include <stdint.h>

enum {
	kSatScreenW = 320,	/* shown, NTSC non-interlaced */
	kSatScreenH = 224,
	kSatBitmapW = 512,	/* NBG0's bitmap, the row pitch in VRAM */
	kSatBitmapH = 256
};

/* Pad buttons, set when held */
enum {
	kSatPadRight = 1 << 15,
	kSatPadLeft  = 1 << 14,
	kSatPadDown  = 1 << 13,
	kSatPadUp    = 1 << 12,
	kSatPadStart = 1 << 11,
	kSatPadA     = 1 << 10,
	kSatPadC     = 1 << 9,
	kSatPadB     = 1 << 8,
	kSatPadR     = 1 << 7,
	kSatPadX     = 1 << 6,
	kSatPadY     = 1 << 5,
	kSatPadZ     = 1 << 4,
	kSatPadL     = 1 << 3
};

void satVideoInit();
/* count colors from rgb, 3 bytes each 0-255, to palette entries start.. */
void satSetPalette(const uint8_t *rgb, int start, int count);
/* A w x h rectangle of 8-bit pixels to the bitmap at x, y */
void satCopyRect(const uint8_t *src, int pitch, int x, int y, int w, int h);
void satFillRect(int x, int y, int w, int h, uint8_t color);
/* Two pages of VRAM hold a bitmap each, 0 at VRAM 0 and 1 at 128 KB:
   one is shown while the other is drawn. satCopyRect() and
   satFillRect() write the draw page; satShowPage() has NBG0 show a page
   from the next frame on; satCopyPage() copies a rectangle across. */
enum { kSatPageBytes = 0x20000 };
void satSetDrawPage(int page);
void satShowPage(int page);
int satShownPage();
void satCopyPage(int from, int to, int x, int y, int w, int h);
/* NBG0's scroll: the bitmap pixel shown at the screen's top left, moved
   by x, y bitmap pixels from where the zoom puts it (a shake) */
void satSetScroll(int x, int y);
/* NBG0's zoom (docs/saturn_engine.txt 5): the game's 256 x 192, at
   kSatFrameX, kSatFrameY in the bitmap, enlarged by the VDP2 alone, no
   pixel redrawn. Off shows the bitmap as it is, the frame in a border;
   Fill stretches the frame to the whole screen, 5/4 across and about
   7/6 down; 7/6 enlarges it 7/6 both ways, 299 x 224, a band at each
   side. The HI ones are the same in the 640-pixel mode, the line
   sampled twice as finely, so that a column is 2 or 3 of its pixels
   and not 1 or 2 of 320's; Wide HI stretches the frame across alone,
   its rows as they are between bands of 16 lines. A pixel doubles where
   the screen's pixels fall twice on one of the bitmap's: every 4th or
   6th column or row. */
enum {
	kSatZoomOff,
	kSatZoomFill,
	kSatZoom7_6,
	kSatZoomFillHi,
	kSatZoom7_6Hi,
	kSatZoomWideHi,
	kSatZoomCount
};
enum {
	kSatFrameX = (kSatScreenW - 256) / 2,
	kSatFrameY = (kSatScreenH - 192) / 2
};
void satSetZoom(int zoom);
int satZoom();
const char *satZoomName(int zoom);
/* Returns once the next vertical blank has begun */
void satWaitVblankIn();

/* The 4 MB RAM cartridge the memory box needs (docs/arena.txt): 0 when it
   is there, else what to show - the cartridge's ID byte, then its RAM */
const char *satCartProblem();

/* Pad 1, or 0 if none is plugged in (kSatPad*) */
uint16_t satReadPad();

/* The SH-2's free-running timer, at its clock (26.8 MHz in the 320-pixel
   modes) / 32 or / 128. satTicks() extends its 16 bits to 32, so call
   it at least every 65536 ticks: 78 ms at / 32, 312 ms at / 128. */
enum {
	kSatTimerDiv32 = 1,	/* 838957 Hz */
	kSatTimerDiv128 = 2	/* 209739 Hz */
};
void satTimerInit(int divider = kSatTimerDiv32);
uint32_t satTickHz();
uint32_t satTicks();
static inline uint32_t satTicksToUs(uint32_t t) {
	return (uint32_t)(((uint64_t)t * 1000000u) / satTickHz());
}

#endif /* SAT_HW_H__ */
