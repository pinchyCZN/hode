/*
 * hode_sat's status block, g_satStatus, read by tools/kronos.py
 * ("status"). Keep the layout; new fields go at the end.
 */

#ifndef SAT_STATUS_H__
#define SAT_STATUS_H__

#include <stdint.h>

enum {
	kSatMagicGame = 0x4847414D,	/* 'HGAM' */
	kSatPhaseCd = 1,		/* reading the disc's directory */
	kSatPhaseSetup,			/* the engine and SETUP.DAT */
	kSatPhaseLevel,			/* in a level's main loop */
	kSatPhaseMenu,			/* the title screen and its menus */
	kSatPhaseCutscene,		/* sat_build.py --cutscene: one at boot */
	kSatPhaseHalted = 0xDEAD	/* a fatal error: see the log */
};

struct SatGameStatus {
	uint32_t magic;
	uint32_t phase;
	uint32_t level;
	uint32_t frames;	/* game frames, 80 ms each, since the start */
	uint32_t workUs;	/* the last frame's work, without its sleep */
	uint32_t maxWorkUs;	/* the most of any frame of this level */
	uint32_t sumWorkMs;	/* all frames of this level, for the mean */
	uint32_t levelFrames;	/* frames of this level */
	uint32_t cdSectors;	/* read from the disc since the start */
	uint32_t cdMs;		/* time spent reading them */
	uint32_t boxUsedKb;	/* the memory box in use, and its peak */
	uint32_t boxPeakKb;
	uint32_t pad;		/* buttons held, sat_hw.h kSatPad* */
	/* a replay (REPLAY.DEM on the disc): frames played and checked
	   against the PC's checksums, those that differed, the first */
	uint32_t replay;	/* 1 while a replay plays, 2 when it ended */
	uint32_t replayFrames;
	uint32_t replayChecked;
	uint32_t replayMismatches;
	uint32_t replayFirstMismatch;	/* 0xFFFFFFFF: none */
	/* the sounds the mixer's queue held in the last frame, and the most
	   in any: what the SCSP's voices will play (system_saturn.cpp) */
	uint32_t voices;
	uint32_t voicesMax;
	/* the SCSP (sat_scsp.h): sounds not played for want of room or a
	   voice, sound RAM in use, KB copied into it, the most one frame
	   spent copying */
	uint32_t scspMisses;
	uint32_t scspResidentKb;
	uint32_t scspUploadKb;
	uint32_t scspUploadUsMax;
	/* the last frame's wait for the vertical blank, to show it */
	uint32_t vsyncWaitUs;
	/* sectors read ahead in the frames' idle waits, and those a read
	   then took from that cache (sat_cd.h) */
	uint32_t cdPrefetched;
	uint32_t cdCacheHits;
};

/* Video RAM bank B, which nothing shows, holds what work RAM has no room
   for: a replay's expected checksums, one 32-bit word a frame; the
   loading picture, decoded once at boot (system_saturn.cpp); and each
   game frame's work in ms, one byte a frame (255: 255 or more), by
   g_satStatus.frames. tools/kronos.py reads them. */
#define SAT_VRAM_CHECKSUMS	((volatile uint32_t *)0x25E40000u)
#define SAT_VRAM_PICTURE	((uint8_t *)0x25E64000u)
#define SAT_VRAM_FRAMELOG	((volatile uint8_t *)0x25E70000u)
enum {
	kSatMaxChecksums = 0x24000 / 4,	/* 36864 frames */
	kSatPictureSize = 256 * 192,	/* to 25E70000H */
	kSatFrameLogSize = 0xF000	/* 61440 frames */
};

extern "C" SatGameStatus g_satStatus;

#endif /* SAT_STATUS_H__ */
