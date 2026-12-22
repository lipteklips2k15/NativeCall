/*
    os.h - what the port asks of AmigaOS.

    The game's headers and the NDK's never meet in one file: os_*.c include the NDK and this header, main.c,
    video_fast.c and selftest.c the game's headers and this one, and only plain integers and pointers cross.
*/
#ifndef OUTRUNNERS_OS_H
#define OUTRUNNERS_OS_H

#include <stdint.h>

/* ---- os_tasks.c: runs body() on a stack of its own (a Shell gives 4 KB) ---- */
int os_run_with_stack(int (*body)(void), uint32_t stack_size);
void os_free_game_tasks(void);      /* those the game made; from the port's own, between two runs */

/* ---- os_main.c ---- */
int os_open(void);                  /* libraries and timer; 0 when one is missing (it has said so) */
struct os_arguments
{
    char assets[256];               /* the folder, "" for PROGDIR:assets */
    char join[64];                  /* the address of a network game's host */
    int both, right, no_sound, fps, test, argb, integer, automatic, host, cabinets;
    uint32_t mode, size, seconds, unit, port;
};
int os_arguments(struct os_arguments *arguments);   /* the Shell's; none from Workbench. 0: wrong, said */
void os_close(void);                /* everything below too; safe to call twice */
uint32_t os_ms(void);               /* milliseconds since os_open */
uint64_t os_us(void);               /* microseconds, the same clock */
void os_wait_until(uint64_t us);

/* ---- os_display.c ---- */
struct os_display
{
    int pixel_bytes;                /* 1, 2 or 4 */
    const uint32_t *pixels;         /* the screen's pixel for each of the 32768 RGB555 colours */
    int width, height;
    char text[128];                 /* what was opened */
};

/* Asks for a screen mode, the last one chosen to begin with. 0: cancelled. *mode_id stays 0 (pick one) without
   asl.library */
int os_display_choose(int views, uint32_t *mode_id);

/* A screen for 'views' pictures of 320x224 side by side; mode_id 0 picks one, at least 'size' wide. The pictures
   are scaled to it, 4:3, or with 'integer' to whole multiples. 'argb': they go through the graphics library's own
   conversion. NULL: no mode fits */
const struct os_display *os_display_open(int views, uint32_t mode_id, uint32_t size, int argb, int integer);
void os_display_close(void);
/* picture 'view' (0-1) of 'views': width x height pixels, pitch in bytes */
void os_display_show(int view, int views, const void *pixels, int pitch, int width, int height);
void os_display_clear(void);
void os_display_text(const char *text);     /* one line at the bottom; NULL clears it */
void os_message(const char *text);          /* Shell, or a requester when started from Workbench */

/* ---- controls ---- */
extern uint8_t os_keys[128];                /* by raw key code: 1 while held */
int os_poll_events(void);                   /* 0 once the user breaks the program (Ctrl-C) */
int os_key_pressed(int code);               /* since the last call */
char os_typed(void);                        /* the next character typed, 0: none */
const uint8_t *os_letter(char letter);      /* 8 rows of 8 pixels, the left one in bit 7 */

enum
{
    PAD_LEFT = 1, PAD_RIGHT = 2, PAD_UP = 4, PAD_DOWN = 8, PAD_RED = 16, PAD_BLUE = 32, PAD_YELLOW = 64,
    PAD_GREEN = 128, PAD_FORWARD = 256, PAD_REVERSE = 512, PAD_PLAY = 1024
};
uint32_t os_pad(int port);                  /* 0 with no joystick there */

/* ---- os_sound.c: ahi.device from a process of its own ---- */
int os_sound_open(uint32_t rate, uint32_t unit);    /* AHI's unit, 0-3. 0: no AHI, the game goes on without sound */
void os_sound_close(void);
/* 'frames' stereo samples; dropped when more than 'most' frames already wait */
void os_sound_queue(const int16_t *samples, uint32_t frames, uint32_t most);
uint32_t os_sound_gaps(void);               /* buffers that could not be filled in time */


/* ---- os_net.c: TCP, up to NET_SLOTS connections, by their slot ---- */
#define NET_SLOTS 3
const char *os_net_listen(int port);        /* NULL, or what is wrong */
int os_net_accept(int slot);                /* 1 once somebody has connected, into 'slot' */
void os_net_deaf(void);                     /* no more listening */
const char *os_net_connect(const char *name, int port);     /* into slot 0. NULL: on its way */
int os_net_connected(void);                 /* 1 yes, 0 not yet, -1 it failed (said once) */
int os_net_send(int slot, const void *data, int size);      /* all of it; 0: the connection is gone */
int os_net_receive(int slot, void *data, int size); /* the bytes that are here; -1: the connection is gone */
void os_net_wait(uint32_t ms);              /* until something comes on any, 'ms' at most */
void os_net_drop(int slot);
void os_net_address(char *text);            /* this machine's, 40 characters at most */
void os_net_close(void);                    /* everything */

#endif
