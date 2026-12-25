/*
 * hode_sat: the engine on the Saturn (docs/saturn_engine.txt).
 *
 * What upstream's main.cpp does for the PC, without its command line
 * and ini: the disc's files, the memory box, the Game, SETUP.DAT, then
 * the menu and the levels from the one it picks, and back to the menu
 * when the game is left. setup.cfg is kept in RAM only (sat_fs.cpp),
 * and cutscenes play only if HOD.PAF is on the disc. A replay on the
 * disc skips the menu and plays its level once.
 */

#include <stdio.h>
#include "arena.h"
#include "fs.h"
#include "game.h"
#include "menu.h"
#include "rec_format.h"
#include "paf.h"
#include "resource.h"
#include "system.h"
#include "util.h"
#include "video.h"
#include "sat_cd.h"
#include "sat_font.h"
#include "sat_hw.h"
#include "sat_log.h"
#include "sat_menu.h"
#include "sat_scsp.h"
#include "sat_status.h"

extern FileSystem *FileSystem_Saturn_create();
extern void satVoices(void *, const MixerChannel *, int);

extern "C" {
SatGameStatus g_satStatus;
}

/* A fatal error: on screen, in the log and in g_satStatus, then nothing */
void satHalt(const char *why) {
	g_satStatus.phase = kSatPhaseHalted;
	static const uint8_t kRed[] = { 160, 0, 0, 255, 255, 255 };
	satSetPalette(kRed, 254, 2);
	/* the bar is the screen's top rows, outside the zoomed frame */
	satSetZoom(kSatZoomOff);
	satSetScroll(0, 0);
	satShowPage(0);	/* the message on the page shown */
	satSetDrawPage(0);
	satFillRect(0, 0, kSatScreenW, 24, 254);
	char line[54];
	int n = 0;
	for (const char *s = why; *s && n < (int)sizeof(line) - 1; ++s) {
		line[n++] = (*s == '\n') ? ' ' : *s;
	}
	line[n] = 0;
	satDrawText(4, 8, line, 255, 254);
	for (;;) {
	}
}

static uint32_t get32(const uint8_t *p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

/*
 * A replay: an hode_pc recording on the disc as REPLAY.DEM
 * (tools/sat_build.py --replay). The game's demo player plays it for
 * HOD.DEM (sat_fs.cpp), from its level, checkpoint, seed and rounds,
 * with its cheats; its checksums go to video RAM (sat_status.h), and
 * each frame is checked against them (rec_frame()). The format is
 * rec_format.h's. Returns false when there is none.
 */
static bool setupReplay(FileSystem *fs, Game *g) {
	FILE *fp = fs->openAssetFile("REPLAY.DEM");
	if (!fp) {
		return false;
	}
	uint8_t hdr[kRecHeaderSize];
	if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
	    get32(hdr) != kRecTag || get32(hdr + 4) != kRecOurs) {
		satLogf("replay: REPLAY.DEM is not an hode_pc recording\n");
		fs->closeFile(fp);
		return false;
	}
	const uint32_t frames = get32(hdr + 12);
	const uint32_t cheats = get32(hdr + 20);
	const uint32_t version = get32(hdr + 24);
	const bool cutscenes = (version & kRecVersionMask) < 2 ||
	                       (version & kRecFlagCutscenes) != 0;
	uint32_t checksums = 0;
	uint8_t buf[512];
	fseek(fp, kRecHeaderSize + 2 * frames, SEEK_SET);
	if (fread(buf, 1, 8, fp) == 8 && get32(buf) == kRecChecksumTag) {
		checksums = get32(buf + 4);
		if (checksums > kSatMaxChecksums) {
			checksums = kSatMaxChecksums;
		}
		const uint32_t perRead = sizeof(buf) / 4;
		for (uint32_t i = 0; i < checksums; i += perRead) {
			const uint32_t left = checksums - i;
			const uint32_t n = (left < perRead) ? left : perRead;
			fread(buf, 4, n, fp);
			for (uint32_t j = 0; j < n; ++j) {
				SAT_VRAM_CHECKSUMS[i + j] = get32(buf + j * 4);
			}
		}
	}
	fs->closeFile(fp);
	g->_cheats = cheats;
	g->_playDemo = true;
	g_satStatus.replay = 1;
	g_satStatus.replayChecked = checksums;
	g_satStatus.replayFirstMismatch = 0xFFFFFFFF;
	satLogf("replay: level %d checkpoint %d, %u frames, %u checksums,"
	        " cheats %u\n", hdr[16], hdr[17], (unsigned)frames,
	        (unsigned)checksums, (unsigned)cheats);
	if (cutscenes && !satCdFind("HOD.PAF")) {
		satLogf("replay: it played cutscenes, and HOD.PAF is not here:"
		        " it may differ\n");
	}
	return true;
}

static void lockAudio(int) {
	/* nothing mixes on another thread */
}

static void mixAudio(void *userdata, int16_t *buf, int len) {
	((Game *)userdata)->mixAudio(buf, len);
}

/* As main.cpp: the menu, then the levels from the current player's
   level and checkpoint (Game::_resumeGame), saving after each; Quit on
   the title, or Yes on the exit screen in a level, back to the menu */
