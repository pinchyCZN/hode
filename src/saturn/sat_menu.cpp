/*
 * The pause menu (docs/saturn_engine.txt 5): X in a level stops the game
 * where it is and shows, in the 5x7 font over the game,
 *
 *     MUTE, CHEATS, GO TO a level's checkpoint, NEXT CHECKPOINT,
 *     DIFFICULTY, CUTSCENES, ZOOM, EXIT
 *
 * Up and Down move, Left and Right change a value, A or Start does the
 * line, B closes. The game does not run meanwhile: no frame, no random
 * draw, so a replay is not disturbed (a replay has no menu anyway). A
 * jump ends the run as next_checkpoint does (PlayerInput::warpTo), and
 * the next starts fresh there; its progress is not saved.
 */

#include <stdio.h>
#include <string.h>
#include "checkpoints.h"
#include "game.h"
#include "level.h"
#include "paf.h"
#include "system.h"
#include "sat_cd.h"
#include "sat_font.h"
#include "sat_hw.h"
#include "sat_log.h"
#include "sat_menu.h"
#include "sat_scsp.h"

bool g_satMenuJumped;

/* The levels in stage order, as the menu names them */
static const char *const kLevelNames[] = {
	"ROCK", "FORT", "POWER 1", "ISLAND", "LAVA", "POWER 2", "LAIR 1",
	"LAIR 2", "DARK"
};

static const char *const kDifficulty[] = { "EASY", "NORMAL", "HARD" };

enum {
	kItemMute,
	kItemCheats,
	kItemGoTo,
	kItemNext,
	kItemDifficulty,
	kItemCutscenes,
	kItemZoom,
	kItemExit,
	kItemCount
};

/* The box: 40 cells by 12 lines, in the middle of the 320x224 screen,
   inside the 256x192 the game redraws each frame */
enum {
	kCols = 40,
	kLines = 12,
	kBoxW = kCols * kSatFontW + 8,
	kBoxH = kLines * 10 + 6,
	kBoxX = (kSatScreenW - kBoxW) / 2,
	kBoxY = (kSatScreenH - kBoxH) / 2
};

struct MenuState {
	int item;
	int level, checkpoint;		/* GO TO's choice */
	int curLevel, curCheckpoint;	/* where the player is */
};

static int difficulty(const Game *g) {
	return (g->_difficulty >= 0 && g->_difficulty <= 2) ? g->_difficulty : 1;
}

static void drawLine(int line, const char *text) {
	char buf[kCols + 1];
	memset(buf, ' ', kCols);
	buf[kCols] = 0;
	const int n = (int)strlen(text);
	memcpy(buf, text, n < kCols ? n : kCols);
	satDrawText(kBoxX + 4, kBoxY + 4 + line * 10, buf, 255, 0);
}

/* the line's text after the cursor */
static void itemText(const Game *g, const MenuState &m, int i,
                     char *text, int size) {
	const bool paf = satCdFind("HOD.PAF") != 0;
	switch (i) {
	case kItemMute:
		snprintf(text, size, "MUTE          %s",
		         satScspMuted() ? "ON" : "OFF");
		break;
	case kItemCheats:
		snprintf(text, size, "CHEATS        %s", g->_cheats ? "ON" : "OFF");
		break;
	case kItemGoTo: {
			const bool current = m.level == m.curLevel &&
			                     m.checkpoint == m.curCheckpoint;
			snprintf(text, size, "GO TO  %s CHECKPOINT %d%s",
			         kLevelNames[m.level], m.checkpoint,
			         current ? " (CURRENT)" : "");
		}
		break;
	case kItemNext:
		snprintf(text, size, "NEXT CHECKPOINT");
		break;
	case kItemDifficulty:
		snprintf(text, size, "DIFFICULTY    %s", kDifficulty[difficulty(g)]);
		break;
	case kItemCutscenes:
		snprintf(text, size, "CUTSCENES     %s", !paf ? "OFF (NO HOD.PAF)" :
		         (g->_paf->_skipCutscenes ? "OFF" : "ON"));
		break;
	case kItemZoom:
		snprintf(text, size, "ZOOM          %s", satZoomName(satZoom()));
		break;
	default:
		snprintf(text, size, "EXIT");
		break;
	}
}

static void draw(const Game *g, const MenuState &m) {
	satFillRect(kBoxX, kBoxY, kBoxW, kBoxH, 0);
	drawLine(0, "               PAUSED");
	for (int i = 0; i < kItemCount; ++i) {
		char text[48], line[52];
		itemText(g, m, i, text, sizeof(text));
		snprintf(line, sizeof(line), "%s%s", i == m.item ? "> " : "  ", text);
		drawLine(2 + i, line);
	}
	drawLine(kLines - 1, " UP/DOWN  LEFT/RIGHT  A: DO  B: CLOSE");
}

