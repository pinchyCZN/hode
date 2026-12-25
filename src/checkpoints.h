/*
 * How many checkpoints a level really has.
 *
 * SETUP.DAT's levelCheckpointsCount can exceed the level's own
 * CheckpointData table (level*_*.cpp) - 17 for dark, whose table has 1 -
 * and Level::getCheckpointData() does not bounds-check, so a checkpoint
 * is valid only below both. Shared by hode_mon and hode_pc.
 */

#ifndef CHECKPOINTS_H__
#define CHECKPOINTS_H__

#include "game.h"
#include "resource.h"

static const int kLevelCheckpointTables[] = { 8, 5, 10, 5, 6, 3, 9, 12, 1 };

static inline int levelCheckpointsCount(const Game *g, int level) {
	if (level < 0 || level >= kLvl_test) {
		return 0;
	}
	const int dat = g->_res->_datHdr.levelCheckpointsCount[level];
	const int table = kLevelCheckpointTables[level];
	return dat < table ? dat : table;
}

#endif /* CHECKPOINTS_H__ */
