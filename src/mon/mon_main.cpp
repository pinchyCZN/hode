/*
 * hode_mon driver: one measurement per process.
 *
 * Replaces upstream main.cpp, whose helpers are file-static. Sets the
 * engine up the way main.cpp does - Game, SETUP.DAT, setup.cfg, audio
 * - minus the window, menu and loading screen, then runs one mode and
 * writes a report. One mode per process keeps every heap measurement
 * starting from the same state. The report format is docs/hode_mon.txt.
 */

#include <ctype.h>
#include <getopt.h>
#include "cd_model.h"
#include "checkpoints.h"
#include "fs.h"
#include "game.h"
#include "level.h"
#include "menu.h"
#include "mon.h"
#include "paf.h"
#include "resource.h"
#include "system.h"
#include "arena.h"
#include "util.h"
#include "video.h"

static const char *_usage =
	"hode_mon - headless Heart of Darkness, for measurement\n"
	"Usage: %s [OPTIONS]...\n"
	"  --datapath=PATH      data files (default '.')\n"
	"  --savepath=PATH      setup.cfg location (default '.')\n"
	"  --list               print levels and checkpoint counts\n"
	"  --level=NUM|NAME     run a level ...\n"
	"  --checkpoint=NUM     ... from this checkpoint (default 0)\n"
	"  --frames=NUM         frames to run (default 1000; 0 = no limit)\n"
	"  --visit-screens=NUM  move Andy to every screen, NUM frames each\n"
	"  --demo               play HOD.DEM, the attract-mode recording\n"
	"  --replay=FILE        play an hode_pc recording and check it frame by frame;\n"
	"                       given more than once, play them in one game in turn,\n"
	"                       as hode_pc does when next_checkpoint ends a run\n"
	"  --evict              keep only the current screen and its neighbours\n"
	"  --poison             fill freed memory with 0xDB, to expose use after free\n"
	"  --new-fill=HEX       the byte Game, Resource, Video, PafPlayer, Level and\n"
	"                       Menu start filled with (default 0): a member read\n"
	"                       before it is set then plays differently\n"
	"  --sound-cache        simulate sound RAM as an LRU cache of 8-bit samples\n"
	"  --arena              allocate from the Saturn memory box (docs/arena.txt);\n"
	"                       what does not fit is counted and served anyway\n"
	"  --arena-shift=HEX    move the box's pools by HEX bytes\n"
	"  --analyze            with --level: smallest peak per screen window\n"
	"                       (forces --preload=all; add --visit-screens)\n"
	"  --preload=WHAT       at level start load: all (upstream PC), pcm,\n"
	"                       bg, or none (load per screen as entered)\n"
	"  --paf=NUM            play cutscene NUM (0-49)\n"
	"  --cutscenes          with --level: cutscenes on, the run a new game's,\n"
	"                       so checkpoint 0 plays the level's opening one\n"
	"  --menu=FRAMES        load the menu's data: the title's, then FRAMES\n"
	"                       frames of the title reading the rest, then the\n"
	"                       rest at once; timings and a digest of the data\n"
	"  --warp-all=FRAMES    every checkpoint of every level in one game, FRAMES\n"
	"                       frames each, as next_checkpoint plays them; one WARP\n"
	"                       line a run, with the memory box (add --arena)\n"
	"  --then-menu          after the run, back to the menu as hode_sat goes:\n"
	"                       the level unloaded, the menu's data loaded; what\n"
	"                       the box holds then and what did not fit (--arena)\n"
	"  --cd=KBS[,SEEKMS]    background reads at a CD drive's speed\n"
	"                       (default seek 1000 ms; docs/menu.txt 5)\n"
	"  --report=FILE        write the report here (default stdout)\n"
	"  --trace=FILE         write every allocation and free\n"
	"  --shot=FILE          write the last frame as an 8-bit BMP\n"
	"  --wav=DIR            with --level: write every sample of the level as\n"
	"                       DIR/<level>/*.wav, and index.csv\n"
	"  --mixwav=FILE        write each frame's sound mix as a WAV, 22050 Hz stereo\n"
	"  --pcm8=DIR           write the samples converted, for the Saturn's disc:\n"
	"                       with --level DIR/<LEVEL>_HOD.S8, else DIR/SETUP.S8\n"
	"  --sites=NUM          SITE lines to report (default 40)\n"
	"  --cheats=MASK        upstream cheat mask\n"
	"  --debug=MASK         upstream debug mask\n"
;

static const char *const _levelNames[] = {
	"rock", "fort", "pwr1", "isld", "lava", "pwr2", "lar1", "lar2", "dark", 0
};

/* a checkpoint is valid below the level's real count (checkpoints.h) */
static int checkpointsCount(Game *g, int level) {
	return levelCheckpointsCount(g, level);
}

enum Mode {
	kMode_None,
	kMode_List,
	kMode_Level,
	kMode_Demo,
	kMode_Replay,
	kMode_Paf,
	kMode_Menu,
	kMode_WarpAll
};

static FILE *_out;

/* --new-fill: ZeroedNew's fill byte (intern.h) */
uint8_t g_monNewFill = 0;

