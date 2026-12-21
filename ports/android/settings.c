/**
 *    Name:        settings.c
 *    Description: the game's operator settings (its test mode's GAME and COIN ASSIGNMENTS) from the intent that
 *                 starts it, so a launcher can set them
 *
 *    license:BSD-3-Clause
 *
 *    The settings are the EEPROM's (struct eeprom_contents, game->eeprom), which load_settings has read and
 *    checked when the game starts. They are changed where the game keeps them, as the test mode changes them
 *    (test_mode_game_assignments_*, test_mode_coin_assignments_next_setting), then checksummed and copied over
 *    their backup as eeprom_write_settings does, and written into the board's EEPROM, which the port keeps.
 */
#include "settings.h"

#include "game.h"
#include "s32/machine.h"

#include <string.h>

#define SETTINGS_LENGTH 0x3A    /* the bytes the checksum covers, from eeprom_write_count on */
#define COIN_SETTINGS   0x1A    /* the test mode's list of coin settings, the last FREE PLAY */

static void set(uint8_t *setting, int value, bool *changed)
{
	if (*setting != (uint8_t)value)
	{
		*setting = (uint8_t)value;
		*changed = true;
	}
}

/* the settings changed in 'eeprom', checksummed and copied over their backup as eeprom_write_settings does:
   true if anything changed */
static bool apply(struct eeprom_contents *eeprom, const launch_settings *wanted)
{
	struct settings *settings = &eeprom->settings;
	bool changed = false;

	if (wanted->difficulty >= 1 && wanted->difficulty <= 8)
		set(&settings->game_difficulty, wanted->difficulty - 1, &changed);
	if (wanted->time >= -5 && wanted->time <= 5)
		for (int stage = 0; stage < 6; stage++)
			set((uint8_t *)&settings->time_difficulty[stage], wanted->time, &changed);
	if (wanted->attract_sound >= 0)
		set(&settings->advertise_sound, wanted->attract_sound ? 1 : 0, &changed);
	if (wanted->free_play > 0 && settings->free_play == 0)
	{
		/* the coin setting whose record has no coins (FREE PLAY), as the test mode sets it */
		for (int number = 0; number < COIN_SETTINGS; number++)
			if ((int8_t)coin_setting_records[number].coins < 0)
			{
				settings->coin_setting = (uint8_t)number;
				settings->coins_per_credit = 1;
				settings->bonus_adder = 0xff;
				settings->first_chute_multiplier = 1;
				settings->second_chute_multiplier = 1;
				settings->free_play = 0xff;
				changed = true;
				break;
			}
	}
	else if (wanted->free_play == 0 && settings->free_play != 0)
	{
		/* the first coin setting (1 coin 1 credit) */
		const struct coin_setting_record *record = &coin_setting_records[0];

		settings->coin_setting = 0;
		settings->coins_per_credit = record->coins;
		settings->bonus_adder = record->bonus;
		settings->first_chute_multiplier = record->first_multiplier;
		settings->second_chute_multiplier = record->second_multiplier;
		settings->free_play = 0;
		changed = true;
	}
	if (changed)
	{
		settings->checksum = crc16_eeprom_contents(eeprom, &settings->eeprom_write_count, SETTINGS_LENGTH);
		memcpy(&eeprom->backup_settings, settings, sizeof(*settings));
	}
	return changed;
}

static void eeprom_to_board(const struct eeprom_contents *eeprom)
{
	for (uint32_t word = 0; word < S32_EEPROM_WORDS; word++)
		s32_board.eeprom.data[word] = eeprom_contents_halfword(eeprom, word);
	s32_board.eeprom.dirty = true;
}

int settings_apply_before_boot(const launch_settings *wanted)
{
	struct eeprom_contents eeprom;
	struct settings *settings = &eeprom.settings;

	memset(&eeprom, 0, sizeof(eeprom));
	for (uint32_t word = 0; word < S32_EEPROM_WORDS; word++)
		eeprom_contents_set_halfword(&eeprom, word, s32_board.eeprom.data[word]);
	/* settings load_settings keeps as they are: written by the game (its checksum right, the backup the same) */
	if (settings->checksum != crc16_eeprom_contents(&eeprom, &settings->eeprom_write_count, SETTINGS_LENGTH)
		|| memcmp(settings, &eeprom.backup_settings, sizeof(*settings)) != 0 || eeprom.magic == 0)
		return -1;
	if (!apply(&eeprom, wanted))
		return 0;
	eeprom_to_board(&eeprom);
	return 1;
}

bool settings_apply(const launch_settings *wanted)
{
	if (!apply(&game->eeprom, wanted))
		return false;
	eeprom_to_board(&game->eeprom);
	return true;
}
