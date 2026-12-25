/*
 * hode_mon --analyze: the smallest peak a screen window allows.
 *
 * Runs with everything preloaded, so every size is known, then asks:
 * if only a window of screens around Andy were resident, what would
 * the worst screen of the level need? Windows:
 *
 *   cur    the current screen only
 *   lr     current, left and right
 *   all4   current and all four grid neighbours
 *
 * Two models of what one screen needs (docs/hode_mon.txt 3):
 *
 *   lists    upstream's own: the samples the level's preload lists
 *            name for the screen (_sssPreloadInfosData); every sprite
 *            is resident for the whole level.
 *   derived  the screen's sprites - the SSS sprite preload group for
 *            the screen, plus every sprite seen on it - and the
 *            samples those sprites' animations and the screen's
 *            background can start, followed through the sound scripts.
 *
 * Both add every sample seen playing on the screen, and report how many
 * seen samples the model alone would have missed.
 */

#include "mon.h"
#include "game.h"
#include "resource.h"

enum {
	kMaxPcmTracked = 2048,
	kPcmBitsBytes = kMaxPcmTracked / 8,
	kMaxCodeVisits = 4096
};

/* resource.cpp under HODE_MON: the SSS groups upstream skips. */
struct MonPreloadGroup {
	int count;
	uint8_t data[256];
};
MonPreloadGroup g_monSssPreload2[256];	/* sprites ("lvl") */
MonPreloadGroup g_monSssPreload3[256];	/* monster scripts ("mst") */

typedef uint8_t PcmBits[kPcmBitsBytes];

static PcmBits _observed[kMaxScreens];
static uint32_t _observedSprites[kMaxScreens];	/* bit per sprite number */
static uint32_t _observedFrames[kMaxScreens];
static int _observedBank[kMaxPcmTracked];	/* last bank seen playing each pcm */
static int _observedOwner[kMaxPcmTracked];	/* its object's sprite, -1 none */
static bool _pcmOverflow;

static PcmBits _listed[kMaxScreens];
static PcmBits _derived[kMaxScreens];
static uint32_t _groupSprites[kMaxScreens];
static uint32_t _screenSprites[kMaxScreens];	/* group | observed */
static PcmBits _spritePcm[kMaxSpriteTypes];
static uint8_t _spriteNums[kMaxSpriteTypes][2048 / 8];
static uint32_t _spriteSize[kMaxSpriteTypes];
static int _unknownOps;

static inline void setBit(uint8_t *bits, int i) {
	if (i < kMaxPcmTracked) {
		bits[i >> 3] |= 1 << (i & 7);
	} else {
		_pcmOverflow = true;
	}
}

static inline bool getBit(const uint8_t *bits, int i) {
	return (bits[i >> 3] & (1 << (i & 7))) != 0;
}

static void orBits(uint8_t *dst, const uint8_t *src) {
	for (int b = 0; b < kPcmBitsBytes; ++b) {
		dst[b] |= src[b];
	}
}

/* Observation, every frame ------------------------------------------- */

static uint32_t _globalSprites;	/* Andy and his cannon: on every screen */

static void observeObject(const LvlObject *o, int screen) {
	if (o && o->levelData0x2988 && o->spriteNum < kMaxSpriteTypes) {
		_observedSprites[screen] |= 1u << o->spriteNum;
	}
}

