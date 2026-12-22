/*
    cabinets.h - up to four machines as the arcade's linked cabinets, eight seats in one race.

    The game has this itself: every cabinet runs its own two seats, puts their two race records into its link board's
    memory each frame and finds everybody's there. This is the link board, with the records going over TCP/IP: each
    guest is connected to the host, which passes the records on. All stay on the same frame; the others' records are
    those of a few frames ago (the delay), one's own are at once there.
*/
#ifndef OUTRUNNERS_CABINETS_H
#define OUTRUNNERS_CABINETS_H

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

#define CABINETS 4

enum cabinets_result
{
    CABINETS_OK,
    CABINETS_CHANGED,       /* one has left: the others start anew, with new numbers */
    CABINETS_OVER,          /* the host has left, or nobody else is there */
    CABINETS_CANCELLED
};

/* The host, while it waits for guests: 'slot' is a connection (os.h) that net_greet has found to be one */
void cabinets_open(void);
int cabinets_free_slot(void);                       /* -1: all are there */
void cabinets_add(int slot);
int cabinets_lobby(void);                           /* the machines there now, this one included */
bool cabinets_start(net_patience patience);         /* false: somebody has left, or no patience */

/* A guest, connected in slot 0: until the host starts. 'machines' (0: not told yet) as the host counts them */
void cabinets_join(void);
enum cabinets_result cabinets_wait_start(int *machines);

bool cabinets_playing(void);
int cabinets_number(void);                          /* this machine's, 1 (the host) to 4 */
int cabinets_count(void);
int cabinets_delay(void);

/* The link board's frame, on its memory: the own records go out, everybody's come in */
enum cabinets_result cabinets_frame(uint8_t *memory, bool board_on, net_patience patience);
void cabinets_pause(bool paused);
void cabinets_end(void);

#endif
