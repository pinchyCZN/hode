/*
 * The Saturn build's own text, drawn into the VDP2 bitmap (sat_font.cpp).
 */

#ifndef SAT_FONT_H__
#define SAT_FONT_H__

#include <stdint.h>

enum {
	kSatFontW = 6,	/* a cell: 5x7 glyph and its spacing */
	kSatFontH = 8
};

void satDrawText(int x, int y, const char *s, uint8_t fg, uint8_t bg);
/* The loading screen on the draw page: LOADING, what - a level's name -
   unless it is 0, and percent, or no figure if it is below 0, white on
   black: colours 255 and 0, the colour the game's border keeps after,
   black in its palettes */
void satDrawLoading(const char *what, int percent);
/* Its line alone, centred across the screen at y, in fg on bg */
void satDrawLoadingLine(int y, const char *what, int percent, uint8_t fg,
                        uint8_t bg);
/* Writes v at p as decimal, space padded to width; returns the end */
char *satFormatUint(char *p, uint32_t v, int width);

#endif /* SAT_FONT_H__ */