static void playGame(Game *g) {
	for (;;) {
		g_satStatus.phase = kSatPhaseMenu;
		g->loadSetupCfg(true);
		Menu *m = new Menu(g, g->_paf, g->_res, g->_video);
		const bool play = m->mainLoop();
		delete m;
		/* the menu's changes - players, options - saved as they stand:
		   a console switched off at the title keeps them */
		g->_res->writeSetupCfg(&g->_setupConfig);
		g_system->inp.quit = false;
		if (!play) {
			continue;	/* Quit: nothing to quit to */
		}
		int level = 0, checkpoint = 0;
		bool levelChanged = false;
		while (!g_system->inp.quit && level < kLvl_test) {
			g->mainLoop(level, checkpoint, levelChanged);
			/* a jump from the pause menu is no progress */
			if (!g_satMenuJumped) {
				g->saveSetupCfg();
			}
			g_satMenuJumped = false;
			if (g->_warp) {
				g->_warp = false;
				level = g->_warpLevel;
				checkpoint = g->_warpCheckpoint;
			} else {
				level = g->_currentLevel + 1;
				checkpoint = 0;
			}
			levelChanged = true;
		}
		g_system->inp.quit = false;
		/* the menu's 2.3 MB need the level's room */
		g->_res->unloadLevelData();
		ArenaStats st;
		arena_stats(&st);
		satLogf("back to the menu: %u KB of the box in use\n",
		        (unsigned)(st.boxUsed / 1024));
	}
}

/* system_saturn.cpp */
void satSetLoadingPicture(Resource *res);

extern "C" void satMain() {
	satVideoInit();
	/* the frame stretched across the 640-pixel line, its rows as they
	   are, the pause menu's ZOOM to change it; what the game draws
	   outside the frame is outside the screen too */
	satSetZoom(kSatZoomWideHi);
	/* LOADING at once, from nothing on the disc (sat_font.cpp) */
	satDrawLoading(0, -1);
	satTimerInit(kSatTimerDiv128);
	satScspInit();
	g_satStatus.magic = kSatMagicGame;
	g_satStatus.phase = kSatPhaseCd;
	satLogf("hode_sat\n");
	if (!satCdInit()) {
		satHalt("cannot read the disc");
	}
	g_satStatus.phase = kSatPhaseSetup;
	/* the memory box's cart pool: a plain message, before the box */
	if (const char *why = satCartProblem()) {
		satLogf("cart: id %02X\n", *(volatile uint8_t *)0x24FFFFFFu);
		satHalt(why);
	}
	arena_init(kArenaFailFatal, 0);
	FileSystem *fs = FileSystem_Saturn_create();
	Game *g = new Game(fs, 0);
	extern Game *g_satGame;
	g_satGame = g;
	g->_res->loadSetupDat();
	g_system->init("", Video::W, Video::H, false, false, false);
	/* SETUP.DAT's PLEASE WAIT LOADING, decoded once, behind every
	   loading line from now on (system_saturn.cpp); up at once */
	satSetLoadingPicture(g->_res);
	g_system->showLoading(0, -1);
	g->_mix._lock = lockAudio;
	AudioCallback cb;
	cb.proc = mixAudio;
	cb.userdata = g;
	g_system->startAudio(cb);
	/* the sound chip mixes, not the SH-2 (system_saturn.cpp) */
	g->_mix._voices = satVoices;
	if (!satCdFind("HOD.PAF")) {
		g->_paf->_skipCutscenes = true;
		satLogf("no HOD.PAF: cutscenes off\n");
	}
#ifdef SAT_CUTSCENE
	/* sat_build.py --cutscene N: cutscene N once, the memory box all but
	   empty, then the menu as ever; each frame's work in the frame log */
	if (!g->_paf->_skipCutscenes) {
		g_satStatus.phase = kSatPhaseCutscene;
		g_satStatus.frames = 0;
		const uint32_t t0 = satTicks();
		const uint32_t s0 = g_satCdStats.sectors;
		const uint32_t c0 = g_satCdStats.ticks;
		g->_paf->play(SAT_CUTSCENE);
		ArenaStats st;
		arena_stats(&st);
		satLogf("cutscene %d: %u frames in %u ms, %u sectors read in"
		        " %u ms; box peak %u KB\n", SAT_CUTSCENE,
		        (unsigned)g_satStatus.frames,
		        (unsigned)(satTicksToUs(satTicks() - t0) / 1000),
		        (unsigned)(g_satCdStats.sectors - s0),
		        (unsigned)(satTicksToUs(g_satCdStats.ticks - c0) / 1000),
		        (unsigned)(st.boxPeak / 1024));
		g_satStatus.phase = kSatPhaseSetup;
	}
#endif
	if (!setupReplay(fs, g)) {
		playGame(g);	/* does not return */
	}
	g->loadSetupCfg(false);
	g->mainLoop(0, 0, false);
	{
		const SatGameStatus &st = g_satStatus;
		g_satStatus.replay = 2;
		char line[96];
		snprintf(line, sizeof(line), "replay: %u frames, %u checked, %u differ",
		         (unsigned)st.replayFrames, (unsigned)st.replayChecked,
		         (unsigned)st.replayMismatches);
		satLogf("%s\n", line);
		satHalt(line);
	}
	satHalt("the game ended");
}
