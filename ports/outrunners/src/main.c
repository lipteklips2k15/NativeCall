/*
    main.c - OutRunners on the Amiga: the front-end around the decompiled game, after ports/sdl2/main.c of
    outrunners-decomp (Sebastian Toyos, license:BSD-3-Clause).

    The game and its board run as they are. When VBLANK starts the picture is drawn and shown, when the board
    reads the controls it gets the keyboard and the joypads, and when a frame is done its sound is queued and
    the rest of its 1/60 s waited for. A machine too slow for that leaves pictures out, not game frames.
*/
#include "s32/machine.h"
#include "s32/program.h"
#include "s32/video.h"
#include "sound/output.h"
#include "game/assets.h"

#include "cabinets.h"
#include "dips.h"
#include "menu.h"
#include "net.h"
#include "os.h"
#include "selftest.h"
#include "video_fast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const uint32_t *assets_sprite_words(uint32_t place, uint32_t *count);   /* (patches/outrunners-amiga.patch) */

#define PLAYERS           2
#define WHEEL_LEFT        0x10
#define WHEEL_CENTRE      0x80
#define WHEEL_RIGHT       0xf0
#define WHEEL_TURN        6
#define WHEEL_RETURN      8
#define PEDAL_PRESS       0x20
#define PEDAL_LIFT        0x30
#define BACKUP_RAM_START  0x1f00
#define BACKUP_RAM_SIZE   0xfa
#define EEPROM_FILE       "PROGDIR:orunners.eeprom"         /* the PC port's files, byte for byte */
#define BACKUP_RAM_FILE   "PROGDIR:orunners.bookkeeping"
#define ADDRESS_FILE      "PROGDIR:orunners.network"        /* the last host joined */
#define SKIP_MOST         5     /* pictures left out in a row */
#define SOUND_FRAMES_MOST 6     /* sound waiting beyond this many frames is dropped */
#define MAIN_STACK        (512u << 10)

/* raw key codes */
enum
{
    KEY_1 = 0x01, KEY_2 = 0x02, KEY_5 = 0x05, KEY_6 = 0x06, KEY_9 = 0x09, KEY_Q = 0x10, KEY_P = 0x19, KEY_A = 0x20,
    KEY_BRACKET_LEFT = 0x1a, KEY_BRACKET_RIGHT = 0x1b, KEY_SPACE = 0x40, KEY_ESCAPE = 0x45,
    KEY_UP = 0x4c, KEY_DOWN = 0x4d, KEY_RIGHT = 0x4e, KEY_LEFT = 0x4f, KEY_F2 = 0x51, KEY_F3 = 0x52, KEY_F4 = 0x53
};

static struct os_arguments arguments;
static const struct os_display *display;
static bool sound;
static int shown_screen;            /* the one shown alone */
static bool show_fps;

static uint64_t next_frame;         /* when the next frame is due, in microseconds */
static uint32_t frame_remainder;
static bool fresh = true;           /* the sprites shown now have not been in a picture yet */
static int lists_skipped, pictures_skipped;

static uint32_t second_start, pictures, frames_run;
static uint64_t drawing_time;

/* why the game stops, and so what comes after */
static enum { STOP_QUIT, STOP_RESTART, STOP_HOST, STOP_JOIN, STOP_CABINETS, STOP_AGAIN } stop_reason;
static bool stopping;
static bool menu_wanted;
static int test_frames;             /* the test button is held for the menu */
static bool borrowed;               /* the records are a network game's host's: not to be saved */
static bool settings_borrowed;      /* the settings are, or are a linked cabinet's */
static uint64_t sound_base;         /* the sound's clock goes on when the board's starts again */
static char host_address[64];
static uint32_t end_at;             /* SECONDS */

static uint8_t backup_ram_saved[BACKUP_RAM_SIZE];
static int wheel[PLAYERS] = { WHEEL_CENTRE, WHEEL_CENTRE }, gas[PLAYERS], brake[PLAYERS];

/* ---- what the board keeps with the power off ---- */

static void eeprom_to_bytes(uint8_t *bytes)
{
    for (int word = 0; word < S32_EEPROM_WORDS; word++)
    {
        bytes[word * 2] = (uint8_t)s32_board.eeprom.data[word];
        bytes[word * 2 + 1] = (uint8_t)(s32_board.eeprom.data[word] >> 8);
    }
}

