/*
 * hode_mon - headless measurement build.
 *
 * Interface between the counting layer (mon_track.cpp), the headless
 * System (system_mon.cpp) and the driver (mon_main.cpp). See
 * docs/hode_mon.txt for what is measured and the report format.
 */

#ifndef MON_H__
#define MON_H__

#include <stdio.h>
#include <stdint.h>

/* Data file categories; reads are summed per category. */
enum {
	kMonCat_PAF,
	kMonCat_LVL,
	kMonCat_SSS,
	kMonCat_MST,
	kMonCat_DAT,	/* SETUP.DAT */
	kMonCat_DEM,
	kMonCat_OTHER,
	kMonCatCount
};

struct MonIoCounters {
	uint32_t bytes[kMonCatCount];
	uint32_t reads[kMonCatCount];
	uint32_t seeks[kMonCatCount];	/* reads not contiguous with the last */
};

struct MonHeapCounters {
	uint32_t live;		/* bytes currently allocated */
	uint32_t peak;		/* high-water mark of live */
	uint32_t liveBlocks;
	uint32_t peakBlocks;
	uint32_t allocs;	/* calls that allocated */
	uint32_t largest;	/* largest single block */
	const char *largestFile;
	int largestLine;
};

extern const char *const g_monCatNames[kMonCatCount];

/* Counting layer. */
void mon_trackInit(const char *tracePath);
void mon_trackShutdown();
void mon_heap(MonHeapCounters *out);
void mon_heapResetPeak();
void mon_io(MonIoCounters *out);
void mon_traceMark(const char *fmt, ...);
/* SITE lines: per allocation site, live bytes at the heap peak. */
void mon_reportSites(FILE *fp, int maxSites);

/* Freed blocks are filled with 0xDB first, so use after free shows. */
void mon_setPoison(bool on);

/* Replay (mon_replay.cpp). */
struct FileSystem;
struct MonReplayInfo {
	bool ours;		/* written by hode_pc: has cheats, checksums */
	uint32_t frames;
	uint8_t level, checkpoint, difficulty, rounds;
	uint32_t cheats;
	uint32_t checksums;
	bool cutscenes;		/* cutscenes played in the recorded run */
};
bool mon_replayLoad(const char *path, MonReplayInfo *info);
FileSystem *mon_replayFileSystem(FileSystem *inner, const char *path);
/* the recording HOD.DEM answers with, for the next one of a chain */
void mon_replaySetPath(const char *path);
void mon_replayReport(FILE *out);

/* Sound cache simulation (mon_soundcache.cpp). */
struct Game;
void mon_cacheEnable(Game *g);
void mon_cacheTick();
void mon_cacheFrame();
void mon_cacheReport(FILE *out);

/* mon_wav.cpp: --wav, every sample of the level as a WAV; returns the
 * count written, or -1 */
int mon_wavDump(Game *g, const char *dir, const char *levelName);

/* mon_pcm8.cpp: --pcm8, the sound set's samples, converted, as DIR/NAME
 * (an .S8 file for the Saturn's disc); returns the count written, or -1 */
int mon_pcm8Export(Game *g, const char *dir, const char *name);

/* Headless System. */
void mon_setMixHook(void (*proc)());	/* before every audio pull */
/* During a level: one 80 ms frame of audio per game frame. */
void mon_frameAudioBegin();
/* --mixwav (system_mon.cpp) */
bool mon_mixWavOpen(const char *path);
void mon_mixWavClose();
void mon_frameAudioTick();
void mon_frameAudioEnd();
uint32_t mon_clockMs();
void mon_setFrameLimit(uint32_t frames);	/* 0: no limit */
uint32_t mon_framesRun();
/* Per-frame hook installed by the driver; called from processEvents. */
void mon_setFrameHook(void (*proc)(void *), void *userdata);
bool mon_writeFrameBmp(const char *path);

#endif /* MON_H__ */
