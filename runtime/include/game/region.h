/**
 *    Name:        region.h
 *    Description: the region whose program the game runs: the World's (orunners), the U.S.A.'s (orunnersu) or
 *                 Japan's (orunnersj)
 *
 *    license:BSD-3-Clause
 *    The three are one program built three ways (tools/regions): the game's C has each region's own functions and
 *    numbers beside the ones they share, and runs the region's (tools/regions/merge.py). Its data is the region's
 *    assets (assets_load_region). The port sets the region before the game starts, and keeps it.
 */
#ifndef GAME_REGION_H
#define GAME_REGION_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
	REGION_WORLD,
	REGION_USA,
	REGION_JAPAN,
	REGIONS
} game_region_id;

extern game_region_id game_region;

/* The region by its name ("world", "usa", "japan"), or -1 */
int game_region_named(const char *name);

/* The region's name, its folder in the assets (assets/regions/NAME) */
const char *game_region_name(game_region_id region);

#ifdef __cplusplus
}
#endif

#endif