static void eeprom_from_bytes(const uint8_t *bytes)
{
    for (int word = 0; word < S32_EEPROM_WORDS; word++)
        s32_board.eeprom.data[word] = (uint16_t)(bytes[word * 2] | bytes[word * 2 + 1] << 8);
}

static void save_eeprom(void)
{
    uint8_t bytes[S32_EEPROM_WORDS * 2];
    FILE *file;

    if (settings_borrowed || !s32_board.eeprom.dirty || !(file = fopen(EEPROM_FILE, "wb")))
        return;
    eeprom_to_bytes(bytes);
    if (fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes))
        s32_board.eeprom.dirty = false;
    fclose(file);
}

static void load_eeprom(void)
{
    uint8_t bytes[S32_EEPROM_WORDS * 2];
    FILE *file = fopen(EEPROM_FILE, "rb");

    if (!file)
        return;
    if (fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes))
        eeprom_from_bytes(bytes);
    fclose(file);
}

/* (halfwords in the host's order in the board's memory, low byte first in the file) */
static void swap_halfwords(uint8_t *to, const uint8_t *from)
{
    for (int at = 0; at < BACKUP_RAM_SIZE; at += 2)
    {
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        to[at] = from[at + 1];
        to[at + 1] = from[at];
#else
        to[at] = from[at];          /* (test/os_pc.c's) */
        to[at + 1] = from[at + 1];
#endif
    }
}

static void save_backup_ram(void)
{
    const uint8_t *kept = &s32_board.shared_ram[BACKUP_RAM_START];
    uint8_t bytes[BACKUP_RAM_SIZE];
    FILE *file;

    if (borrowed || memcmp(kept, backup_ram_saved, BACKUP_RAM_SIZE) == 0 || !(file = fopen(BACKUP_RAM_FILE, "wb")))
        return;
    swap_halfwords(bytes, kept);
    if (fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes))
        memcpy(backup_ram_saved, kept, BACKUP_RAM_SIZE);
    fclose(file);
}

static void load_backup_ram(void)
{
    uint8_t bytes[BACKUP_RAM_SIZE];
    FILE *file = fopen(BACKUP_RAM_FILE, "rb");

    if (!file)
        return;
    if (fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes))
    {
        swap_halfwords(&s32_board.shared_ram[BACKUP_RAM_START], bytes);
        memcpy(backup_ram_saved, &s32_board.shared_ram[BACKUP_RAM_START], BACKUP_RAM_SIZE);
    }
    fclose(file);
}

/* ---- the picture ---- */

static bool behind(void)
{
    return os_us() > next_frame + 1000000u / S32_FRAME_RATE;
}

/* The board draws its sprites a frame before they are seen, so a picture is given up here */
static void on_sprites_due(bool erase, bool draw)
{
    const uint64_t start = os_us();

    if (draw)
    {
        const bool skip = behind() && lists_skipped < SKIP_MOST;

        lists_skipped = skip ? lists_skipped + 1 : 0;
        video_fast_skip_sprites(skip);
        fresh = true;
    }
    s32_video_sprites(erase, draw);
    drawing_time += os_us() - start;
}

static void show_picture(void)
{
    const int views = arguments.both ? 2 : 1;

    for (int view = 0; view < views; view++)
    {
        int width;
        const void *pixels = video_fast_frame(arguments.both ? view : shown_screen, &width);

        os_display_show(view, views, pixels, S32_VIDEO_MAX_WIDTH * display->pixel_bytes, width, S32_VIDEO_HEIGHT);
    }
}

static void on_frame_shown(void)
{
    uint64_t start;

    if (!video_fast_ready() || (!fresh && behind() && pictures_skipped < SKIP_MOST))
    {
        pictures_skipped++;
        return;
    }
    start = os_us();
    pictures_skipped = 0;
    fresh = false;
    s32_video_draw_frame();
    show_picture();
    drawing_time += os_us() - start;
    pictures++;
}

