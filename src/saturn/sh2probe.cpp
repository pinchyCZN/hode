/*
 * SH-2 link probe: measures code and static data, runs nothing.
 *
 * Links the engine for the SH-2 the way a Saturn build would reach it.
 * main() makes the calls upstream main.cpp makes - Game, SETUP.DAT,
 * the loading screen, the menu, the level loop, the mixer - so
 * --gc-sections keeps exactly the engine code the game can reach. The
 * System and FileSystem here are empty stand-ins; their size is not
 * the port's.
 *
 * operator new/delete and __cxa_pure_virtual are defined here because
 * libsupc++'s versions throw std::bad_alloc, and linking them pulls in
 * the C++ exception unwinder, which a Saturn build has no use for.
 */

#include "fs.h"
#include "game.h"
#include "menu.h"
#include "paf.h"
#include "resource.h"
#include "system.h"
#include "util.h"
#include "video.h"

struct System_Probe : System {
	virtual void init(const char *, int, int, bool, bool, bool) {}
	virtual void destroy() {}
	virtual void setScaler(const char *, int) {}
	virtual void setGamma(float) {}
	virtual void setPalette(const uint8_t *, int, int) {}
	virtual void clearPalette() {}
	virtual void copyRect(int, int, int, int, const uint8_t *, int) {}
	virtual void copyYuv(int, int, const uint8_t *, int,
	                     const uint8_t *, int, const uint8_t *, int) {}
	virtual void fillRect(int, int, int, int, uint8_t) {}
	virtual void copyRectWidescreen(int, int, const uint8_t *,
	                                const uint8_t *) {}
	virtual void shakeScreen(int, int) {}
	virtual void updateScreen(bool) {}
	virtual void processEvents() {}
	virtual void sleep(int) {}
	virtual uint32_t getTimeStamp() { return 0; }
	virtual void startAudio(AudioCallback) {}
	virtual void stopAudio() {}
	virtual void lockAudio() {}
	virtual void unlockAudio() {}
	virtual AudioCallback setAudioCallback(AudioCallback cb) { return cb; }
};

static System_Probe _system;
System *const g_system = &_system;

void System_earlyInit() {}
void System_printLog(FILE *, const char *) {}
void System_fatalError(const char *) { for (;;) {} }
bool System_hasCommandLine() { return false; }

struct FileSystem_Probe : FileSystem {
	virtual FILE *openAssetFile(const char *name) { return fopen(name, "rb"); }
	virtual FILE *openSaveFile(const char *name, bool write) {
		return fopen(name, write ? "wb" : "rb");
	}
	virtual int closeFile(FILE *fp) { return fclose(fp); }
};

void *operator new(size_t size) { return malloc(size); }
void *operator new[](size_t size) { return malloc(size); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }
extern "C" void __cxa_pure_virtual() { for (;;) {} }

/* The memory box's pools (arena.h): the Saturn's own RAM. Never run. */
void *arena_platformReserve(int num, uint32_t, uint32_t) {
	static const uintptr_t kBase[] = { 0x06060000, 0x00200000, 0x22400000 };
	return (void *)kBase[num];
}

/* The recording hooks (rec_format.h); a Saturn build supplies its own. */
void rec_levelStart(Game *, int) {}
void rec_frame(Game *) {}
void rec_levelEnd(Game *) {}

static void mixAudio(void *userdata, int16_t *buf, int len) {
	((Game *)userdata)->mixAudio(buf, len);
}

static int probeMain() {
	FileSystem *fs = new FileSystem_Probe;
	Game *g = new Game(fs, 0);
	g->_res->loadSetupDat();
	g_system->init("", Video::W, Video::H, false, false, false);
	AudioCallback cb;
	cb.proc = mixAudio;
	cb.userdata = g;
	g_system->startAudio(cb);
	g->displayLoadingScreen();
	g->loadSetupCfg(true);
	Menu *m = new Menu(g, g->_paf, g->_res, g->_video);
	if (m->mainLoop()) {
		for (int level = 0; level < kLvl_test; ++level) {
			g->mainLoop(level, 0, level != 0);
			g->saveSetupCfg();
		}
	}
	delete m;
	delete g;
	delete fs;
	return 0;
}

/*
 * Entry point. Linked with -nostartfiles: the toolchain's crt1.o is
 * for the GNU simulator, and a Saturn build brings its own start-up
 * and linker script, so neither belongs in the measurement.
 */
extern "C" void start() {
	probeMain();
	for (;;) {}
}