/* Upstream's two loading switches (resource.cpp, under HODE_MON). */
/* resource.cpp: what a level loads at its start. The engine defaults
 * to the Saturn way, per screen; hode_mon measures from upstream's
 * PC way, everything, unless --preload says otherwise. */
extern bool g_preloadSssPcm;
extern bool g_preloadLvlBackgroundData;

static const char *baseName(const char *path) {
	const char *base = path;
	for (const char *p = path; *p; ++p) {
		if (*p == '/' || *p == '\\') {
			base = p + 1;
		}
	}
	return base;
}

/* Per-frame state ----------------------------------------------------- */

struct PafSample {
	uint32_t clockMs;
	uint32_t bytes;
};

struct FrameState {
	Game *game;
	Mode mode;
	bool first;		/* no frame seen yet */
	MonIoCounters ioPrev;
	MonIoCounters ioAtFirstFrame;
	MonHeapCounters heapAtFirstFrame;
	int lastScreen;
	uint32_t screenLoads;
	/* --visit-screens */
	uint32_t visitInterval;
	int visitNext;
	uint32_t visitCountdown;
	bool visitDone;
	uint32_t visitTail;	/* frames left after the last screen */
	/* --paf */
	PafSample *pafSamples;
	uint32_t pafSamplesCount;
	uint32_t pafSamplesMax;
	PafHeader pafHdr;	/* copied on frame 0: play() clears its own */
	/* --analyze */
	bool analyze;
	/* --replay given more than once: recordings left after this one */
	int chainLeft;
	/* --wav */
	const char *wavDir;
	int wavWritten;
	/* --pcm8 */
	const char *pcm8Dir;
	int pcm8Written;
	/* --warp-all: frames a run plays, and has played */
	uint32_t warpFrames;
	uint32_t warpCount;
};

static FrameState _fs;

/* game.cpp under HODE_MON */
extern bool g_evictLvlBackgroundData;

/* mon_residency.cpp */
void mon_resObserve(Game *g);
void mon_resReport(Game *g, FILE *out, uint32_t heapAtLoad);
void mon_resStart();

static void frameHook(void *userdata) {
	FrameState *s = (FrameState *)userdata;
	Game *g = s->game;
	if (s->mode == kMode_WarpAll && ++s->warpCount >= s->warpFrames) {
		/* the run ends as the Saturn's Y and the PC's N end it */
		g_system->inp.nextCheckpoint = true;
	}
	MonIoCounters io;
	mon_io(&io);
	if (s->analyze) {
		mon_resObserve(g);
	}
	mon_cacheFrame();
	if (s->first) {
		s->first = false;
		s->ioAtFirstFrame = io;
		mon_heap(&s->heapAtFirstFrame);
		s->lastScreen = g->_res->_currentScreenResourceNum;
		s->ioPrev = io;
		if (s->wavDir) {
			s->wavWritten = mon_wavDump(g, s->wavDir, _levelNames[g->_currentLevel]);
		}
		if (s->pcm8Dir) {
			char name[32];
			/* the level's files are named in upper case */
			int n = snprintf(name, sizeof(name), "%s_HOD.S8", _levelNames[g->_currentLevel]);
			for (int i = 0; i < n; ++i) {
				name[i] = (char)toupper((unsigned char)name[i]);
			}
			s->pcm8Written = mon_pcm8Export(g, s->pcm8Dir, name);
		}
		if (s->mode == kMode_Paf) {
			/* fall through: frame 0's reads are the preload burst */
			s->pafHdr = g->_paf->_pafHdr;
		} else {
			return;
		}
	}
	if (s->mode == kMode_Paf) {
		if (s->pafSamplesCount == s->pafSamplesMax) {
			s->pafSamplesMax = s->pafSamplesMax ? s->pafSamplesMax * 2 : 1024;
			s->pafSamples = (PafSample *)realloc(s->pafSamples, s->pafSamplesMax * sizeof(PafSample));
		}
		PafSample *p = &s->pafSamples[s->pafSamplesCount++];
		p->clockMs = mon_clockMs();
		p->bytes = io.bytes[kMonCat_PAF] - (s->pafSamplesCount == 1 ? 0 : s->ioPrev.bytes[kMonCat_PAF]);
		s->ioPrev = io;
		return;
	}

	/* A screen change made during the previous frame: its reads are
	 * the ones since the previous hook. */
	const int screen = g->_res->_currentScreenResourceNum;
	if (screen != s->lastScreen) {
		MonHeapCounters heap;
		mon_heap(&heap);
		++s->screenLoads;
		fprintf(_out, "SCREEN frame=%u clock_ms=%u screen=%d from=%d lvl_bytes=%u lvl_seeks=%u sss_bytes=%u mst_bytes=%u heap_live=%u\n",
		        mon_framesRun(), mon_clockMs(), screen, s->lastScreen,
		        io.bytes[kMonCat_LVL] - s->ioPrev.bytes[kMonCat_LVL],
		        io.seeks[kMonCat_LVL] - s->ioPrev.seeks[kMonCat_LVL],
		        io.bytes[kMonCat_SSS] - s->ioPrev.bytes[kMonCat_SSS],
		        io.bytes[kMonCat_MST] - s->ioPrev.bytes[kMonCat_MST],
		        heap.live);
		s->lastScreen = screen;
	}
	s->ioPrev = io;

	if (s->visitInterval != 0 && !s->visitDone) {
		if (s->visitCountdown > 0) {
			--s->visitCountdown;
		} else {
			const int count = g->_res->_lvlHdr.screensCount;
			if (s->visitNext >= count) {
				s->visitDone = true;
				s->visitTail = s->visitInterval;
			} else {
				/* levelMainLoop loads the screen Andy is on, right
				 * after this hook returns (game.cpp levelMainLoop). */
				g->_andyObject->screenNum = (uint8_t)s->visitNext++;
				s->visitCountdown = s->visitInterval;
			}
		}
	} else if (s->visitDone) {
		if (s->visitTail == 0 || --s->visitTail == 0) {
			g_system->inp.quit = true;
		}
	}

	if ((s->mode == kMode_Demo || s->mode == kMode_Replay) && g->_res->_demOffset >= g->_res->_dem.keyMaskLen) {
		if (s->chainLeft > 0) {
			/* end the run where next_checkpoint would: mainLoop
			 * breaks after this frame */
			g->_endLevel = true;
		} else {
			g_system->inp.quit = true;
		}
	}
}