/* Once a second: the pictures and game frames in it, and the time a picture took */
static void count_frame(void)
{
    const uint32_t now = os_ms(), passed = now - second_start;
    char text[80];

    frames_run++;
    if (passed < 1000)
        return;
    if (show_fps)
    {
        const uint32_t each = pictures ? (uint32_t)(drawing_time / pictures) : 0;

        sprintf(text, "%lu fps, game %lu%%, %lu.%lu ms a picture, %lu gaps", (unsigned long)(pictures * 1000 / passed),
            (unsigned long)(frames_run * 100000 / S32_FRAME_RATE / passed), (unsigned long)(each / 1000),
            (unsigned long)(each % 1000 / 100), (unsigned long)os_sound_gaps());
        os_display_text(text);
    }
    second_start = now;
    pictures = frames_run = 0;
    drawing_time = 0;
}

/* ---- the controls ---- */

static int clamp(int value, int low, int high)
{
    return value < low ? low : (value > high ? high : value);
}

static int steer(int position, bool left, bool right)
{
    if (left != right)
        return clamp(position + (right ? WHEEL_TURN : -WHEEL_TURN), WHEEL_LEFT, WHEEL_RIGHT);
    if (position < WHEEL_CENTRE)
        return position + WHEEL_RETURN > WHEEL_CENTRE ? WHEEL_CENTRE : position + WHEEL_RETURN;
    return position - WHEEL_RETURN < WHEEL_CENTRE ? WHEEL_CENTRE : position - WHEEL_RETURN;
}

static int press(int position, bool held)
{
    return clamp(position + (held ? PEDAL_PRESS : -PEDAL_LIFT), 0, 0xff);
}

static void stop(int reason)
{
    stop_reason = reason;
    stopping = true;
    program_stop();
}

/* The keys that are the port's own. false: the player leaves */
static bool port_keys(void)
{
    static uint32_t pad_before;
    const uint32_t pad = os_pad(1);

    if (!os_poll_events())
        return false;
    while (os_typed())
        ;
    /* (the green button is the coin's, when there are coins) */
    if (os_key_pressed(KEY_ESCAPE) || os_key_pressed(KEY_P)
        || ((pad & ~pad_before & PAD_GREEN) && dips_free_play()))
        menu_wanted = true;
    pad_before = pad;
    if (os_key_pressed(KEY_F3))
    {
        show_fps = !show_fps;
        os_display_text(NULL);
    }
    if (os_key_pressed(KEY_F4) && !arguments.both)
    {
        shown_screen ^= 1;
        video_fast_screens(1u << shown_screen);
        menu_set_up(display, 1, shown_screen);
    }
    return true;
}

/* A seat's controls: player 1 has the keyboard and the joystick port, player 2 the other port, when a joypad and
   not the mouse is in it */
static struct seat_input read_seat(int player)
{
    const uint32_t pad = os_pad(player == 0 ? 1 : 0);
    const uint8_t *keys = os_keys;
    const bool first = player == 0;
    struct seat_input seat;

    wheel[player] = steer(wheel[player], (first && keys[KEY_LEFT]) || (pad & PAD_LEFT),
        (first && keys[KEY_RIGHT]) || (pad & PAD_RIGHT));
    gas[player] = press(gas[player], (first && keys[KEY_UP]) || (pad & PAD_RED));
    brake[player] = press(brake[player], (first && keys[KEY_DOWN]) || (pad & PAD_BLUE));

    /* the ports are active low: a cleared bit is a pressed button */
    seat.port_a = (uint8_t)~(((first && keys[KEY_Q]) || (pad & (PAD_FORWARD | PAD_UP)) ? 0x01 : 0)
        | ((first && keys[KEY_A]) || (pad & (PAD_REVERSE | PAD_DOWN)) ? 0x02 : 0));
    seat.port_b = (uint8_t)~(((first && keys[KEY_SPACE]) || (pad & PAD_YELLOW) ? 0x01 : 0)
        | (first && keys[KEY_BRACKET_LEFT] ? 0x02 : 0) | (first && keys[KEY_BRACKET_RIGHT] ? 0x04 : 0));
    seat.port_e = (uint8_t)~((keys[KEY_5 + player] || (pad & PAD_GREEN) ? 0x04 : 0)
        | (keys[KEY_1 + player] || (pad & PAD_PLAY) ? 0x10 : 0));
    seat.wheel = (uint8_t)wheel[player];
    seat.gas = (uint8_t)gas[player];
    seat.brake = (uint8_t)brake[player];
    return seat;
}

