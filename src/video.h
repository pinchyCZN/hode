/*
 * Heart of Darkness engine rewrite
 * Copyright (C) 2009-2011 Gregory Montoir (cyx@users.sourceforge.net)
 */

#ifndef VIDEO_H__
#define VIDEO_H__

#include "intern.h"

// Four 8-bit pixels and the 32-bit word that holds them as they lie in
// memory, in either byte order (kByteSwapData: big-endian, the SH-2's),
// so four pixels are one load or one store (docs/changes.txt 5)
static inline uint32_t pixels4(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
	return kByteSwapData ? ((a << 24) | (b << 16) | (c << 8) | d) : (a | (b << 8) | (c << 16) | (d << 24));
}
static inline uint8_t pixelOf4(uint32_t w, int i) {
	return (uint8_t)(kByteSwapData ? (w >> (24 - 8 * i)) : (w >> (8 * i)));
}
// The shadow's projection table is kept in the CPU's own byte order
// (Game::decodeShadowScreenMask()), so Video::applyShadowColors() reads
// an offset with one 16-bit load and no swap
// (the tables lie on even addresses; memcpy, a call on the SH-2, only
// for an odd one)
static inline uint16_t readNative16(const uint8_t *p) {
	if (((uintptr_t)p & 1) == 0) {
		return *(const uint16_t *)p;
	}
	uint16_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}
static inline void writeNative16(uint8_t *p, uint16_t v) {
	if (((uintptr_t)p & 1) == 0) {
		*(uint16_t *)p = v;
	} else {
		memcpy(p, &v, sizeof(v));
	}
}
#include "mdec.h"

enum {
	kSprHorizFlip  = 1 << 0, // left-right
	kSprVertFlip   = 1 << 1, // up-down
	kSprClipTop    = 1 << 2,
	kSprClipBottom = 1 << 3,
	kSprClipLeft   = 1 << 4,
	kSprClipRight  = 1 << 5
};

struct Video : ZeroedNew {
	enum {
		CLEAR_COLOR = 0xC4,
		W = 256,
		H = 192
	};

	static const uint8_t _fontCharactersTable[39 * 2];

	uint8_t _palette[256 * 3];
	uint16_t _displayPaletteBuffer[256 * 3];
	bool _paletteChanged;
	bool _displayShadowLayer;
	uint8_t *_shadowLayer;
	uint8_t *_frontLayer;
	uint8_t *_backgroundLayer;
	uint8_t *_shadowColorLookupTable;
	uint16_t _fadePaletteBuffer[256 * 3];
	uint8_t *_shadowScreenMaskBuffer;
	uint8_t *_transformShadowBuffer;
	uint8_t _transformShadowLayerDelta;
	// how far into a row the wave needs no clamp: x + offset stays
	// within the row below it (Game::loadTransformLayerData())
	int _transformShadowSafeWidth;
	uint8_t _shadowColorLut[256];
	const uint8_t *_font;

	struct {
		int x1, y1;
		int x2, y2;
	} _drawLine;

	MdecOutput _mdec;
	const uint8_t *_backgroundPsx;

	Video();
	~Video();

	void initPsx();

	void updateGamePalette(const uint16_t *pal);
	void updateGameDisplay(uint8_t *buf);
	void updateYuvDisplay();
	void copyYuvBackBuffer();
	void clearYuvBackBuffer();
	void updateScreen();
	void clearBackBuffer();
	void clearPalette();
	static void decodeRLE(const uint8_t *src, uint8_t *dst, int size);
	static void decodeSPR(const uint8_t *src, uint8_t *dst, int x, int y, uint8_t flags, uint16_t spr_w, uint16_t spr_h);
	int computeLineOutCode(int x, int y);
	bool clipLineCoords(int &x1, int &y1, int &x2, int &y2);
	void drawLine(int x1, int y1, int x2, int y2, uint8_t color);
	void applyShadowColors(int x, int y, int src_w, int src_h, int dst_pitch, int src_pitch, uint8_t *dst1, uint8_t *dst2, uint8_t *src1, uint8_t *src2);
	void buildShadowColorLookupTable(const uint8_t *src, uint8_t *dst);

	uint8_t findStringCharacterFontIndex(uint8_t chr) const;
	void drawStringCharacter(int x, int y, uint8_t chr, uint8_t color, uint8_t *dst);
	void drawString(const char *s, int x, int y, uint8_t color, uint8_t *dst);
	uint8_t findWhiteColor() const;

	void decodeBackgroundPsx(const uint8_t *src, int size, int w, int h, int x = 0, int y = 0);
	void decodeBackgroundOverlayPsx(const uint8_t *src, int x = 0, int y = 0);
};

#endif // VIDEO_H__