void mon_resObserve(Game *g) {
	Resource *res = g->_res;
	const int screen = res->_currentScreenResourceNum;
	if (screen < 0 || screen >= kMaxScreens || !res->_sssPcmTable.ptr) {
		return;
	}
	++_observedFrames[screen];
	for (int i = 0; i < Game::kMaxSssObjects; ++i) {
		const SssObject *so = &g->_sssObjectsTable[i];
		if (!so->pcm) {
			continue;
		}
		const int num = (int)(so->pcm - res->_sssPcmTable.ptr);
		if (num >= 0 && num < (int)res->_sssPcmTable.count) {
			setBit(_observed[screen], num);
			if (num < kMaxPcmTracked) {
				_observedBank[num] = so->bankIndex;
				_observedOwner[num] = so->lvlObject ? so->lvlObject->spriteNum : -1;
			}
		}
		/* an object heard on this screen is resident on it */
		observeObject(so->lvlObject, screen);
	}
	for (int i = 0; i < Game::kMaxMonsterObjects1; ++i) {
		observeObject(g->_monsterObjects1Table[i].o16, screen);
		observeObject(g->_monsterObjects1Table[i].o20, screen);
	}
	for (int i = 0; i < Game::kMaxMonsterObjects2; ++i) {
		observeObject(g->_monsterObjects2Table[i].o, screen);
	}
	observeObject(g->_andyObject, screen);
	if (g->_andyObject) {
		observeObject(g->_andyObject->childPtr, screen);
		const LvlObject *andy[2] = { g->_andyObject, g->_andyObject->childPtr };
		for (int i = 0; i < 2; ++i) {
			if (andy[i] && andy[i]->levelData0x2988 && andy[i]->spriteNum < kMaxSpriteTypes) {
				_globalSprites |= 1u << andy[i]->spriteNum;
			}
		}
	}
	LvlObject *lists[4] = { g->_lvlObjectsList0, g->_lvlObjectsList1, g->_lvlObjectsList2, g->_lvlObjectsList3 };
	for (int l = 0; l < 4; ++l) {
		for (const LvlObject *o = lists[l]; o; o = o->nextPtr) {
			observeObject(o, screen);
		}
	}
	for (int i = 0; i < 104; ++i) {
		const LvlObject *o = &res->_resLvlScreenObjectDataTable[i];
		if (o->screenNum == screen) {
			observeObject(o, screen);
		}
	}
}

/* Sound numbers started, by screen, from Game::playSound (game.cpp under
 * HODE_MON), and what started each: the object's type, or 0xFF none. */
enum {
	kMaxSoundNums = 2048
};
static uint8_t _playedNums[kMaxScreens][kMaxSoundNums / 8];
static uint8_t _playedBy[kMaxSoundNums];
static uint8_t _playedBySprite[kMaxSoundNums];
static uint8_t _derivedNums[kMaxScreens][kMaxSoundNums / 8];
static uint8_t *_numTarget;	/* where soundClosure records numbers */
static bool _analyzing;

void mon_resSoundPlayed(Game *g, int num, const LvlObject *ptr) {
	/* Charged to the screen of the object that plays it: objects on a
	 * neighbouring screen are heard from the current one. */
	int screen = g->_res->_currentScreenResourceNum;
	if (ptr && ptr->screenNum < g->_res->_lvlHdr.screensCount) {
		screen = ptr->screenNum;
	}
	if (!_analyzing || num < 0 || num >= kMaxSoundNums || screen < 0 || screen >= kMaxScreens) {
		return;
	}
	_playedNums[screen][num >> 3] |= 1 << (num & 7);
	_playedBy[num] = ptr ? ptr->type : 0xFF;
	_playedBySprite[num] = ptr ? ptr->spriteNum : 0xFF;
}

void mon_resStart() {
	_analyzing = true;
}

/* Sound closure: sound number -> bank -> samples -> pcm -------------- */

static Resource *_res;
static uint32_t _codeVisited[kMaxCodeVisits];
static int _codeVisitedCount;
static uint8_t _bankVisited[4096 / 8];

static void bankClosure(int bank, uint8_t *bits);

/* Walks one sound script, following jumps, and takes every add_sound.
 * Opcode lengths are those of Game::executeSssCode() (sound.cpp). */
static void scanCode(uint32_t offset, uint8_t *bits) {
	const uint8_t *base = _res->_sssCodeData;
	const uint32_t size = _res->_sssHdr.codeSize;
	while (offset < size) {
		for (int i = 0; i < _codeVisitedCount; ++i) {
			if (_codeVisited[i] == offset) {
				return;
			}
		}
		if (_codeVisitedCount < kMaxCodeVisits) {
			_codeVisited[_codeVisitedCount++] = offset;
		}
		const uint8_t *code = base + offset;
		int len;
		switch (code[0]) {
		case 0:
		case 29:
			return;
		case 2:
			bankClosure(READ_LE_UINT16(code + 2), bits);
			len = 4;
			break;
		case 28:
			offset -= READ_LE_UINT32(code + 4);
			continue;
		case 4: case 9: case 10: case 11: case 12: case 16: case 19:
		case 20: case 21: case 23: case 25:
			len = 4;
			break;
		case 6: case 13: case 17: case 18: case 22: case 24: case 26:
			len = 8;
			break;
		case 5: case 14:
			len = 12;
			break;
		case 8: case 27:
			len = 16;
			break;
		default:
			++_unknownOps;
			return;
		}
		offset += len;
	}
}

