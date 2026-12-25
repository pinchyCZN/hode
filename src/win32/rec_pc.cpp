/*
 * hode_pc input recorder: one REC1 file per level played.
 *
 * Opt in: hode.ini [engine] record=1. Every Game::mainLoop() run - a
 * level from a checkpoint, until it is finished or quit - becomes one
 * recording, written when the run ends.
 * Files go to %HODE_REC_DIR% (Visual Studio sets it to <repo>\recordings)
 * or to .\recordings, named <level>_cp<checkpoint>_<date>_<time>.dem.
 * The format is rec_format.h; hode_mon --replay plays them back.
 */

#include <direct.h>
#include <time.h>
#include "rec_format.h"
#include "pc_settings.h"
#include "paf.h"

static const char *const kLevelNames[] = {
	"rock", "fort", "pwr1", "isld", "lava", "pwr2", "lar1", "lar2", "dark"
};

struct Recording {
	bool active;
	uint32_t seed;
	uint8_t level, checkpoint, difficulty, rounds;
	uint32_t cheats;
	bool cutscenes;
	uint32_t count, capacity;
	uint8_t *action;
	uint8_t *direction;
	uint32_t *checksum;
};

static Recording _rec;

/* system_sdl2.cpp: one frame of audio per game frame. */
void sdl2_frameAudioBegin();
void sdl2_frameAudioTick();
void sdl2_frameAudioEnd();

void rec_levelStart(Game *g, int rounds) {
	/* Every level mixes one frame of sound per game frame, as the Saturn
	 * will (docs/residency.txt 4), recorded or not. It starts from an
	 * empty buffer and the mixer's tick phase at 0: the audio thread may
	 * have mixed since Game::resetLevelState(). */
	g->_mix._lock(1);
	g->_snd_bufferSize = 0;
	g->_snd_bufferOffset = 0;
	g->_snd_mixTicks = 0;
	g->_mix._lock(0);
	sdl2_frameAudioBegin();
	/* recording is opt in, hode.ini [engine] record=1 */
	if (!pcSettings_record() || g->_playDemo) {
		_rec.active = false;
		return;
	}
	_rec.active = true;
	_rec.seed = g->_rnd._rndSeed;
	_rec.level = (uint8_t)g->_currentLevel;
	_rec.checkpoint = (uint8_t)g->_level->_checkpoint;
	_rec.difficulty = (uint8_t)g->_difficulty;
	_rec.rounds = (uint8_t)rounds;
	_rec.cheats = g->_cheats;
	_rec.cutscenes = !g->_paf->_skipCutscenes;
	_rec.count = 0;
}

void rec_frame(Game *g) {
	sdl2_frameAudioTick();
	if (!_rec.active) {
		return;
	}
	if (_rec.count == _rec.capacity) {
		_rec.capacity = _rec.capacity ? _rec.capacity * 2 : 4096;
		_rec.action = (uint8_t *)realloc(_rec.action, _rec.capacity);
		_rec.direction = (uint8_t *)realloc(_rec.direction, _rec.capacity);
		_rec.checksum = (uint32_t *)realloc(_rec.checksum,
		                                    _rec.capacity * sizeof(uint32_t));
	}
	_rec.action[_rec.count] = g->_andyObject->actionKeyMask;
	_rec.direction[_rec.count] = g->_andyObject->directionKeyMask;
	_rec.checksum[_rec.count] = recChecksum(g);
	++_rec.count;
}

static void put32(FILE *fp, uint32_t v) {
	const uint8_t b[4] = {
		(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)
	};
	fwrite(b, 1, 4, fp);
}

void rec_levelEnd(Game *g) {
	sdl2_frameAudioEnd();
	if (!_rec.active || _rec.count < 2 || _rec.level >= 9) {
		_rec.active = false;
		return;
	}
	_rec.active = false;
	const char *dir = getenv("HODE_REC_DIR");
	if (!dir || !dir[0]) {
		dir = "recordings";
	}
	_mkdir(dir);
	const time_t now = time(0);
	struct tm t;
	localtime_s(&t, &now);
	char path[512];
	snprintf(path, sizeof(path), "%s/%s_cp%02d_%04d%02d%02d_%02d%02d%02d.dem",
	         dir, kLevelNames[_rec.level], _rec.checkpoint,
	         t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
	         t.tm_hour, t.tm_min, t.tm_sec);
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		fprintf(stderr, "WARNING: cannot write recording '%s'\n", path);
		return;
	}
	put32(fp, kRecTag);
	put32(fp, kRecOurs);
	put32(fp, _rec.seed);
	put32(fp, _rec.count);
	const uint8_t b[4] = {
		_rec.level, _rec.checkpoint, _rec.difficulty, _rec.rounds
	};
	fwrite(b, 1, 4, fp);
	put32(fp, _rec.cheats);
	put32(fp, kRecVersion | (_rec.cutscenes ? kRecFlagCutscenes : 0));
	fwrite(_rec.action, 1, _rec.count, fp);
	fwrite(_rec.direction, 1, _rec.count, fp);
	put32(fp, kRecChecksumTag);
	put32(fp, _rec.count);
	for (uint32_t i = 0; i < _rec.count; ++i) {
		put32(fp, _rec.checksum[i]);
	}
	fclose(fp);
	fprintf(stdout, "Recorded %u frames to '%s'\n", _rec.count, path);
}
