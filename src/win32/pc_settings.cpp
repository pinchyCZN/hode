/*
 * hode_pc's own settings and keys. See pc_settings.h.
 */

#include <SDL.h>
#include "game.h"
#include "level.h"
#include "paf.h"
#include "pc_settings.h"
#include "system.h"

/* Settings ------------------------------------------------------------- */

static bool _record;

bool pcSettings_record() {
	return _record;
}

/* The command line's --cheats wins over hode.ini's. main.cpp has parsed
 * it into the Game before the ini is read, but cannot say whether it was
 * given, so the arguments are looked at directly. */
static bool commandLineHasCheats() {
	for (int i = 1; i < __argc; ++i) {
		if (strncmp(__argv[i], "--cheats", 8) == 0) {
			return true;
		}
	}
	return false;
}

/* Copies s into buf with leading and trailing blanks removed. */
static const char *trim(const char *s, char *buf, size_t size) {
	while (*s == ' ' || *s == '\t') {
		++s;
	}
	size_t len = strlen(s);
	while (len > 0 && strchr(" \t\r\n", s[len - 1])) {
		--len;
	}
	if (len >= size) {
		len = size - 1;
	}
	memcpy(buf, s, len);
	buf[len] = 0;
	return buf;
}

/* Keys ----------------------------------------------------------------- */

enum {
	kMaxKeyMappings = 64,
	kMaxSetKeys = 8
};

struct PcKey {
	int scancode;
	uint8_t mask;
};

/* The keys for one action that is not a game key: next_checkpoint, mute. */
struct PcKeySet {
	int keys[kMaxSetKeys];
	int count;

	bool has(int scancode) const {
		for (int i = 0; i < count; ++i) {
			if (keys[i] == scancode) {
				return true;
			}
		}
		return false;
	}
	void remove(int scancode) {
		for (int i = 0; i < count; ++i) {
			if (keys[i] == scancode) {
				keys[i] = keys[--count];
				return;
			}
		}
	}
	void add(int scancode) {
		if (!has(scancode) && count < kMaxSetKeys) {
			keys[count++] = scancode;
		}
	}
};

static PcKey _keys[kMaxKeyMappings];
static int _keysCount;
static PcKeySet _nextKeys = { { SDL_SCANCODE_N }, 1 };	/* default N */
static PcKeySet _muteKeys = { { SDL_SCANCODE_M }, 1 };	/* default M */

static const struct {
	const char *name;
	uint8_t mask;
} kActions[] = {
	{ "up",    SYS_INP_UP },
	{ "down",  SYS_INP_DOWN },
	{ "left",  SYS_INP_LEFT },
	{ "right", SYS_INP_RIGHT },
	{ "jump",  SYS_INP_JUMP },
	{ "run",   SYS_INP_RUN },
	{ "shoot", SYS_INP_SHOOT },
	{ "menu",  SYS_INP_ESC },
	{ "none",  0 },
};

static void addKeyLine(const char *keyName, const char *actions) {
	const SDL_Scancode sc = SDL_GetScancodeFromName(keyName);
	if (sc == SDL_SCANCODE_UNKNOWN) {
		fprintf(stderr, "WARNING: hode.ini [keys]: unknown key '%s'\n",
		        keyName);
		return;
	}
	uint8_t mask = 0;
	bool next = false;
	bool mute = false;
	char buf[128];
	trim(actions, buf, sizeof(buf));
	for (char *tok = strtok(buf, "+"); tok; tok = strtok(0, "+")) {
		char action[32];
		trim(tok, action, sizeof(action));
		if (_stricmp(action, "next_checkpoint") == 0) {
			next = true;
			continue;
		}
		if (_stricmp(action, "mute") == 0) {
			mute = true;
			continue;
		}
		bool known = false;
		for (size_t i = 0; i < sizeof(kActions) / sizeof(kActions[0]); ++i) {
			if (_stricmp(action, kActions[i].name) == 0) {
				mask |= kActions[i].mask;
				known = true;
			}
		}
		if (!known) {
			fprintf(stderr, "WARNING: hode.ini [keys]: unknown action "
			        "'%s' for '%s'\n", action, keyName);
		}
	}
	/* The key's game actions: a later line for the same key wins. */
	int i = 0;
	while (i < _keysCount && _keys[i].scancode != sc) {
		++i;
	}
	if (i == _keysCount) {
		if (_keysCount == kMaxKeyMappings) {
			return;
		}
		++_keysCount;
	}
	_keys[i].scancode = sc;
	_keys[i].mask = mask;
	/* And whether it skips to the next checkpoint, or mutes: the line
	 * replaces the key's default for these too. */
	_nextKeys.remove(sc);
	if (next) {
		_nextKeys.add(sc);
	}
	_muteKeys.remove(sc);
	if (mute) {
		_muteKeys.add(sc);
	}
}

int pcSettings_keyMappingsCount() {
	return _keysCount;
}

void pcSettings_keyMapping(int i, int *scancode, uint8_t *mask) {
	*scancode = _keys[i].scancode;
	*mask = _keys[i].mask;
}

bool pcSettings_isNextCheckpointKey(int scancode) {
	return _nextKeys.has(scancode);
}

bool pcSettings_isMuteKey(int scancode) {
	return _muteKeys.has(scancode);
}

/* hode.ini --------------------------------------------------------------- */

bool pcSettings_configIni(Game *g, const char *section, const char *name,
                          const char *value) {
	if (!section) {
		return false;
	}
	char key[64];
	trim(name, key, sizeof(key));
	if (strcmp(section, "keys") == 0) {
		addKeyLine(key, value);
		return true;
	}
	if (strcmp(section, "engine") == 0) {
		if (strcmp(key, "record") == 0) {
			_record = atoi(value) != 0;
			return true;
		}
		if (strcmp(key, "cheats") == 0) {
			if (!commandLineHasCheats()) {
				g->_cheats = (uint32_t)strtoul(value, 0, 0);
			}
			return true;
		}
		if (strcmp(key, "disable_cutscenes") == 0) {
			/* as upstream's disable_paf: never turns cutscenes back on
			 * when HOD.PAF is missing */
			if (atoi(value) != 0) {
				g->_paf->_skipCutscenes = true;
			}
			return true;
		}
	}
	return false;
}