/* Report pieces ------------------------------------------------------- */

static uint32_t fnv(uint32_t h, const void *data, uint32_t size) {
	const uint8_t *p = (const uint8_t *)data;
	for (uint32_t i = 0; i < size; ++i) {
		h = (h ^ p[i]) * 16777619u;
	}
	return h;
}

/* a pointer as its offset in whichever menu buffer holds it */
static uint32_t fnvPtr(uint32_t h, const Resource *res, const void *ptr) {
	int32_t v = -1;
	for (int i = 0; i < 2; ++i) {
		const Resource::DatMenuPart *p = &res->_menuParts[i];
		const uint8_t *q = (const uint8_t *)ptr;
		if (q && q >= p->ptr && q < p->ptr + p->size) {
			v = (int32_t)(q - p->ptr) + i * 0x1000000;
		}
	}
	return fnv(h, &v, sizeof(v));
}

static void printIo(const char *tag, const MonIoCounters &a, const MonIoCounters &b);

/* --menu: the menu's data loaded as the title screen loads it
 * (docs/menu.txt 3). The digest is of the buffers as set up and of
 * every pointer into them, the same however the data came. */
static int menuRun(Game *g, int frames) {
	MonIoCounters io0, io1, io2;
	MonHeapCounters heap;
	mon_io(&io0);
	Menu *m = new Menu(g, g->_paf, g->_res, g->_video);
	const uint32_t t0 = g_system->getTimeStamp();
	m->loadData();
	const uint32_t tTitle = g_system->getTimeStamp() - t0;
	const uint32_t titleDone = g->_res->_loadingLastDone;
	const uint32_t titleTotal = g->_res->_loadingLastTotal;
	mon_io(&io1);
	int frameBuffer1 = -1, frameAll = -1;
	for (int f = 0; f < frames; ++f) {
		m->drawTitleScreen(1);	/* Play, the title's default */
		m->pumpData();
		if (frameBuffer1 < 0 && m->_dataStage >= Menu::kData_Buffer1) {
			frameBuffer1 = f;
		}
		if (frameAll < 0 && m->_dataStage >= Menu::kData_All) {
			frameAll = f;
		}
		g_system->sleep(Menu::kDelayMs);
	}
	const uint32_t t1 = g_system->getTimeStamp();
	m->requireData(Menu::kData_All);
	const uint32_t tWait = g_system->getTimeStamp() - t1;
	mon_io(&io2);
	mon_heap(&heap);
	const Resource *res = g->_res;
	uint32_t h = 2166136261u;
	for (int i = 0; i < 2; ++i) {
		h = fnv(h, res->_menuParts[i].ptr, res->_menuParts[i].size);
	}
	const void *ptrs[] = {
		m->_titleSprites, m->_playerSprites, m->_titleBitmapData, m->_playerBitmapData,
		m->_cutscenesBitmaps, m->_cutscenesBitmapsData, m->_levelsBitmaps, m->_levelsBitmapsData,
		m->_iconsSprites, m->_iconsSpritesData, m->_optionsButtonSpritesData, m->_digitsData,
		m->_optionData, m->_soundData
	};
	for (unsigned i = 0; i < sizeof(ptrs) / sizeof(ptrs[0]); ++i) {
		h = fnvPtr(h, res, ptrs[i]);
	}
	for (int i = 0; i < Menu::kCheckpointLevelsCount; ++i) {
		h = fnvPtr(h, res, m->_checkpointsBitmaps[i]);
		h = fnvPtr(h, res, m->_checkpointsBitmapsData[i]);
	}
	for (int i = 0; i < Menu::kOptionsCount; ++i) {
		h = fnvPtr(h, res, m->_optionsBitmapData[i]);
		h = fnv(h, &m->_optionsBitmapSize[i], 4);
	}
	h = fnv(h, &m->_titleBitmapSize, 4);
	h = fnv(h, &m->_playerBitmapSize, 4);
	h = fnv(h, &m->_optionsButtonSpritesCount, 4);
	fprintf(_out, "MENU frames=%d title_ms=%u buffer1_frame=%d all_frame=%d wait_ms=%u "
	        "title_bytes=%u buffer1=%u buffer0=%u heap_peak=%u digest=%08x\n",
	        frames, tTitle, frameBuffer1, frameAll, tWait, m->_titleDataSize,
	        res->_menuParts[0].size, res->_menuParts[1].size, heap.peak, h);
	printIo("MENU_IO_TITLE", io0, io1);
	fprintf(_out, "LOADING what=title done=%u total=%u\n",
	        titleDone, titleTotal);
	printIo("MENU_IO_REST", io1, io2);
	g->_res->unloadDatMenuBuffers();
	delete m;
	fprintf(_out, "RESULT status=ok\n");
	return 0;
}