static void bankClosure(int bank, uint8_t *bits) {
	if (bank < 0 || bank >= (int)_res->_sssBanksData.count || bank >= 4096) {
		return;
	}
	if (_bankVisited[bank >> 3] & (1 << (bank & 7))) {
		return;
	}
	_bankVisited[bank >> 3] |= 1 << (bank & 7);
	const SssBank &b = _res->_sssBanksData[bank];
	for (int i = 0; i < b.count; ++i) {
		const int index = b.firstSampleIndex + i;
		if (index < 0 || index >= (int)_res->_sssSamplesData.count) {
			continue;
		}
		const SssSample &s = _res->_sssSamplesData[index];
		if (s.pcm != 0xFFFF && s.pcm < _res->_sssPcmTable.count && _res->_sssPcmTable[s.pcm].pcmSize != 0) {
			setBit(bits, s.pcm);
		}
		const uint32_t offsets[4] = { s.codeOffset1, s.codeOffset2, s.codeOffset3, s.codeOffset4 };
		for (int k = 0; k < 4; ++k) {
			if (offsets[k] != kNone) {
				scanCode(offsets[k], bits);
			}
		}
	}
}

static void soundClosure(int num, uint8_t *bits) {
	if (num == 0xFFFF || num < 0 || num >= _res->_sssHdr.infosDataCount) {
		return;
	}
	if (_numTarget && num < kMaxSoundNums) {
		_numTarget[num >> 3] |= 1 << (num & 7);
	}
	memset(_bankVisited, 0, sizeof(_bankVisited));
	_codeVisitedCount = 0;
	bankClosure(_res->_sssInfosData[num].sssBankIndex, bits);
}

/* Every sound an animated object's sequences start. */
static void objectDataSounds(const LvlObjectData *dat, uint8_t *bits) {
	if (!dat || !dat->animsInfoData) {
		return;
	}
	/* The animation headers run from kLvlAnimHdrOffset up to the first
	 * sequence table, so the lowest seqOffset bounds their count;
	 * hotspotsCount, which upstream's byte swap loop uses, can be less. */
	uint32_t end = 0xFFFFFFFF;
	for (int i = 0; kLvlAnimHdrOffset + (i + 1) * (int)sizeof(LvlAnimHeader) <= (int64_t)end; ++i) {
		const LvlAnimHeader *ah = (const LvlAnimHeader *)(dat->animsInfoData + kLvlAnimHdrOffset) + i;
		if (ah->seqOffset == 0) {
			continue;
		}
		if (ah->seqOffset < end) {
			end = ah->seqOffset;
		}
		for (int j = 0; j < ah->seqCount; ++j) {
			const LvlAnimSeqHeader *ash = (const LvlAnimSeqHeader *)(dat->animsInfoData + ah->seqOffset) + j;
			soundClosure(ash->sound, bits);
		}
	}
}

/* Every sound a screen's background can start (game.cpp
 * setupBackgroundBitmap, and the screen object setup for animation
 * and sound objects). */
/* Every frame of a background animation names a sound (game.cpp,
 * updateAnimBackground cases 1 and 4): a frame record starts with its
 * sound number, and the next record is at +4 plus the word at +4. The
 * walk stays inside the screen's own allocation [lo, hi). */
static void animationFrameSounds(const uint8_t *anim, const uint8_t *lo, const uint8_t *hi, uint8_t *bits) {
	if (anim < lo || anim + 4 > hi) {
		return;
	}
	const int framesCount = READ_LE_UINT16(anim);
	const uint8_t *cur = anim + 4;
	for (int f = 0; f < framesCount; ++f) {
		if (cur < lo || cur + 6 > hi) {
			return;
		}
		soundClosure(READ_LE_UINT16(cur), bits);
		cur += 4 + READ_LE_UINT16(cur + 4);
	}
}