/* While the other machine is waited for */
static bool wait_for_other(uint32_t waited, bool other_paused)
{
    static int said;                /* what is on the screen: 1 waiting, 2 paused */
    const int say = other_paused ? 2 : 1;

    if (waited < 300 && !other_paused)
    {
        said = 0;
        return true;
    }
    if (said != say)
    {
        menu_message(other_paused ? "Another player has paused.\n\nEscape: leave the game"
            : "Waiting for the other player...\n\nEscape: leave the game");
        said = say;
    }
    return !menu_cancelled();
}

/* Both seats' controls for this frame. false: the network game is over */
static bool network_controls(struct seat_input seats[2])
{
    const uint64_t start = os_us();
    struct seat_input mine = seats[0];
    enum net_result result;

    mine.port_e |= (uint8_t)~0x14;  /* (start and coin; not the service and test buttons) */
    result = net_frame(&mine, net_sum_due() ? dips_game_sum() : 0, seats, wait_for_other);
    if (result == NET_OK)
    {
        next_frame += os_us() - start;      /* (waiting is not being slow: no pictures left out for it) */
        return true;
    }
    if (result != NET_CANCELLED)
        menu_message_wait(result == NET_LEFT ? "The other player has left."
            : "The two games are no longer the\nsame. The network game ends here.", 4000);
    return false;
}

/* The link board's frame (the game's machine.c): the other cabinets' records */
extern void (*s32_link_board)(void);

static void on_link_board(void)
{
    const uint64_t start = os_us();

    if (stopping || !cabinets_playing())
        return;
    switch (cabinets_frame(s32_board.comm_ram, s32_board.comm_cn != 0, wait_for_other))
    {
        case CABINETS_OK:
            next_frame += os_us() - start;
            return;
        case CABINETS_CHANGED:
            stop(STOP_AGAIN);
            return;
        case CABINETS_OVER:
            menu_message_wait(cabinets_number() == 1 ? "All the others have left." : "The host has left.", 4000);
            break;
        case CABINETS_CANCELLED:
            break;
    }
    stop(STOP_RESTART);
}

static void on_controls_update(void)
{
    s32_inputs *input = &s32_board.input;
    struct seat_input seats[2];

    if (!port_keys() || (end_at && os_ms() >= end_at))
    {
        stop(STOP_QUIT);
        return;
    }
    seats[0] = read_seat(0);
    seats[1] = read_seat(1);
    if (net_playing() && !network_controls(seats))
    {
        stop(STOP_RESTART);
        return;
    }
    for (int player = 0; player < PLAYERS; player++)
    {
        input->port_a[player] = seats[player].port_a;
        input->port_b[player] = seats[player].port_b;
        input->port_e[player] = seats[player].port_e;
    }
    if (!net_playing() && !cabinets_playing())
    {
        if (os_keys[KEY_9])
            input->port_e[0] &= (uint8_t)~0x01;
        if (os_keys[KEY_F2] || test_frames)
            input->port_e[0] &= (uint8_t)~0x02;
        if (test_frames)
            test_frames--;
    }
    input->analog[0] = seats[0].wheel;
    input->analog[1] = seats[0].gas;
    input->analog[2] = seats[0].brake;
    input->analog[3] = seats[1].wheel;
    input->analog[6] = seats[1].gas;
    input->analog[7] = seats[1].brake;
}

static void pause_game(void)
{
    const uint32_t start = os_ms();
    enum menu_choice choice;

    menu_wanted = false;
    net_pause(true);
    cabinets_pause(true);
    choice = menu_pause(&show_fps, host_address, net_playing() || cabinets_playing());
    os_display_text(NULL);
    if (end_at)
        end_at += os_ms() - start;
    next_frame = os_us();
    second_start = os_ms();
    pictures = frames_run = 0;
    drawing_time = 0;
    switch (choice)
    {
        case MENU_RESUME:  net_pause(false); cabinets_pause(false); break;
        case MENU_TEST:    test_frames = 4; break;
        case MENU_RESTART: stop(STOP_RESTART); break;
        case MENU_QUIT:    stop(STOP_QUIT); break;
        case MENU_HOST:    stop(STOP_HOST); break;
        case MENU_JOIN:    stop(STOP_JOIN); break;
        case MENU_CABINETS: stop(STOP_CABINETS); break;
    }
}

