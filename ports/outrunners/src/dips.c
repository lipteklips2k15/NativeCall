/* dips.c - the game's settings for the pause menu, by the game's own structures (outrunners-decomp, BSD-3-Clause) */
#include "game.h"
#include "s32/machine.h"

#include "dips.h"

#include <stdio.h>
#include <string.h>

#define COIN_SETTINGS 26
#define SEEN 0xA5u          /* in a byte of the settings the game has no use for: this port has been here */

enum { FREE_PLAY, COINS, DIFFICULTY, TIME, ATTRACT_SOUND = TIME + 6, DIPS };

static const char *const names[DIPS] = {
    "Free play", "Coins", "Difficulty", "Time: pre-stage", "Time: stage 1", "Time: stage 2", "Time: stage 3",
    "Time: stage 4", "Time: final stage", "Attract mode sound"
};

static struct settings *settings(void)
{
    return &game->eeprom.settings;
}

static bool is_free(int number)
{
    return (int8_t)coin_setting_records[number].coins < 0;
}

/* (as test_mode_coin_assignments_next_setting does) */
static void set_coins(int number)
{
    const struct coin_setting_record *record = &coin_setting_records[number];
    const bool free_play = is_free(number);

    settings()->coin_setting = (uint8_t)number;
    settings()->coins_per_credit = free_play ? 1u : record->coins;
    settings()->bonus_adder = free_play ? 0xFFu : record->bonus;
    settings()->first_chute_multiplier = free_play ? 1u : record->first_multiplier;
    settings()->second_chute_multiplier = free_play ? 1u : record->second_multiplier;
    settings()->free_play = free_play ? 0xFFu : 0u;
}

static void set_free_play(void)
{
    for (int number = 0; number < COIN_SETTINGS; number++)
        if (is_free(number))
        {
            set_coins(number);
            return;
        }
}

static int cabinet;

void dips_set_cabinet(int number)
{
    cabinet = number;
}

/* Called by the game once it has its settings: free play, unless the player has had the choice */
void dips_loaded(void)
{
    if (settings()->pad_06[0] != SEEN)
    {
        set_free_play();
        settings()->pad_06[0] = SEEN;
        dips_store();
    }
    if (!cabinet)
        return;
    /* (as the test menu's NETWORK ASSIGNMENTS would) */
    settings()->stand_alone = 0;
    settings()->isdn_mode = 0;
    settings()->link_master = cabinet == 1;
    settings()->cabinet_id = (uint8_t)(cabinet - 1);
}

int dips_count(void)
{
    return DIPS;
}

const char *dips_name(int dip)
{
    return names[dip];
}

void dips_value(int dip, char *text, size_t size)
{
    const struct settings *now = settings();

    if (dip == FREE_PLAY)
        snprintf(text, size, now->free_play ? "ON" : "OFF");
    else if (dip == COINS && now->free_play)
        snprintf(text, size, "-");
    else if (dip == COINS && now->bonus_adder)
        snprintf(text, size, "%d: %d for 1, +1 for %d", now->coin_setting + 1, now->coins_per_credit, now->bonus_adder);
    else if (dip == COINS)
        snprintf(text, size, "%d: %d for %d", now->coin_setting + 1, now->coins_per_credit, now->first_chute_multiplier);
    else if (dip == DIFFICULTY)
        snprintf(text, size, "%d of 8", now->game_difficulty + 1);
    else if (dip == ATTRACT_SOUND)
        snprintf(text, size, now->advertise_sound ? "ON" : "OFF");
    else if (now->time_difficulty[dip - TIME] == 0)
        snprintf(text, size, "normal");
    else
        snprintf(text, size, "%+d s", now->time_difficulty[dip - TIME]);
}

void dips_change(int dip, int step)
{
    struct settings *now = settings();

    if (dip == FREE_PLAY)
    {
        if (now->free_play)
            set_coins(0);
        else
            set_free_play();
        init_coins();
    }
    else if (dip == COINS)
    {
        int number = now->coin_setting;

        if (now->free_play)
            return;
        do
            number = (number + step + COIN_SETTINGS) % COIN_SETTINGS;
        while (is_free(number));
        set_coins(number);
        init_coins();
    }
    else if (dip == DIFFICULTY)
        now->game_difficulty = (now->game_difficulty + step) & 7u;
    else if (dip == ATTRACT_SOUND)
        now->advertise_sound = !now->advertise_sound;
    else
    {
        const int seconds = now->time_difficulty[dip - TIME] + step;

        now->time_difficulty[dip - TIME] = (int8_t)(seconds > 5 ? -5 : (seconds < -5 ? 5 : seconds));
    }
}

bool dips_busy(void)
{
    return world->test_mode_on != 0u;
}

bool dips_free_play(void)
{
    return settings()->free_play != 0u;
}

/* (what eeprom_write_settings does, without the chip's serial lines and their waits) */
void dips_store(void)
{
    settings()->checksum = crc16_eeprom_contents(&game->eeprom, &settings()->eeprom_write_count, 0x3Au);
    game->eeprom.backup_settings = game->eeprom.settings;
    for (uint32_t word = 0; word < S32_EEPROM_WORDS; word++)
        s32_board.eeprom.data[word] = eeprom_contents_halfword(&game->eeprom, word);
    s32_board.eeprom.dirty = true;
}

uint32_t dips_game_sum(void)
{
    const uint32_t *words = (const uint32_t *)(const void *)s32_board.work_ram;
    uint32_t sum = 0;

    /* (without the stacks, as in s32_state_hash) */
    for (uint32_t at = 0; at < S32_STACK_START / 4; at++)
        if (at - S32_TASK_STACKS / 4 >= S32_TASK_STACKS_SIZE / 4)
            sum = (sum << 1 | sum >> 31) + words[at];
    return sum;
}