static void backgroundSounds(const LvlBackgroundData *bg, const uint8_t *lo, const uint8_t *hi, uint8_t *bits) {
	for (int k = 0; k < bg->backgroundCount && k < 4; ++k) {
		if (bg->backgroundPaletteTable[k]) {
			soundClosure(READ_LE_UINT16(bg->backgroundPaletteTable[k]), bits);
		}
		if (bg->backgroundBitmapTable[k]) {
			soundClosure(READ_LE_UINT16(bg->backgroundBitmapTable[k]), bits);
		}
	}
	for (int k = 0; k < 4; ++k) {
		if (bg->backgroundSoundTable[k]) {
			soundClosure(READ_LE_UINT16(bg->backgroundSoundTable[k]), bits);
		}
	}
	for (int k = 0; k < 8; ++k) {
		if (bg->backgroundAnimationTable[k]) {
			soundClosure(READ_LE_UINT16(bg->backgroundAnimationTable[k] + 2), bits);
			animationFrameSounds(bg->backgroundAnimationTable[k], lo, hi, bits);
		}
		objectDataSounds(bg->backgroundLvlObjectDataTable[k], bits);
	}
}

/* Windows ------------------------------------------------------------- */

struct WindowDef {
	const char *name;
	bool sides;	/* left and right */
	bool vertical;	/* top and bottom */
};

static const WindowDef kWindows[] = {
	{ "cur", false, false },
	{ "lr", true, false },
	{ "all4", true, true },
};

static int windowOf(Resource *res, int s, const WindowDef &w, int *out) {
	int n = 0;
	out[n++] = s;
	const int dirs[4] = { kPosTopScreen, kPosRightScreen, kPosBottomScreen, kPosLeftScreen };
	for (int i = 0; i < 4; ++i) {
		const bool vertical = dirs[i] == kPosTopScreen || dirs[i] == kPosBottomScreen;
		if (vertical ? !w.vertical : !w.sides) {
			continue;
		}
		const int t = res->_screensGrid[s][dirs[i]];
		if (t == kNoScreen || t >= res->_lvlHdr.screensCount) {
			continue;
		}
		bool dup = false;
		for (int j = 0; j < n; ++j) {
			dup = dup || out[j] == t;
		}
		if (!dup) {
			out[n++] = t;
		}
	}
	return n;
}

struct Model {
	const char *name;
	PcmBits *pcm;		/* per screen, before adding what was seen */
	bool spritesPerScreen;
};

struct WindowCost {
	uint32_t bg;
	uint32_t sprites;
	uint32_t spriteMask;
	uint32_t pcm16;
	uint32_t pcmFile;
	PcmBits pcmBits;
};

static void windowCost(Resource *res, const Model &m, const int *screens, int count, WindowCost *c) {
	memset(c, 0, sizeof(*c));
	for (int i = 0; i < count; ++i) {
		const int s = screens[i];
		c->bg += res->_resLevelData0x2B88SizeTable[s];
		orBits(c->pcmBits, m.pcm[s]);
		orBits(c->pcmBits, _observed[s]);
		c->spriteMask |= _screenSprites[s];
	}
	if (m.spritesPerScreen) {
		for (int t = 0; t < kMaxSpriteTypes; ++t) {
			if (c->spriteMask & (1u << t)) {
				c->sprites += _spriteSize[t];
			}
		}
	}
	const int pcmCount = MIN<int>(res->_sssPcmTable.count, kMaxPcmTracked);
	for (int p = 0; p < pcmCount; ++p) {
		if (getBit(c->pcmBits, p)) {
			c->pcm16 += res->_sssPcmTable[p].pcmSize;
			c->pcmFile += res->_sssPcmTable[p].totalSize;
		}
	}
}