/* ---- the frame ---- */

static void pace(void)
{
    const uint64_t now = os_us();

    next_frame += 1000000u / S32_FRAME_RATE;
    if ((frame_remainder += 1000000u % S32_FRAME_RATE) >= S32_FRAME_RATE)
    {
        frame_remainder -= S32_FRAME_RATE;
        next_frame++;
    }
    if (now > next_frame + 250000u)
        next_frame = now;       /* far behind: start over rather than race to catch up */
    os_wait_until(next_frame);
}

static void on_frame_done(void)
{
    if (sound)
    {
        const int16_t *mix;
        size_t count;

        if (s32_board.time_passes)
            s32_board.time_passes(s32_board.cycles);
        sound_end_frame(sound_base + s32_board.cycles);
        mix = sound_frame_mix(&count);
        os_sound_queue(mix, (uint32_t)count, sound_mix_rate() / S32_FRAME_RATE * SOUND_FRAMES_MOST);
    }
    if (program_frames() % 600 == 0)
    {
        save_eeprom();
        save_backup_ram();
    }
    count_frame();
    pace();
    if (menu_wanted)
        pause_game();
}

static void on_irq_changed(bool asserted)
{
    program_irq_line(asserted);
}

static void on_log(const char *message)
{
    (void)message;
}

/* ---- the start ---- */

static const char *game_folder(void)
{
    return arguments.assets[0] ? arguments.assets : "PROGDIR:assets";
}

static bool have_game(void)
{
    char text[600];
    FILE *probe;

    snprintf(text, sizeof(text), "%s/data/layout.json", game_folder());
    if ((probe = fopen(text, "rb")))
    {
        fclose(probe);
        return true;
    }
    snprintf(text, sizeof(text), "The game's data is not in %s.\n"
        "Extract it from your own ROM set on a PC (see README.md)\n"
        "and copy the folder 'assets' next to this program.\n"
        "OutRunners TEST checks picture and sound without it.", game_folder());
    os_message(text);
    return false;
}

static bool load_game(void)
{
    const uint32_t start = os_ms();
    const char *problem;
    char text[600];

    os_display_text("Loading...");
    if ((problem = assets_load(game_folder())) != NULL)
    {
        os_display_close();
        snprintf(text, sizeof(text), "The game's data cannot be read:\n%s", problem);
        os_message(text);
        return false;
    }
    os_display_text(NULL);
    printf("Loaded in %lu ms\n", (unsigned long)(os_ms() - start));
    return true;
}

/* The mode comes from the arguments or the requester, which asks again after one that cannot be used */
static bool open_display(void)
{
    const int views = arguments.both ? 2 : 1;
    const bool ask = !arguments.mode && !arguments.size && !arguments.automatic;

    do
    {
        if (ask && !os_display_choose(views, &arguments.mode))
            return false;
        display = os_display_open(views, arguments.mode, arguments.size, arguments.argb, arguments.integer);
        if (!display)
            os_message(arguments.mode ? "That screen mode cannot be used: it is too small, or did not open."
                : "No screen mode fits the game.");
    }
    while (!display && ask && arguments.mode);
    if (!display)
        return false;
    printf("%s\n", display->text);
    video_fast_format(display->pixel_bytes, display->pixels);
    video_fast_screens(arguments.both ? 3 : 1u << shown_screen);
    return true;
}

/* ---- a network game's start ---- */

static void load_address(void)
{
    FILE *file = fopen(ADDRESS_FILE, "r");

    if (arguments.join[0])
        strcpy(host_address, arguments.join);
    else if (file && fscanf(file, "%63s", host_address) != 1)
        host_address[0] = '\0';
    if (file)
        fclose(file);
}

static void save_address(void)
{
    FILE *file = fopen(ADDRESS_FILE, "w");

    if (!file)
        return;
    fprintf(file, "%s\n", host_address);
    fclose(file);
}

static bool still_patient(uint32_t waited, bool other_paused)
{
    (void)other_paused;
    return waited < 15000 && !menu_cancelled();
}

static bool barely_patient(uint32_t waited, bool other_paused)
{
    (void)other_paused;
    return waited < 3000 && !menu_cancelled();
}

