/* menu.h - the port's own pages over the stopped game */
#ifndef OUTRUNNERS_MENU_H
#define OUTRUNNERS_MENU_H

#include <stdbool.h>

struct os_display;

enum menu_choice { MENU_RESUME, MENU_TEST, MENU_RESTART, MENU_QUIT, MENU_HOST, MENU_JOIN, MENU_CABINETS };

/* 'views' 1: only 'screen' (0 left, 1 right) is shown */
void menu_set_up(const struct os_display *display, int views, int screen);
/* The pause menu, until the player chooses. 'fps' is changed in place, 'address' (its size 64) as well */
enum menu_choice menu_pause(bool *fps, char *address, bool network_game);
/* A box of lines ('\n') over the picture; it stays until the next picture */
void menu_message(const char *text);
/* ... until a key, or for 'ms' */
void menu_message_wait(const char *text, unsigned ms);
/* 1 for yes (Return, red), -1 for no (as below), 0 for neither, since the last call */
int menu_answer(void);
/* A key or button that means no (Escape, blue) since the last call */
bool menu_cancelled(void);

#endif
