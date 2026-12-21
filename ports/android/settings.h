/**
 *    Name:        settings.h
 *    Description: the game's operator settings from the intent that starts it (settings.c)
 *
 *    license:BSD-3-Clause
 */
#ifndef ANDROID_SETTINGS_H
#define ANDROID_SETTINGS_H

#include <stdbool.h>

/* What the intent asks for; each -1 (or out of its range) to keep what the EEPROM has */
typedef struct launch_settings
{
	int difficulty;       /* GAME DIFFICULTY 1 (easiest) - 8 */
	int time;             /* TIME DIFFICULTY of every stage: seconds -5 - +5 (more is more time) */
	int free_play;        /* 1 FREE PLAY, 0 one coin one credit */
	int attract_sound;    /* ADVERTISE SOUND: 1 on, 0 off */
} launch_settings;

/* Sets them in the board's EEPROM before the game starts, so that it loads them: 1 done, 0 nothing to change, -1
   the EEPROM's settings are ones the game will repair when it starts (settings_apply after). A new EEPROM gets the
   game's defaults first, with the attract mode's sound on unless 'wanted' says */
int settings_apply_before_boot(const launch_settings *wanted);

/* Sets them in the game's settings and the board's EEPROM once the game has loaded its settings (after its first
   frame): true if anything changed. What the game has already drawn from them stays until it draws it again */
bool settings_apply(const launch_settings *wanted);

/* What the last call changed, for the log: the settings' names */
const char *settings_changes(void);

#endif