/* The host of linked cabinets: takes in guests until the player says go, or all are there. false: cancelled */
static bool gather_cabinets(void)
{
    char text[240], own[40];
    int shown = 0;

    os_net_address(own);
    cabinets_open();
    for (;;)
    {
        const int slot = cabinets_free_slot();
        int there, answer;

        if (slot >= 0 && os_net_accept(slot) > 0)
        {
            enum net_kind theirs;

            if (net_greet(slot, NET_HOST_CABINETS, &theirs, barely_patient) == NULL)
                cabinets_add(slot);
            else
                os_net_drop(slot);
        }
        there = cabinets_lobby();
        if (there != shown)
        {
            snprintf(text, sizeof(text), "%d of %d cabinets are here.\n\nThis Amiga's address:\n  %s\n\n%s\nEscape: cancel",
                there, CABINETS, own, there > 1 ? "Return: start now" : "");
            menu_message(text);
            shown = there;
        }
        answer = menu_answer();
        if (answer < 0)
            return false;
        if (there == CABINETS || (answer > 0 && there > 1))
        {
            if (cabinets_start(barely_patient))
                return true;
            shown = 0;
        }
        os_wait_until(os_us() + 20000);
    }
}

/* A guest of linked cabinets: until the host starts. NULL, or what went wrong ("": the player knows) */
static const char *wait_for_start(void)
{
    char text[120];
    int shown = -1, there;

    cabinets_join();
    for (;;)
    {
        const enum cabinets_result result = cabinets_wait_start(&there);

        if (result == CABINETS_CHANGED)
            return NULL;
        if (result == CABINETS_OVER)
            return "The host has left.";
        if (there != shown)
        {
            snprintf(text, sizeof(text), "%d of %d cabinets are here.\n\nWaiting for the host to start.\n\nEscape: cancel",
                there, CABINETS);
            menu_message(text);
            shown = there;
        }
        if (menu_cancelled())
            return "";
        os_net_wait(20);
        os_wait_until(os_us() + 1000);
    }
}

/* Finds the other machines and agrees on the start; for a game of two the host's memories are in 'start'. NET_GUEST:
   no game, and the player knows; else the kind of game */
static enum net_kind find_others(enum net_kind mine, struct net_start *start)
{
    const int port = arguments.port ? (int)arguments.port : NET_PORT;
    const char *problem = mine == NET_GUEST ? os_net_connect(host_address, port) : os_net_listen(port);
    enum net_kind game = mine, theirs;
    char text[200], own[40];
    int state;

    if (!problem && mine == NET_HOST_CABINETS)
    {
        if (gather_cabinets())
        {
            os_net_deaf();
            return mine;
        }
        problem = "";
    }
    if (!problem)
    {
        if (mine == NET_HOST)
        {
            os_net_address(own);
            snprintf(text, sizeof(text), "Waiting for the other player.\n\nThis Amiga's address:\n  %s\n\nEscape: cancel",
                own);
        }
        else
            snprintf(text, sizeof(text), "Calling\n  %.34s\n\nEscape: cancel", host_address);
        menu_message(text);
        while ((state = mine == NET_HOST ? os_net_accept(0) : os_net_connected()) == 0)
        {
            if (menu_cancelled())
            {
                os_net_close();
                return NET_GUEST;
            }
            os_wait_until(os_us() + 20000);
        }
        if (state < 0)
            problem = "Nobody is hosting there.";
        else
        {
            os_net_deaf();
            if (mine == NET_GUEST)
                save_address();
            menu_message("Connected. Starting...");
            problem = net_greet(0, mine, &theirs, still_patient);
            if (!problem && mine == NET_GUEST)
                game = theirs;
            if (!problem)
                problem = game == NET_HOST_CABINETS ? wait_for_start() : net_begin(mine == NET_HOST, start, still_patient);
        }
    }
    if (!problem)
        return game;
    cabinets_end();
    if (problem[0])
        menu_message_wait(problem, 5000);
    return NET_GUEST;
}

/* ---- the machine ---- */

static void sound_time_passes(uint64_t cycles)
{
    sound_run(sound_base + cycles);
}

/* On from cold, with this machine's own memories or 'start's */
static void power_on(const struct net_start *start)
{
    sound_base += s32_board.cycles;
    s32_init(NULL);
    borrowed = settings_borrowed = start != NULL && !net_is_host();
    dips_set_cabinet(0);
    if (start)
    {
        eeprom_from_bytes(start->eeprom);
        swap_halfwords(&s32_board.shared_ram[BACKUP_RAM_START], start->backup_ram);
    }
    else
    {
        load_eeprom();
        load_backup_ram();
    }
    program_reset();
}

