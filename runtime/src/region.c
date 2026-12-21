/**
 *    Name:        region.c
 *    Description: the region whose program the game runs (game/region.h)
 *
 *    license:BSD-3-Clause
 */
#include "game/region.h"

#include <string.h>

game_region_id game_region = REGION_WORLD;

static const char *const names[REGIONS] = { "world", "usa", "japan" };

int game_region_named(const char *name)
{
	for (int region = 0; region < REGIONS; region++)
		if (name && strcmp(name, names[region]) == 0)
			return region;
	return -1;
}

const char *game_region_name(game_region_id region)
{
	return region < REGIONS ? names[region] : names[REGION_WORLD];
}
