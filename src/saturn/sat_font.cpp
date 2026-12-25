/*
 * A 5x7 font for the Saturn build's own text: the frame counter and
 * timings (docs/saturn_boot.txt). Each glyph is 7 rows of 5 cells,
 * '#' drawn, drawn on a 6x8 grid.
 */

#include "sat_font.h"
#include "sat_hw.h"

struct Glyph {
	char c;
	const char *rows[7];
};

static const Glyph kGlyphs[] = {
	{ '0', { " ### ", "#   #", "#  ##", "# # #", "##  #", "#   #", " ### " } },
	{ '1', { "  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### " } },
	{ '2', { " ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####" } },
	{ '3', { "#####", "   # ", "  #  ", "   # ", "    #", "#   #", " ### " } },
	{ '4', { "   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # " } },
	{ '5', { "#####", "#    ", "#### ", "    #", "    #", "#   #", " ### " } },
	{ '6', { "  ## ", " #   ", "#    ", "#### ", "#   #", "#   #", " ### " } },
	{ '7', { "#####", "    #", "   # ", "  #  ", " #   ", " #   ", " #   " } },
	{ '8', { " ### ", "#   #", "#   #", " ### ", "#   #", "#   #", " ### " } },
	{ '9', { " ### ", "#   #", "#   #", " ####", "    #", "   # ", " ##  " } },
	{ 'A', { " ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #" } },
	{ 'B', { "#### ", "#   #", "#   #", "#### ", "#   #", "#   #", "#### " } },
	{ 'C', { " ### ", "#   #", "#    ", "#    ", "#    ", "#   #", " ### " } },
	{ 'D', { "#### ", "#   #", "#   #", "#   #", "#   #", "#   #", "#### " } },
	{ 'E', { "#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####" } },
	{ 'F', { "#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#    " } },
	{ 'G', { " ### ", "#   #", "#    ", "# ###", "#   #", "#   #", " ####" } },
	{ 'H', { "#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #" } },
	{ 'I', { " ### ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### " } },
	{ 'J', { "  ###", "   # ", "   # ", "   # ", "   # ", "#  # ", " ##  " } },
	{ 'K', { "#   #", "#  # ", "# #  ", "##   ", "# #  ", "#  # ", "#   #" } },
	{ 'L', { "#    ", "#    ", "#    ", "#    ", "#    ", "#    ", "#####" } },
	{ 'M', { "#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #" } },
	{ 'N', { "#   #", "#   #", "##  #", "# # #", "#  ##", "#   #", "#   #" } },
	{ 'O', { " ### ", "#   #", "#   #", "#   #", "#   #", "#   #", " ### " } },
	{ 'P', { "#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    " } },
	{ 'Q', { " ### ", "#   #", "#   #", "#   #", "# # #", "#  # ", " ## #" } },
	{ 'R', { "#### ", "#   #", "#   #", "#### ", "# #  ", "#  # ", "#   #" } },
	{ 'S', { " ####", "#    ", "#    ", " ### ", "    #", "    #", "#### " } },
	{ 'T', { "#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  " } },
	{ 'U', { "#   #", "#   #", "#   #", "#   #", "#   #", "#   #", " ### " } },
	{ 'V', { "#   #", "#   #", "#   #", "#   #", "#   #", " # # ", "  #  " } },
	{ 'W', { "#   #", "#   #", "#   #", "# # #", "# # #", "# # #", " # # " } },
	{ 'X', { "#   #", "#   #", " # # ", "  #  ", " # # ", "#   #", "#   #" } },
	{ 'Y', { "#   #", "#   #", " # # ", "  #  ", "  #  ", "  #  ", "  #  " } },
	{ 'Z', { "#####", "    #", "   # ", "  #  ", " #   ", "#    ", "#####" } },
	{ ':', { "     ", "  #  ", "  #  ", "     ", "  #  ", "  #  ", "     " } },
	{ '.', { "     ", "     ", "     ", "     ", "     ", " ##  ", " ##  " } },
	{ '%', { "##   ", "##  #", "   # ", "  #  ", " #   ", "#  ##", "   ##" } },
	{ '-', { "     ", "     ", "     ", "#####", "     ", "     ", "     " } },
	{ '/', { "     ", "    #", "   # ", "  #  ", " #   ", "#    ", "     " } },
	{ '(', { "   # ", "  #  ", " #   ", " #   ", " #   ", "  #  ", "   # " } },
	{ ')', { " #   ", "  #  ", "   # ", "   # ", "   # ", "  #  ", " #   " } },
	{ '<', { "   # ", "  #  ", " #   ", "#    ", " #   ", "  #  ", "   # " } },
	{ '>', { " #   ", "  #  ", "   # ", "    #", "   # ", "  #  ", " #   " } },
};

static const Glyph *find(char c) {
	if (c >= 'a' && c <= 'z') {
		c = (char)(c - 'a' + 'A');
	}
	for (unsigned i = 0; i < sizeof(kGlyphs) / sizeof(kGlyphs[0]); ++i) {
		if (kGlyphs[i].c == c) {
			return &kGlyphs[i];
		}
	}
	return 0;
}

void satDrawText(int x, int y, const char *s, uint8_t fg, uint8_t bg) {
	for (; *s; ++s, x += kSatFontW) {
		satFillRect(x, y, kSatFontW, kSatFontH, bg);
		const Glyph *g = find(*s);
		if (!g) {
			continue;
		}
		for (int j = 0; j < 7; ++j) {
			for (int i = 0; i < 5; ++i) {
				if (g->rows[j][i] == '#') {
					satFillRect(x + i, y + j, 1, 1, fg);
				}
			}
		}
	}
}

void satDrawLoading(const char *what, int percent) {
	static const uint8_t kBlack[] = { 0, 0, 0 }, kWhite[] = { 255, 255, 255 };
	satSetPalette(kBlack, 0, 1);
	satSetPalette(kWhite, 255, 1);
	satFillRect(0, 0, kSatScreenW, kSatScreenH, 0);
	satDrawLoadingLine(((int)kSatScreenH - (int)kSatFontH) / 2, what,
	                   percent, 255, 0);
}

void satDrawLoadingLine(int y, const char *what, int percent, uint8_t fg,
                        uint8_t bg) {
	char line[32] = "LOADING";
	char *p = line + 7;
	int chars = 12;	/* LOADING 100% */
	if (what) {
		*p++ = ' ';
		for (int i = 0; what[i] && i < 8; ++i) {
			*p++ = what[i];
			++chars;
		}
		++chars;
	}
	if (percent >= 0) {
		*p++ = ' ';
		p = satFormatUint(p, (uint32_t)percent, 1);
		*p++ = '%';
	}
	*p = 0;
	/* centred as if the figure were 100%, so the words stay put */
	const int w = chars * (int)kSatFontW;
	const int x = ((int)kSatScreenW - w) / 2;
	satDrawText(x, y, line, fg, bg);
}

/* v as decimal, right-aligned in width digits (more if it needs) */
char *satFormatUint(char *p, uint32_t v, int width) {
	char tmp[11];
	int n = 0;
	do {
		tmp[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	for (int i = n; i < width; ++i) {
		*p++ = ' ';
	}
	while (n) {
		*p++ = tmp[--n];
	}
	*p = 0;
	return p;
}
