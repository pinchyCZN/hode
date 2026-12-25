/*
 * Input recordings: hode_pc writes them, hode_mon replays them.
 *
 * A recording is a valid REC1 file, the format of the game's own
 * attract-mode demo HOD.DEM, so upstream's demo player replays it
 * unchanged (Resource::loadHodDem, Game::levelMainLoop). Little-endian:
 *
 *   u32 'REC1'          tag
 *   u32 'HMON'          ours; upstream skips this word
 *   u32 seed            Random::_rndSeed before initTable()
 *   u32 frames          N
 *   u8  level, checkpoint, difficulty, rounds
 *   u32 cheats          ours; upstream skips this word
 *   u32 version         ours; upstream skips this word. Bits 0-7 the
 *                       version; from 2, bit 8 set if cutscenes played
 *                       (version 1 files: they did)
 *   u8  action[N], direction[N]   Andy's key masks, one per frame
 *   u32 'CHK1', u32 N, u32 checksum[N]   ours; upstream stops before
 *
 * The checksum is taken once per frame at the same point in both
 * builds - right after the key masks are applied - over the state
 * that shows a replay has gone its own way. See docs/hode_mon.txt 3.
 *
 * Whether cutscenes play is part of the run: a cutscene's end callback
 * resets every sound (Game::resetSound, via gamePafCallback), and the
 * sound scripts draw on the game's random generator. So the replay
 * plays them when the recording did; how long one ran does not matter,
 * as no game frame passes during it.
 */

#ifndef REC_FORMAT_H__
#define REC_FORMAT_H__

#include "game.h"
#include "level.h"
#include "resource.h"

enum {
	kRecTag = 0x31434552,		/* 'REC1' */
	kRecOurs = 0x4E4F4D48,		/* 'HMON' */
	kRecChecksumTag = 0x314B4843,	/* 'CHK1' */
	kRecVersion = 2,
	kRecVersionMask = 0xFF,
	kRecFlagCutscenes = 0x100,
	kRecHeaderSize = 28
};

static inline uint32_t recFnv(uint32_t h, uint32_t v) {
	for (int i = 0; i < 4; ++i) {
		h ^= (v >> (i * 8)) & 255;
		h *= 16777619u;
	}
	return h;
}

static inline uint32_t recChecksum(const Game *g) {
	uint32_t h = 2166136261u;
	const LvlObject *a = g->_andyObject;
	if (a) {
		h = recFnv(h, (uint32_t)a->xPos);
		h = recFnv(h, (uint32_t)a->yPos);
		h = recFnv(h, a->screenNum);
		h = recFnv(h, a->anim | (a->frame << 16));
		h = recFnv(h, a->spriteNum);
	}
	h = recFnv(h, g->_res->_currentScreenResourceNum);
	h = recFnv(h, g->_rnd._rndSeed);
	h = recFnv(h, g->_level ? g->_level->_checkpoint : 0xFF);
	return h;
}

/* Hooks in game.cpp under HODE_REC; each build supplies its own. */
void rec_levelStart(Game *g, int rounds);
void rec_frame(Game *g);
void rec_levelEnd(Game *g);

#endif /* REC_FORMAT_H__ */
