/* Game mode 0 (the first frame after start-up), JAPAN: types the warning of power_on_warning_text out on the text
   layer, a character at a time with the cursor (cell 605F: character 5F, colour 30) in the cell after it, then
   blinks the cursor every 6 frames for 180 frames, fades both screens out, and both go on to game mode 2
   (game_mode_title) with the text layer cleared. Both screens' tasks run it, so it types a character for each
   of them a frame. The warning is lines of: the line's first cell (the low half of its address on the text layer,
   31F000 on), its colour byte (the cells' high byte), its characters closed by 0; a cell 0 after the last.
   Written by hand (tools/orunners_rom.py's HAND_WRITTEN): it keeps where it is in the text layer's own cells off the
   screen, row 28 (31FE00-31FE0B), as the original does, each cell the chip's word (video_text_cell_word): the text's
   address (two cells), the next cell's address (two), the line's cells' word (the colour byte above the last
   character) and then the frames left of the blinking, and the frames to the cursor's next blink with the step
   above them. So a clear of the text layer (clear_text_layer, the test mode's) starts it again, as the original. */
#define POWER_ON_PLACES 0x700u    /* the cell at 31FE00: TEXT_CELL(0, 28) */

static uint16_t power_on_word(uint32_t number)
{
	return video_text_cell_word(&video->text_layer[POWER_ON_PLACES + number]);
}

static void power_on_set_word(uint32_t number, uint16_t word)
{
	video_text_word(&video->text_layer[POWER_ON_PLACES + number], word);
}

/* the cell at a text layer address (31F000 on) */
static struct text_cell *power_on_cell(uint32_t address)
{
	return &video->text_layer[(address - 0x31F000u) / 2u];
}

/* types the line's next character at R10 (the text's address) into the cell at R11 with the word R0's colour,
   the cursor after it, and keeps all three; at the line's end takes the cursor away and goes on with the next
   line (0014AE-0014E0); after the last, step 2 with its counts (0014E2). Returns 1 when typed out */
static int power_on_type(uint32_t text, uint32_t cell, uint16_t word)
{
	for (;;)
	{
		const uint8_t character = data_at(text++)[0];

		if (character != 0u)
		{
			word = (uint16_t)((word & 0xFF00u) | character);
			video_text_word(power_on_cell(cell), word);
			cell += 2u;
			video_text_word(power_on_cell(cell), 0x605Fu);
			power_on_set_word(0, (uint16_t)text);
			power_on_set_word(1, (uint16_t)(text >> 16));
			power_on_set_word(2, (uint16_t)cell);
			power_on_set_word(3, (uint16_t)(cell >> 16));
			power_on_set_word(4, word);
			return 0;
		}
		video_text_word(power_on_cell(cell), 0u);
		/* 0014CF: the next line: its first cell (the low half of the address), its colour byte */
		{
			const uint8_t *line = data_at(text);
			const uint16_t place = (uint16_t)(line[0] | line[1] << 8);

			text += 2u;
			if (place == 0u)
			{
				power_on_set_word(4, 0xB4u);
				power_on_set_word(5, (uint16_t)((power_on_word(5) & 0xFF00u) + 0x100u) | 6u);
				return 1;
			}
			cell = (cell & 0xFFFF0000u) | place;
			word = (uint16_t)(data_at(text++)[0] << 8);
			power_on_set_word(4, word);
		}
	}
}

void game_mode_power_on(void)
{
	uint32_t text = 0;
	uint16_t steps = 0;

	switch (screen->mode_step)
	{
	case 0:
		screen->mode_step++;
		return;
	}
	switch (power_on_word(5) >> 8)
	{
	case 0:
		clear_text_layer();
		game->video_registers[0] |= 0x8000u;
		world->send_video_registers = 0xFFu;
		power_on_set_word(5, 0x100u);
		program_data_address(power_on_warning_text, &text);
		/* (as the line's end before the first line: 0014CF with R10 the text, R11 31F000) */
		{
			const uint16_t place = (uint16_t)(power_on_warning_text[0] | power_on_warning_text[1] << 8);
			uint16_t word;

			if (place == 0u)
				break;
			word = (uint16_t)(power_on_warning_text[2] << 8);
			power_on_set_word(4, word);
			if (!power_on_type(text + 3u, 0x31F000u | place, word))
				return;
		}
		break;
	case 1:
		text = power_on_word(0) | (uint32_t)power_on_word(1) << 16;
		if (!power_on_type(text, power_on_word(2) | (uint32_t)power_on_word(3) << 16, power_on_word(4)))
			return;
		break;
	case 3:
		game->screen_1.fade_kind = 0u;
		game->screen_1.flags |= 1u;
		game->screen_2.fade_kind = 0u;
		game->screen_2.flags |= 1u;
		power_on_set_word(5, (uint16_t)(power_on_word(5) + 0x100u));
		return;
	case 4:
		if ((screen->flags & 1u) != 0u)
			return;
		game->video_registers[0] &= 0x7FFFu;
		world->send_video_registers = 0xFFu;
		game->screen_1.game_mode = 2u;
		game->screen_1.mode_step = 0u;
		game->screen_1.game_step = 0u;
		game->screen_1.game_mode_spare = 0u;
		game->screen_2.game_mode = 2u;
		game->screen_2.mode_step = 0u;
		game->screen_2.game_step = 0u;
		game->screen_2.game_mode_spare = 0u;
		clear_text_layer();
		return;
	case 2:
		break;
	default:
		return;
	}
	/* 0014F1: step 2, the cursor's blink every 6 frames, for the frames the word counts */
	steps = power_on_word(5);
	if ((uint8_t)(steps - 1u) == 0u)
	{
		const uint32_t cell = power_on_word(2) | (uint32_t)power_on_word(3) << 16;

		video_text_word(power_on_cell(cell), (uint16_t)(video_text_cell_word(power_on_cell(cell)) ^ 0x605Fu));
		power_on_set_word(5, (uint16_t)((steps & 0xFF00u) | 6u));
	}
	else
		power_on_set_word(5, (uint16_t)(steps - 1u));
	power_on_set_word(4, (uint16_t)(power_on_word(4) - 1u));
	if (power_on_word(4) == 0u)
		power_on_set_word(5, (uint16_t)(power_on_word(5) + 0x100u));
}