static void printArena(const char *tag) {
	ArenaStats st;
	arena_stats(&st);
	MonHeapCounters h;
	mon_heap(&h);
	fprintf(_out, "%s box_used=%u heap_live=%u blocks=%u overflows=%u", tag,
	        st.boxUsed, h.live, h.liveBlocks, st.overflows);
	for (int i = 0; i < kArenaPools; ++i) {
		fprintf(_out, " %s_used=%u %s_largest_free=%u", st.pool[i].name,
		        st.pool[i].used, st.pool[i].name, st.pool[i].largestFree);
	}
	fprintf(_out, "\n");
}

/* --then-menu: what sat_main.cpp's playGame() does when a game is left
 * - the level's data unloaded, the menu's loaded whole - so what the
 * run left in the box, and whether the menu still fits beside it. The
 * trace (--trace) is marked at each step, for the blocks still held. */
static void backToMenu(Game *g) {
	g->_res->unloadLevelData();
	mon_traceMark("back to the menu");
	printArena("BACK_TO_MENU");
	Menu *m = new Menu(g, g->_paf, g->_res, g->_video);
	m->loadData();
	m->requireData(Menu::kData_All);
	mon_traceMark("menu loaded");
	printArena("MENU_LOADED");
	g->_res->unloadDatMenuBuffers();
	delete m;
}

static void printIo(const char *tag, const MonIoCounters &a, const MonIoCounters &b) {
	fprintf(_out, "%s", tag);
	for (int c = 0; c < kMonCatCount; ++c) {
		const uint32_t bytes = b.bytes[c] - a.bytes[c];
		if (bytes != 0) {
			fprintf(_out, " %s_bytes=%u %s_reads=%u %s_seeks=%u",
			        g_monCatNames[c], bytes,
			        g_monCatNames[c], b.reads[c] - a.reads[c],
			        g_monCatNames[c], b.seeks[c] - a.seeks[c]);
		}
	}
	fprintf(_out, "\n");
}

static void reportPaf(Game *g, int num) {
	const PafHeader &h = _fs.pafHdr;
	const PafSample *p = _fs.pafSamples;
	const uint32_t n = _fs.pafSamplesCount;
	uint32_t total = 0, maxFrame = 0, peakWindow = 0, window = 0;
	uint32_t lo = 0;
	for (uint32_t i = 0; i < n; ++i) {
		total += p[i].bytes;
		if (i > 0 && p[i].bytes > maxFrame) {
			maxFrame = p[i].bytes;	/* frame 0 is the preload burst */
		}
		/* Bytes that had to arrive within any 1000 ms: frames whose
		 * clock lies in (t - 1000, t]. Frame 0 excluded likewise. */
		if (i > 0) {
			window += p[i].bytes;
			while (lo < i && (lo == 0 || p[i].clockMs - p[lo].clockMs >= 1000)) {
				if (lo > 0) {
					window -= p[lo].bytes;
				}
				++lo;
			}
			if (window > peakWindow) {
				peakWindow = window;
			}
		}
	}
	const uint32_t durationMs = n > 1 ? p[n - 1].clockMs - p[0].clockMs : 0;
	const uint32_t streamBytes = n > 0 ? total - p[0].bytes : 0;
	fprintf(_out, "PAF num=%d frames=%u frames_played=%u frame_ms=%u duration_ms=%u bytes=%u preload_bytes=%u "
	        "avg_bps=%u peak_1s_bytes=%u max_frame_bytes=%u video_blocks_max=%u audio_blocks_max=%u block_size=%u\n",
	        num, h.framesCount, n, h.frameDuration, durationMs, total, n > 0 ? p[0].bytes : 0,
	        durationMs ? (uint32_t)((uint64_t)streamBytes * 1000 / durationMs) : 0,
	        peakWindow, maxFrame, h.maxVideoFrameBlocksCount, h.maxAudioFrameBlocksCount, h.readBufferSize);
}

/* Setup, as main.cpp does it ------------------------------------------ */

static void lockAudio(int flag) {
	if (flag) {
		g_system->lockAudio();
	} else {
		g_system->unlockAudio();
	}
}

static void mixAudio(void *userdata, int16_t *buf, int len) {
	((Game *)userdata)->mixAudio(buf, len);
}