static void show_seat(int screen)
{
    shown_screen = screen;
    video_fast_screens(arguments.both ? 3 : 1u << screen);
    menu_set_up(display, arguments.both ? 2 : 1, screen);
}

static void play(void)
{
    s32_board.irq_changed = on_irq_changed;
    s32_board.controls_update = on_controls_update;
    s32_board.log = on_log;
    s32_board.frame_timing = true;
    s32_board.program_at = data_byte_at;
    s32_init(NULL);
    s32_video_init_graphics(assets_graphics());
    video_fast_sprite_words = assets_sprite_words;
    s32_board.sprites_due = on_sprites_due;
    s32_board.frame_shown = on_frame_shown;
    if (sound)
    {
        game_sound_open();
        s32_board.time_passes = sound_time_passes;
    }
    program_frame_done = on_frame_done;
    load_address();
    show_seat(shown_screen);
    if (arguments.seconds)
        end_at = os_ms() + arguments.seconds * 1000;    /* (of play, not of loading) */
    s32_link_board = on_link_board;
    stop_reason = arguments.host ? (arguments.cabinets ? STOP_CABINETS : STOP_HOST)
        : (arguments.join[0] ? STOP_JOIN : STOP_RESTART);
    while (stop_reason != STOP_QUIT)
    {
        const int reason = stop_reason;
        struct net_start start;
        enum net_kind game = NET_GUEST;         /* (none) */

        power_on(NULL);
        if (reason == STOP_AGAIN)
        {
            char text[80];

            game = NET_HOST_CABINETS;
            snprintf(text, sizeof(text), "One has left.\nStarting again with %d.", cabinets_count());
            menu_message_wait(text, 2000);
        }
        else if (reason != STOP_RESTART)
        {
            eeprom_to_bytes(start.eeprom);
            swap_halfwords(start.backup_ram, &s32_board.shared_ram[BACKUP_RAM_START]);
            game = find_others(reason == STOP_HOST ? NET_HOST : (reason == STOP_CABINETS ? NET_HOST_CABINETS : NET_GUEST),
                &start);
        }
        if (game == NET_HOST)
        {
            power_on(&start);
            show_seat(net_is_host() ? 0 : 1);
        }
        else if (game == NET_HOST_CABINETS)
        {
            dips_set_cabinet(cabinets_number());
            printf("Linked: cabinet %d of %d, %d frames behind\n", cabinets_number(), cabinets_count(), cabinets_delay());
            settings_borrowed = true;
            borrowed = cabinets_number() != 1;
            show_seat(0);
        }
        os_display_clear();
        menu_wanted = stopping = false;
        next_frame = os_us();
        second_start = os_ms();
        stop_reason = STOP_QUIT;
        program_run();
        save_eeprom();
        save_backup_ram();
        os_free_game_tasks();
        if (net_playing())
            net_end();
        if (cabinets_playing() && stop_reason != STOP_AGAIN)
            cabinets_end();
        if (game != NET_GUEST && stop_reason != STOP_AGAIN)
            show_seat(arguments.right);
    }
}

static int port_main(void)
{
    if (!os_open())
        return 20;
    shown_screen = arguments.right;
    show_fps = arguments.fps;
    if (!arguments.test && !have_game())
        return 10;
    if (!open_display())
        return 5;
    if (!arguments.test && !load_game())
        return 10;
    if (!arguments.no_sound)
    {
        sound = os_sound_open(sound_mix_rate(), arguments.unit);
        printf(sound ? "Sound: ahi.device, unit %lu\n" : "ahi.device unit %lu did not open: no sound\n",
            (unsigned long)arguments.unit);
    }
    if (arguments.test)
        selftest_run(display, sound, arguments.both, arguments.seconds);
    else
        play();
    os_close();
    return 0;
}

int main(void)
{
    int result;

    if (!os_arguments(&arguments))
        return 20;
    atexit(os_close);       /* (the game leaves by exit() when it cannot go on) */
    result = os_run_with_stack(port_main, MAIN_STACK);
    os_close();
    return result;
}
