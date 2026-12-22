/* dips.h - the game's settings (the arcade keeps them in its EEPROM, not on switches), for the pause menu */
#ifndef OUTRUNNERS_DIPS_H
#define OUTRUNNERS_DIPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int dips_count(void);
const char *dips_name(int dip);
void dips_value(int dip, char *text, size_t size);
void dips_change(int dip, int step);        /* step 1 or -1, going round */
bool dips_busy(void);                       /* the arcade's own test menu is on: leave them alone */
void dips_store(void);                      /* into the board's EEPROM */

bool dips_free_play(void);

/* This machine among linked cabinets, 1 (the master) to 4; 0 alone. For the next power on */
void dips_set_cabinet(int number);

/* A sum of the game's memory, the same on two machines that have run the same game */
uint32_t dips_game_sum(void);

#endif