static void reportModel(Resource *res, FILE *out, const Model &m, uint32_t fixedBase) {
	const int screens = res->_lvlHdr.screensCount;
	const int pcmCount = MIN<int>(res->_sssPcmTable.count, kMaxPcmTracked);
	static WindowCost cost, next;
	for (size_t w = 0; w < sizeof(kWindows) / sizeof(kWindows[0]); ++w) {
		const WindowDef &def = kWindows[w];
		uint32_t worstWork = 0, worstSound16 = 0, worstSoundFile = 0;
		int worstWorkScreen = -1, worstSoundScreen = -1;
		uint32_t worstBg = 0, worstSprites = 0;
		uint32_t moveBytes = 0, moveBgMax = 0, moveSprMax = 0, movePcmMax = 0;
		int moveFrom = -1, moveTo = -1;
		for (int s = 0; s < screens; ++s) {
			int ws[5];
			const int n = windowOf(res, s, def, ws);
			windowCost(res, m, ws, n, &cost);
			const uint32_t work = cost.bg + cost.sprites;
			if (work > worstWork) {
				worstWork = work;
				worstBg = cost.bg;
				worstSprites = cost.sprites;
				worstWorkScreen = s;
			}
			if (cost.pcm16 > worstSound16) {
				worstSound16 = cost.pcm16;
				worstSoundFile = cost.pcmFile;
				worstSoundScreen = s;
			}
			for (int d = 0; d < 4; ++d) {
				const int t = res->_screensGrid[s][d];
				if (t == kNoScreen || t >= screens) {
					continue;
				}
				int wt[5];
				const int k = windowOf(res, t, def, wt);
				uint32_t bgBytes = 0, sprBytes = 0, pcmBytes = 0;
				for (int i = 0; i < k; ++i) {
					bool held = false;
					for (int j = 0; j < n; ++j) {
						held = held || ws[j] == wt[i];
					}
					if (!held) {
						bgBytes += res->_resLevelData0x2B88SizeTable[wt[i]];
					}
				}
				windowCost(res, m, wt, k, &next);
				if (m.spritesPerScreen) {
					const uint32_t added = next.spriteMask & ~cost.spriteMask;
					for (int sp = 0; sp < kMaxSpriteTypes; ++sp) {
						if (added & (1u << sp)) {
							sprBytes += _spriteSize[sp];
						}
					}
				}
				for (int p = 0; p < pcmCount; ++p) {
					if (getBit(next.pcmBits, p) && !getBit(cost.pcmBits, p)) {
						pcmBytes += res->_sssPcmTable[p].totalSize;
					}
				}
				moveBgMax = MAX(moveBgMax, bgBytes);
				moveSprMax = MAX(moveSprMax, sprBytes);
				movePcmMax = MAX(movePcmMax, pcmBytes);
				const uint32_t bytes = bgBytes + sprBytes + pcmBytes;
				if (bytes > moveBytes) {
					moveBytes = bytes;
					moveFrom = s;
					moveTo = t;
				}
			}
		}
		/* work: heap in work RAM, sound kept elsewhere (sound RAM).
		 * sound16 / sound_sss / sound8: the worst window's samples as
		 * 16-bit, in SSS file form, and as 8-bit. */
		fprintf(out, "WINDOW model=%s name=%s work_screen=%d work=%u bg=%u sprites=%u "
		        "sound_screen=%d sound16=%u sound_sss=%u sound8=%u "
		        "move_bytes=%u move_bg_max=%u move_spr_max=%u move_pcm_max=%u move_from=%d move_to=%d\n",
		        m.name, def.name, worstWorkScreen, fixedBase + worstWork, worstBg, worstSprites,
		        worstSoundScreen, worstSound16, worstSoundFile, worstSound16 / 2,
		        moveBytes, moveBgMax, moveSprMax, movePcmMax, moveFrom, moveTo);
	}
}

static void markList(Resource *res, const SssPreloadInfoData *d, uint8_t *bits) {
	const SssPreloadList *list = (res->_sssHdr.version == 6)
		? &d->preload1Data_V6 : &res->_sssPreload1Table[d->preload1Index];
	for (int i = 0; i < list->count; ++i) {
		const int num = (list->ptrSize == 2) ? READ_LE_UINT16(list->ptr + i * 2) : list->ptr[i];
		if (num < (int)res->_sssPcmTable.count && res->_sssPcmTable[num].pcmSize != 0) {
			setBit(bits, num);
		}
	}
}