/* GO TO's choice one checkpoint on, or back, through every level's in
   stage order, round from the last to the first */
static void step(const Game *g, MenuState &m, int dir) {
	m.checkpoint += dir;
	if (m.checkpoint < 0) {
		m.level = (m.level + kLvl_test - 1) % kLvl_test;
		m.checkpoint = levelCheckpointsCount(g, m.level) - 1;
	} else if (m.checkpoint >= levelCheckpointsCount(g, m.level)) {
		m.level = (m.level + 1) % kLvl_test;
		m.checkpoint = 0;
	}
}

/* What the line does with Left or Right (dir) or A (dir 0); true when
   the menu closes */
static bool act(Game *g, MenuState &m, int dir) {
	switch (m.item) {
	case kItemMute:
		satScspSetMute(!satScspMuted());
		return false;
	case kItemCheats:
		g->_cheats = g->_cheats ? 0 : 127;
		return false;
	case kItemGoTo:
		if (dir) {
			step(g, m, dir);
			return false;
		}
		if (m.level == m.curLevel && m.checkpoint == m.curCheckpoint) {
			return true;	/* where the player is already */
		}
		g_system->inp.warpTo = true;
		g_system->inp.warpLevel = m.level;
		g_system->inp.warpCheckpoint = m.checkpoint;
		g_satMenuJumped = true;
		satLogf("menu: go to %s checkpoint %d\n", kLevelNames[m.level],
		        m.checkpoint);
		return true;
	case kItemNext:
		if (dir) {
			return false;
		}
		g_system->inp.nextCheckpoint = true;
		g_satMenuJumped = true;
		satLogf("menu: next checkpoint\n");
		return true;
	case kItemDifficulty:
		g->_difficulty = (difficulty(g) + (dir ? dir : 1) + 3) % 3;
		return false;
	case kItemCutscenes:
		/* without the file there is nothing to play */
		if (satCdFind("HOD.PAF")) {
			g->_paf->_skipCutscenes = !g->_paf->_skipCutscenes;
		}
		return false;
	case kItemZoom:
		/* at once, the menu and the game behind it zoomed alike: the
		   box lies inside the frame at every zoom */
		satSetZoom((satZoom() + (dir ? dir : 1) + kSatZoomCount) %
		           kSatZoomCount);
		satLogf("menu: zoom %s\n", satZoomName(satZoom()));
		return false;
	default:
		return dir == 0;	/* EXIT */
	}
}

void satMenuRun(Game *g) {
	MenuState m;
	m.item = kItemMute;
	m.curLevel = m.level = g->_currentLevel;
	m.curCheckpoint = m.checkpoint = g->_level->_checkpoint;
	/* the sounds stop while the game does; those it still plays start
	   again where they are, on the next frame */
	satScspStopVoices();
	static const uint8_t kBlack[] = { 0, 0, 0 }, kWhite[] = { 255, 255, 255 };
	satSetPalette(kBlack, 0, 1);
	satSetPalette(kWhite, 255, 1);
	satSetDrawPage(satShownPage());
	satLogf("menu: open at %s checkpoint %d\n", kLevelNames[m.level],
	        m.checkpoint);
	/* the X that opened it, held, is not a press */
	uint16_t last = satReadPad();
	bool redraw = true;
	for (;;) {
		if (redraw) {
			draw(g, m);
			redraw = false;
		}
		satWaitVblankIn();
		(void)satTicks();	/* the timer read often enough to extend */
		const uint16_t pad = satReadPad();
		const uint16_t pressed = pad & ~last;
		last = pad;
		if (!pressed) {
			continue;
		}
		redraw = true;
		if (pressed & kSatPadB) {
			break;
		}
		if (pressed & kSatPadUp) {
			m.item = (m.item + kItemCount - 1) % kItemCount;
		}
		if (pressed & kSatPadDown) {
			m.item = (m.item + 1) % kItemCount;
		}
		const int dir = (pressed & kSatPadLeft) ? -1 :
		                ((pressed & kSatPadRight) ? 1 : 0);
		const bool doIt = (pressed & (kSatPadA | kSatPadStart)) != 0;
		if ((dir || doIt) && act(g, m, doIt ? 0 : dir)) {
			break;
		}
	}
	satLogf("menu: closed\n");
}