static int parseLevel(const char *arg) {
	if (arg[0] >= '0' && arg[0] <= '9') {
		return atoi(arg);
	}
	for (int i = 0; _levelNames[i]; ++i) {
		if (strcmp(_levelNames[i], arg) == 0) {
			return i;
		}
	}
	return -1;
}

int main(int argc, char *argv[]) {
	const char *dataPath = ".";
	const char *savePath = ".";
	const char *reportPath = 0;
	const char *tracePath = 0;
	const char *shotPath = 0;
	const char *wavDir = 0;
	const char *pcm8Dir = 0;
	const char *mixWav = 0;
	Mode mode = kMode_None;
	int level = 0;
	int checkpoint = 0;
	int pafNum = -1;
	uint32_t frames = 1000;
	uint32_t visitInterval = 0;
	bool analyze = false;
	const char *replayPath = 0;
	enum { kMaxChain = 64 };
	const char *replayPaths[kMaxChain];
	int replayCount = 0;
	bool evict = false;
	bool cutscenes = false;
	bool thenMenu = false;
	bool poison = false;
	bool soundCache = false;
	bool arena = false;
	uint32_t arenaShift = 0;
	MonReplayInfo replay;
	memset(&replay, 0, sizeof(replay));
	int sites = 40;
	int cheats = 0;
	int menuFrames = 0;
	g_debugMask = 0;
	g_preloadSssPcm = g_preloadLvlBackgroundData = true;

	while (1) {
		static struct option options[] = {
			{ "datapath",      required_argument, 0, 1 },
			{ "savepath",      required_argument, 0, 2 },
			{ "list",          no_argument,       0, 3 },
			{ "level",         required_argument, 0, 4 },
			{ "checkpoint",    required_argument, 0, 5 },
			{ "frames",        required_argument, 0, 6 },
			{ "visit-screens", required_argument, 0, 7 },
			{ "demo",          no_argument,       0, 8 },
			{ "paf",           required_argument, 0, 9 },
			{ "report",        required_argument, 0, 10 },
			{ "trace",         required_argument, 0, 11 },
			{ "shot",          required_argument, 0, 12 },
			{ "sites",         required_argument, 0, 13 },
			{ "cheats",        required_argument, 0, 14 },
			{ "debug",         required_argument, 0, 15 },
			{ "preload",       required_argument, 0, 16 },
			{ "analyze",       no_argument,       0, 17 },
			{ "replay",        required_argument, 0, 18 },
			{ "evict",         no_argument,       0, 19 },
			{ "poison",        no_argument,       0, 20 },
			{ "sound-cache",   no_argument,       0, 21 },
			{ "wav",           required_argument, 0, 22 },
			{ "arena",         no_argument,       0, 23 },
			{ "arena-shift",   required_argument, 0, 24 },
			{ "pcm8",          required_argument, 0, 25 },
			{ "mixwav",        required_argument, 0, 26 },
			{ "menu",          required_argument, 0, 27 },
			{ "cd",            required_argument, 0, 28 },
			{ "warp-all",      required_argument, 0, 29 },
			{ "cutscenes",     no_argument,       0, 30 },
			{ "then-menu",     no_argument,       0, 31 },
			{ "new-fill",      required_argument, 0, 32 },
			{ 0, 0, 0, 0 }
		};
		int index;
		const int c = getopt_long(argc, argv, "", options, &index);
		if (c == -1) {
			break;
		}
		switch (c) {
		case 1: dataPath = optarg; break;
		case 2: savePath = optarg; break;
		case 3: mode = kMode_List; break;
		case 4:
			mode = kMode_Level;
			level = parseLevel(optarg);
			break;
		case 5: checkpoint = atoi(optarg); break;
		case 6: frames = (uint32_t)atoi(optarg); break;
		case 7: visitInterval = (uint32_t)atoi(optarg); break;
		case 8: mode = kMode_Demo; break;
		case 9:
			mode = kMode_Paf;
			pafNum = atoi(optarg);
			break;
		case 10: reportPath = optarg; break;
		case 11: tracePath = optarg; break;
		case 12: shotPath = optarg; break;
		case 13: sites = atoi(optarg); break;
		case 14: cheats = atoi(optarg); break;
		case 15: g_debugMask = atoi(optarg); break;
		case 17:
			analyze = true;
			break;
		case 18:
			mode = kMode_Replay;
			if (replayCount < kMaxChain) {
				replayPaths[replayCount++] = optarg;
			}
			replayPath = replayPaths[0];
			break;
		case 19: evict = true; break;
		case 20: poison = true; break;
		case 21: soundCache = true; break;
		case 22: wavDir = optarg; break;
		case 23: arena = true; break;
		case 24: arenaShift = (uint32_t)strtoul(optarg, 0, 16); break;
		case 25: pcm8Dir = optarg; break;
		case 26: mixWav = optarg; break;
		case 27:
			mode = kMode_Menu;
			menuFrames = atoi(optarg);
			break;
		case 30:
			cutscenes = true;
			break;
		case 31:
			thenMenu = true;
			break;
		case 32:
			g_monNewFill = (uint8_t)strtoul(optarg, 0, 16);
			break;
		case 29:
			mode = kMode_WarpAll;
			_fs.warpFrames = (uint32_t)atoi(optarg);
			break;
		case 28: {
				const char *comma = strchr(optarg, ',');
				cdModel_setSpeed((uint32_t)atoi(optarg), comma ? (uint32_t)atoi(comma + 1) : 1000);
			}
			break;
		case 16:
			g_preloadSssPcm = strcmp(optarg, "all") == 0 || strcmp(optarg, "pcm") == 0;
			g_preloadLvlBackgroundData = strcmp(optarg, "all") == 0 || strcmp(optarg, "bg") == 0;
			if (!g_preloadSssPcm && !g_preloadLvlBackgroundData && strcmp(optarg, "none") != 0) {
				fprintf(stdout, _usage, argv[0]);
				return 1;
			}
			break;
		default:
			fprintf(stdout, _usage, argv[0]);
			return 1;
		}
	}
	if (mode == kMode_None && !pcm8Dir) {
		fprintf(stdout, _usage, argv[0]);
		return 1;
	}
	_out = stdout;
	if (reportPath) {
		_out = fopen(reportPath, "w");
		if (!_out) {
			fprintf(stderr, "Unable to write '%s'\n", reportPath);
			return 1;
		}
	}

	if (arena) {
		arena_init(kArenaFailHost, arenaShift);
	}
	mon_trackInit(tracePath);
	FileSystem *fs = cdModel_create(FileSystem_POSIX_create(dataPath, savePath));
	if (mode == kMode_Replay) {
		if (!mon_replayLoad(replayPath, &replay)) {
			fprintf(_out, "RESULT status=bad_replay\n");
			return 1;
		}
		/* the recording's cheats change the game, so they replay too */
		if (replay.ours) {
			cheats = replay.cheats;
		}
		fs = mon_replayFileSystem(fs, replayPath);
	}
	Game *g = new Game(fs, cheats);
	mon_setPoison(poison);
	g_evictLvlBackgroundData = evict;
	if (soundCache) {
		mon_cacheEnable(g);
		mon_setMixHook(mon_cacheTick);
	}
	g->_res->loadSetupDat();
	g_system->init("hode_mon", Video::W, Video::H, false, false, g->_res->_isPsx);
	g->_mix._lock = lockAudio;
	AudioCallback cb;
	cb.proc = mixAudio;
	cb.userdata = g;
	g_system->startAudio(cb);
	g->loadSetupCfg(false);

	if (mode == kMode_List) {
		for (int i = 0; _levelNames[i]; ++i) {
			fprintf(_out, "LEVEL num=%d name=%s checkpoints=%d setup_dat=%d\n", i, _levelNames[i],
			        checkpointsCount(g, i), g->_res->_datHdr.levelCheckpointsCount[i]);
		}
		fprintf(_out, "PAFS max=%d skip=%d\n", PafPlayer::kMaxVideosCount, g->_paf->_skipCutscenes ? 1 : 0);
		fprintf(_out, "RESULT status=ok\n");
		return 0;
	}

	fprintf(_out, "HODE_MON version=1\n");
	fprintf(_out, "SIZEOF Game=%u Resource=%u Video=%u PafPlayer=%u Level=%u pointer=%u\n",
	        (unsigned)sizeof(Game), (unsigned)sizeof(Resource), (unsigned)sizeof(Video),
	        (unsigned)sizeof(PafPlayer), (unsigned)sizeof(Level), (unsigned)sizeof(void *));

	MonHeapCounters heapBase;
	MonIoCounters ioBase;
	mon_heap(&heapBase);
	mon_io(&ioBase);
	fprintf(_out, "SETUP heap_live=%u heap_peak=%u heap_blocks=%u largest=%u largest_site=%s:%d\n",
	        heapBase.live, heapBase.peak, heapBase.liveBlocks, heapBase.largest,
	        heapBase.largestFile ? baseName(heapBase.largestFile) : "-", heapBase.largestLine);
	{
		MonIoCounters zero;
		memset(&zero, 0, sizeof(zero));
		printIo("SETUP_IO", zero, ioBase);
	}
	mon_heapResetPeak();
	mon_traceMark("setup done");

	memset(&_fs, 0, sizeof(_fs));
	_fs.game = g;
	_fs.mode = mode;
	_fs.first = true;
	_fs.visitInterval = visitInterval;
	_fs.analyze = analyze && (mode == kMode_Level || mode == kMode_Demo || mode == kMode_Replay);
	if (_fs.analyze) {
		mon_resStart();
	}
	if (mode == kMode_Menu) {
		return menuRun(g, menuFrames);
	}
	if (pcm8Dir && mode == kMode_None) {
		/* SETUP.DAT's sound set, the menu's: loaded as the menu does */
		g->_res->loadDatMenuBuffers();
		const int n = mon_pcm8Export(g, pcm8Dir, "SETUP.S8");
		g->_res->unloadDatMenuBuffers();
		fprintf(_out, "PCM8 dir=%s file=SETUP.S8 written=%d\n", pcm8Dir, n);
		fprintf(_out, "RESULT status=%s\n", n < 0 ? "pcm8_failed" : "ok");
		return n < 0 ? 1 : 0;
	}
	if (pcm8Dir) {
		/* every sample converted by the first frame, then stop */
		_fs.pcm8Dir = pcm8Dir;
		g_preloadSssPcm = true;
		frames = 1;
		visitInterval = 0;
		_fs.visitInterval = 0;
	}
	if (wavDir && mode == kMode_Level) {
		/* every sample decompressed by the first frame, then stop */
		_fs.wavDir = wavDir;
		g_preloadSssPcm = true;
		frames = 1;
		visitInterval = 0;
		_fs.visitInterval = 0;
	}
	if (_fs.analyze) {
		/* every size must be known, so everything is loaded */
		g_preloadSssPcm = g_preloadLvlBackgroundData = true;
	}
	mon_setFrameHook(frameHook, &_fs);
	if (mixWav && !mon_mixWavOpen(mixWav)) {
		fprintf(stderr, "cannot write %s\n", mixWav);
	}

	const char *status = "ok";
	switch (mode) {
	case kMode_Level:
		if (level < 0 || level >= kLvl_test) {
			status = "bad_level";
			break;
		}
		if (checkpoint < 0 || checkpoint >= checkpointsCount(g, level)) {
			status = "bad_checkpoint";
			break;
		}
		fprintf(_out, "RUN mode=level level=%d name=%s checkpoint=%d frames=%u visit=%u preload_pcm=%d preload_bg=%d\n",
		        level, _levelNames[level], checkpoint, frames, visitInterval,
		        g_preloadSssPcm ? 1 : 0, g_preloadLvlBackgroundData ? 1 : 0);
		/* --cutscenes: on, if HOD.PAF is there, and the run started as
		 * a new game's is, so that checkpoint 0 plays the level's
		 * opening cutscene (Game::mainLoop()) */
		if (cutscenes && g->_paf->_skipCutscenes) {
			fprintf(stderr, "WARNING: --cutscenes but HOD.PAF is missing\n");
		}
		if (!cutscenes) {
			g->_paf->_skipCutscenes = true;
		}
		if (cutscenes) {
			fprintf(_out, "CUTSCENES on=%d\n", g->_paf->_skipCutscenes ? 0 : 1);
		}
		mon_setFrameLimit(visitInterval ? 0 : frames);
		g->mainLoop(level, checkpoint, !cutscenes);
		break;
	case kMode_WarpAll: {
		/* main.cpp's and sat_main.cpp's loop: a run ended by
		 * next_checkpoint starts the next checkpoint, or level, fresh */
		g->_paf->_skipCutscenes = true;
		mon_setFrameLimit(0);
		int lvl = 0, cp = 0;
		bool changed = false;
		while (lvl < kLvl_test) {
			_fs.warpCount = 0;
			g->mainLoop(lvl, cp, changed);
			ArenaStats st;
			arena_stats(&st);
			MonHeapCounters h;
			mon_heap(&h);
			fprintf(_out, "WARP level=%s checkpoint=%d box_used=%u box_peak=%u overflows=%u heap_live=%u blocks=%u\n",
			        _levelNames[lvl], cp, st.boxUsed, st.boxPeak, st.overflows, h.live, h.liveBlocks);
			fflush(_out);
			if (!g->_warp) {
				break;
			}
			g->_warp = false;
			lvl = g->_warpLevel;
			cp = g->_warpCheckpoint;
			changed = true;
		}
		break;
	}
	case kMode_Demo:
		fprintf(_out, "RUN mode=demo\n");
		g->_paf->_skipCutscenes = true;
		g->_playDemo = true;
		mon_setFrameLimit(frames);
		g->mainLoop(0, 0, true);
		break;
	case kMode_Replay: {
		if (replay.level >= kLvl_test || replay.checkpoint >= checkpointsCount(g, replay.level)) {
			status = "bad_replay";
			break;
		}
		/* cutscenes play when the recording's did: one's end resets
		 * every sound, which the game's later random draws depend on
		 * (rec_format.h). Headless, on the virtual clock, they cost
		 * only decoding time. */
		const bool pafAvailable = !g->_paf->_skipCutscenes;
		if (!replay.cutscenes) {
			g->_paf->_skipCutscenes = true;
		} else if (g->_paf->_skipCutscenes) {
			fprintf(stderr, "WARNING: the recording played cutscenes but HOD.PAF is missing\n");
		}
		fprintf(_out, "RUN mode=replay file=%s level=%d name=%s checkpoint=%d frames=%u cheats=%u checksums=%u "
		        "cutscenes=%d evict=%d\n",
		        baseName(replayPath), replay.level, _levelNames[replay.level], replay.checkpoint,
		        replay.frames, replay.cheats, replay.checksums, g->_paf->_skipCutscenes ? 0 : 1, evict ? 1 : 0);
		/* upstream's demo player: level, checkpoint, seed and rounds
		 * all come from the recording (Game::mainLoop) */
		g->_playDemo = true;
		mon_setFrameLimit(0);
		for (int r = 0; r < replayCount; ++r) {
			if (r > 0) {
				/* the next run in the same game, as after next_checkpoint */
				if (!mon_replayLoad(replayPaths[r], &replay)) {
					status = "bad_replay";
					break;
				}
				mon_replaySetPath(replayPaths[r]);
				g->_cheats = replay.cheats;
				if (!pafAvailable) {
					/* no HOD.PAF: cutscenes stay off */
				} else {
					g->_paf->_skipCutscenes = !replay.cutscenes;
				}
				fprintf(_out, "RUN mode=replay file=%s level=%d name=%s checkpoint=%d frames=%u cheats=%u checksums=%u "
				        "chained=%d\n", baseName(replayPaths[r]), replay.level, _levelNames[replay.level],
				        replay.checkpoint, replay.frames, replay.cheats, replay.checksums, r);
			}
			_fs.chainLeft = replayCount - 1 - r;
			g->mainLoop(replay.level, replay.checkpoint, r > 0);
			if (_fs.chainLeft > 0) {
				mon_replayReport(_out);
			}
			if (g_system->inp.quit) {
				break;
			}
		}
		break;
	}
	case kMode_Paf:
		if (pafNum < 0 || pafNum >= PafPlayer::kMaxVideosCount) {
			status = "bad_paf";
			break;
		}
		if (g->_paf->_skipCutscenes) {
			status = "no_paf_file";
			break;
		}
		fprintf(_out, "RUN mode=paf paf=%d\n", pafNum);
		mon_setFrameLimit(0);
		g->_paf->load(pafNum);
		if (g->_paf->_videoNum != pafNum) {
			status = "paf_unavailable";
			break;
		}
		g->_paf->play(pafNum);
		reportPaf(g, pafNum);
		g->_paf->unload(pafNum);
		break;
	default:
		break;
	}

	if (thenMenu && (mode == kMode_Level || mode == kMode_WarpAll || mode == kMode_Replay)) {
		backToMenu(g);
	}
	if (_fs.analyze && !_fs.first) {
		mon_resReport(g, _out, _fs.heapAtFirstFrame.live);
	}
	mon_replayReport(_out);
	mon_cacheReport(_out);
	mon_mixWavClose();
	if (_fs.pcm8Dir) {
		fprintf(_out, "PCM8 dir=%s written=%d\n", _fs.pcm8Dir, _fs.pcm8Written);
		if (_fs.pcm8Written < 0) {
			status = "pcm8_failed";
		}
	}
	if (_fs.wavDir) {
		fprintf(_out, "WAV dir=%s written=%d\n", _fs.wavDir, _fs.wavWritten);
		if (_fs.wavWritten < 0) {
			status = "wav_failed";
		}
	}

	MonHeapCounters heap;
	MonIoCounters io;
	mon_heap(&heap);
	mon_io(&io);
	if (mode == kMode_Level || mode == kMode_Demo || mode == kMode_Replay) {
		if (!_fs.first) {
			fprintf(_out, "LOAD heap_live=%u heap_blocks=%u\n", _fs.heapAtFirstFrame.live, _fs.heapAtFirstFrame.liveBlocks);
			printIo("LOAD_IO", ioBase, _fs.ioAtFirstFrame);
		}
		printIo("RUN_IO", _fs.first ? ioBase : _fs.ioAtFirstFrame, io);
	}
	mon_reportSites(_out, sites);
	if (arena) {
		ArenaStats st;
		arena_stats(&st);
		fprintf(_out, "ARENA box_peak=%u", st.boxPeak);
		for (int i = 0; i < kArenaPools; ++i) {
			fprintf(_out, " %s_size=%u %s_peak=%u %s_end=%u %s_largest_free=%u", st.pool[i].name, st.pool[i].size,
			        st.pool[i].name, st.pool[i].peak, st.pool[i].name, st.pool[i].used, st.pool[i].name, st.pool[i].largestFree);
		}
		fprintf(_out, " outside_peak=%u overflows=%u overflow_peak=%u first_overflow=%u first_overflow_free=%u\n",
		        st.outsidePeak, st.overflows, st.overflowPeak, st.firstOverflowSize, st.firstOverflowFree);
	}
	if (shotPath) {
		mon_writeFrameBmp(shotPath);
	}
	/* the last loading session's bytes against its total (docs/menu.txt
	   4): equal, but for the reads skipped by a seek */
	if (g->_res->_loadingLastTotal != 0) {
		fprintf(_out, "LOADING what=level done=%u total=%u\n",
		        g->_res->_loadingLastDone, g->_res->_loadingLastTotal);
	}
	fprintf(_out, "RESULT status=%s frames=%u clock_ms=%u heap_base=%u heap_peak=%u heap_peak_blocks=%u heap_end=%u "
	        "largest=%u largest_site=%s:%d screen_loads=%u\n",
	        status, mon_framesRun(), mon_clockMs(), heapBase.live, heap.peak, heap.peakBlocks, heap.live,
	        heap.largest, heap.largestFile ? baseName(heap.largestFile) : "-", heap.largestLine, _fs.screenLoads);
	mon_trackShutdown();
	if (_out != stdout) {
		fclose(_out);
	}
	/* The Game is not torn down: exit is the end of the measurement,
	 * and upstream's destructors are not what is being measured. */
	return strcmp(status, "ok") == 0 ? 0 : 1;
}