void mon_resReport(Game *g, FILE *out, uint32_t heapAtLoad) {
	Resource *res = g->_res;
	_res = res;
	const int screens = res->_lvlHdr.screensCount;
	const int pcmCount = MIN<int>(res->_sssPcmTable.count, kMaxPcmTracked);
	const bool v10 = res->_sssHdr.version == 10 || res->_sssHdr.version == 12;

	/* Sprite sizes by sprite number (the size table is by load order). */
	memset(_spriteSize, 0, sizeof(_spriteSize));
	uint32_t spritesTotal = 0;
	for (int i = 0; i < res->_lvlHdr.spritesCount && i < kMaxSpriteTypes; ++i) {
		const int num = res->_resLevelData0x2988Table[i].spriteNum;
		if (num < kMaxSpriteTypes) {
			_spriteSize[num] += res->_resLevelData0x2988SizeTable[i];
		}
		spritesTotal += res->_resLevelData0x2988SizeTable[i];
	}
	memset(_spritePcm, 0, sizeof(_spritePcm));
	memset(_spriteNums, 0, sizeof(_spriteNums));
	for (int t = 0; t < kMaxSpriteTypes; ++t) {
		_numTarget = _spriteNums[t];
		objectDataSounds(res->_resLevelData0x2988PtrTable[t], _spritePcm[t]);
		_numTarget = 0;
		int n = 0;
		for (int p = 0; p < pcmCount; ++p) {
			n += getBit(_spritePcm[t], p);
		}
		const LvlObjectData *dat = res->_resLevelData0x2988PtrTable[t];
		fprintf(out, "SPRITE num=%d size=%u anims_hot=%d pcm=%d loaded=%d\n", t, _spriteSize[t],
		        dat ? dat->hotspotsCount : -1, n, dat && dat->animsInfoData ? 1 : 0);
	}

	memset(_listed, 0, sizeof(_listed));
	memset(_derived, 0, sizeof(_derived));
	memset(_groupSprites, 0, sizeof(_groupSprites));
	int groupOutOfRange = 0;
	for (int s = 0; s < screens; ++s) {
		if (s < (int)res->_sssPreloadInfosData.count) {
			const SssPreloadInfo &info = res->_sssPreloadInfosData[s];
			for (unsigned int i = 0; i < info.count; ++i) {
				const SssPreloadInfoData *d = &info.data[i];
				markList(res, d, _listed[s]);
				if (v10) {
					const MonPreloadGroup &grp = g_monSssPreload2[d->preload2Index];
					for (int k = 0; k < grp.count; ++k) {
						if (grp.data[k] < kMaxSpriteTypes) {
							_groupSprites[s] |= 1u << grp.data[k];
						} else {
							++groupOutOfRange;
						}
					}
				}
			}
		}
		_screenSprites[s] = _groupSprites[s] | _observedSprites[s] | _globalSprites;
		for (int t = 0; t < kMaxSpriteTypes; ++t) {
			if (_screenSprites[s] & (1u << t)) {
				orBits(_derived[s], _spritePcm[t]);
				for (int b = 0; b < kMaxSoundNums / 8; ++b) {
					_derivedNums[s][b] |= _spriteNums[t][b];
				}
			}
		}
		const uint8_t *lo = res->_resLvlScreenBackgroundDataPtrTable[s];
		const uint8_t *hi = lo ? lo + res->_resLevelData0x2B88SizeTable[s] : 0;
		_numTarget = _derivedNums[s];
		backgroundSounds(&res->_resLvlScreenBackgroundDataTable[s], lo, hi, _derived[s]);
		_numTarget = 0;
	}

	uint32_t bgTotal = 0, pcmLoaded = 0, pcmAll = 0, pcmFileAll = 0;
	for (int s = 0; s < screens; ++s) {
		bgTotal += res->_resLevelData0x2B88SizeTable[s];
	}
	for (int p = 0; p < (int)res->_sssPcmTable.count; ++p) {
		const SssPcm &pcm = res->_sssPcmTable[p];
		pcmAll += pcm.pcmSize;
		pcmFileAll += pcm.totalSize;
		if (pcm.ptr) {
			pcmLoaded += pcm.dataSize;	/* what the heap holds, converted */
		}
	}
	const uint32_t fixed = heapAtLoad - bgTotal - pcmLoaded;
	fprintf(out, "LEVELFIXED screens=%d pcm_count=%d sss_version=%d heap_load=%u bg_total=%u pcm16_loaded=%u pcm16_total=%u "
	        "pcm_file_total=%u sprites=%u fixed=%u fixed_no_sprites=%u group_out_of_range=%d unknown_ops=%d overflow=%d\n",
	        screens, res->_sssPcmTable.count, res->_sssHdr.version, heapAtLoad, bgTotal, pcmLoaded, pcmAll,
	        pcmFileAll, spritesTotal, fixed, fixed - spritesTotal, groupOutOfRange, _unknownOps, _pcmOverflow ? 1 : 0);

	/* The largest samples: long ones are music or ambience. */
	int picked[5];
	for (int rank = 0; rank < 5; ++rank) {
		int best = -1;
		for (int p = 0; p < (int)res->_sssPcmTable.count; ++p) {
			bool already = false;
			for (int q = 0; q < rank; ++q) {
				already = already || picked[q] == p;
			}
			if (!already && (best < 0 || res->_sssPcmTable[p].pcmSize > res->_sssPcmTable[best].pcmSize)) {
				best = p;
			}
		}
		if (best < 0) {
			break;
		}
		picked[rank] = best;
		const SssPcm &pcm = res->_sssPcmTable[best];
		const int channels = (pcm.flags & 1) ? 2 : 1;
		fprintf(out, "BIGPCM rank=%d pcm=%d pcm16=%u file=%u channels=%d ms=%u\n", rank, best, pcm.pcmSize,
		        pcm.totalSize, channels, (uint32_t)((uint64_t)pcm.pcmSize * 1000 / (2 * channels * 22050)));
	}

	/* Level-wide samples: heard on at least half the screens visited.
	 * Ambience started from within other sounds lands here; the
	 * derived model holds these for the whole level. */
	{
		static PcmBits global;
		memset(global, 0, sizeof(global));
		int visited = 0;
		for (int s = 0; s < screens; ++s) {
			visited += _observedFrames[s] > 0;
		}
		uint32_t g16 = 0, gFile = 0;
		int gCount = 0;
		for (int p = 0; p < pcmCount; ++p) {
			int heard = 0;
			for (int s = 0; s < screens; ++s) {
				heard += getBit(_observed[s], p);
			}
			if (visited > 0 && heard * 2 >= visited) {
				setBit(global, p);
				++gCount;
				g16 += res->_sssPcmTable[p].pcmSize;
				gFile += res->_sssPcmTable[p].totalSize;
			}
		}
		for (int s = 0; s < screens; ++s) {
			orBits(_derived[s], global);
		}
		fprintf(out, "LEVELGLOBAL samples=%d pcm16=%u pcm_file=%u visited=%d\n", gCount, g16, gFile, visited);
	}

	int unlistedScreens = 0, underivedScreens = 0, underivedSamples = 0, ungroupedSpriteScreens = 0;
	for (int s = 0; s < screens; ++s) {
		int listed = 0, derived = 0, observed = 0, unlisted = 0, underived = 0;
		/* A sample heard on s is accounted for if the model derives it
		 * for s or a neighbour: neighbouring objects are heard from s. */
		static PcmBits near;
		memcpy(near, _derived[s], sizeof(near));
		{
			int ws[5];
			const int n = windowOf(res, s, kWindows[2], ws);
			for (int i = 1; i < n; ++i) {
				orBits(near, _derived[ws[i]]);
			}
		}
		for (int p = 0; p < pcmCount; ++p) {
			const bool o = getBit(_observed[s], p);
			listed += getBit(_listed[s], p);
			derived += getBit(_derived[s], p);
			observed += o;
			unlisted += o && !getBit(_listed[s], p);
			underived += o && !getBit(near, p);
		}
		const uint32_t ungrouped = _observedSprites[s] & ~_groupSprites[s];
		for (int p = 0; p < pcmCount; ++p) {
			if (getBit(_observed[s], p) && !getBit(near, p)) {
				/* Which sound numbers reach the bank it played from. */
				const int bank = _observedBank[p];
				char infos[128];
				int len = 0;
				infos[0] = 0;
				for (int i = 0; i < res->_sssHdr.infosDataCount && len < 100; ++i) {
					if (res->_sssInfosData[i].sssBankIndex == bank) {
						len += sprintf(infos + len, "%s%d", len ? "," : "", i);
					}
				}
				const int owner = _observedOwner[p];
				fprintf(out, "UNDERIVED screen=%d pcm=%d bank=%d owner=%d owner_in_set=%d infos=%s\n", s, p, bank, owner,
				        owner >= 0 && (_screenSprites[s] & (1u << owner)) != 0, len ? infos : "-");
			}
		}
		unlistedScreens += unlisted > 0;
		underivedScreens += underived > 0;
		underivedSamples += underived;
		ungroupedSpriteScreens += ungrouped != 0;
		fprintf(out, "SCREENINFO screen=%d bg=%u top=%d right=%d bottom=%d left=%d listed=%d derived=%d observed=%d "
		        "observed_unlisted=%d observed_underived=%d group_sprites=0x%x seen_sprites=0x%x ungrouped=0x%x frames=%u\n",
		        s, res->_resLevelData0x2B88SizeTable[s],
		        res->_screensGrid[s][kPosTopScreen], res->_screensGrid[s][kPosRightScreen],
		        res->_screensGrid[s][kPosBottomScreen], res->_screensGrid[s][kPosLeftScreen],
		        listed, derived, observed, unlisted, underived,
		        _groupSprites[s], _observedSprites[s], ungrouped, _observedFrames[s]);
	}
	/* Sound numbers started on a screen that the derived model does not
	 * name for it, by the type of object that started them. */
	int missedByType[257];
	memset(missedByType, 0, sizeof(missedByType));
	for (int s = 0; s < screens; ++s) {
		for (int num = 0; num < kMaxSoundNums; ++num) {
			const bool played = (_playedNums[s][num >> 3] & (1 << (num & 7))) != 0;
			const bool named = (_derivedNums[s][num >> 3] & (1 << (num & 7))) != 0;
			if (played && !named) {
				const int by = _playedBy[num];
				++missedByType[by == 0xFF ? 256 : by];
				fprintf(out, "MISSEDNUM screen=%d num=%d by_type=%d by_sprite=%d\n", s, num,
				        by == 0xFF ? -1 : by, _playedBySprite[num] == 0xFF ? -1 : _playedBySprite[num]);
			}
		}
	}
	for (int t = 0; t <= 256; ++t) {
		if (missedByType[t]) {
			fprintf(out, "MISSEDTYPE type=%d count=%d\n", t == 256 ? -1 : t, missedByType[t]);
		}
	}
	/* The raw sets, for merging across runs (tools/mon_sweep.py): each
	 * sample's sizes, and per visited screen the samples heard on it. */
	for (int p = 0; p < pcmCount; ++p) {
		const SssPcm &pcm = res->_sssPcmTable[p];
		if (pcm.pcmSize != 0) {
			fprintf(out, "PCM num=%d pcm16=%u file=%u\n", p, pcm.pcmSize, pcm.totalSize);
		}
	}
	for (int s = 0; s < screens; ++s) {
		if (_observedFrames[s] == 0) {
			continue;
		}
		fprintf(out, "SEEN screen=%d frames=%u pcms=", s, _observedFrames[s]);
		bool any = false;
		for (int p = 0; p < pcmCount; ++p) {
			if (getBit(_observed[s], p)) {
				fprintf(out, "%s%d", any ? "," : "", p);
				any = true;
			}
		}
		fprintf(out, "%s\n", any ? "" : "-");
	}
	fprintf(out, "MODELCHECK unlisted_screens=%d underived_screens=%d underived_samples=%d ungrouped_sprite_screens=%d\n",
	        unlistedScreens, underivedScreens, underivedSamples, ungroupedSpriteScreens);

	const Model lists = { "lists", _listed, false };
	const Model derived = { "derived", _derived, true };
	reportModel(res, out, lists, fixed);
	reportModel(res, out, derived, fixed - spritesTotal);
}
