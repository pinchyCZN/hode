/*
 * hode_pc's own settings and keys (pc_settings.cpp).
 *
 * hode.ini, read by upstream main.cpp, hands every line to
 * pcSettings_configIni() first:
 *
 *   [engine] record=0|1, cheats=MASK, disable_cutscenes=0|1
 *   [keys]   KEY=ACTION[+ACTION...], KEY an SDL scancode name, ACTION
 *            up down left right jump run shoot menu next_checkpoint mute
 *            none
 *
 * See docs/recording.txt 1 for the settings as a player sees them.
 */

#ifndef PC_SETTINGS_H__
#define PC_SETTINGS_H__

#include <stdint.h>

struct Game;

/* hode.ini: true if the line was ours. */
bool pcSettings_configIni(Game *g, const char *section, const char *name,
                          const char *value);

/* Recording is opt in: [engine] record=1. */
bool pcSettings_record();

/* [keys]: applied after the default key table, so a line wins over a
 * default for the same key. mask 0 unmaps the key. */
int pcSettings_keyMappingsCount();
void pcSettings_keyMapping(int i, int *scancode, uint8_t *mask);
/* next_checkpoint's keys: system_sdl2.cpp sets PlayerInput's
 * nextCheckpoint on one going down (system.h). */
bool pcSettings_isNextCheckpointKey(int scancode);
/* mute's keys: each press toggles the sound off or on at the audio
 * device (system_sdl2.cpp). Never saved; every launch starts with sound. */
bool pcSettings_isMuteKey(int scancode);

#endif /* PC_SETTINGS_H__ */
