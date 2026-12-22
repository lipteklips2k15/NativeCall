/*
    net.h - two machines playing one game.

    Each runs the whole board, both players' screens, and shows its own. The game does the same whenever it is
    given the same controls, so those are all that crosses: what a player does at one frame is sent at once and
    used by both machines a few frames later (the delay, by the time a message takes).
*/
#ifndef OUTRUNNERS_NET_H
#define OUTRUNNERS_NET_H

#include <stdbool.h>
#include <stdint.h>

#define NET_PORT        4992
#define NET_EEPROM      128
#define NET_BACKUP_RAM  0xfa

struct seat_input                   /* a seat's controls as the board has them (the ports active low) */
{
    uint8_t port_a, port_b, port_e, wheel, gas, brake;
};

struct net_start                    /* what both start from: the host's memories */
{
    uint8_t eeprom[NET_EEPROM], backup_ram[NET_BACKUP_RAM];
};

enum net_result { NET_OK, NET_LEFT, NET_OUT_OF_STEP, NET_CANCELLED };

/* Asked again and again while something is waited for ('waited' ms so far): false gives up */
typedef bool (*net_patience)(uint32_t waited, bool other_paused);

/* A new connection's first words: what each end is. NULL, or what is wrong (the slot stays open) */
enum net_kind { NET_GUEST, NET_HOST, NET_HOST_CABINETS };
const char *net_greet(int slot, enum net_kind mine, enum net_kind *theirs, net_patience patience);

/* They have greeted, in slot 0: agree on the start. The host fills in 'start', the guest gets it. NULL, or
   what went wrong */
const char *net_begin(bool host, struct net_start *start, net_patience patience);
bool net_playing(void);
bool net_is_host(void);
int net_delay(void);
/* A frame's controls: 'mine' go out, both seats' for this frame come back. 'sum' (net_sum_due) is checked */
bool net_sum_due(void);
enum net_result net_frame(const struct seat_input *mine, uint32_t sum, struct seat_input seats[2],
    net_patience patience);
void net_pause(bool paused);        /* tells the other player */
void net_end(void);

#endif
