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
#define SKIP_MOST         5     /* pictures left out in a row */
#define SOUND_FRAMES_MOST 6     /* sound waiting beyond this many frames is dropped */
#define MAIN_STACK        (512u << 10)

/* raw key codes */
enum
{
    KEY_1 = 0x01, KEY_2 = 0x02, KEY_5 = 0x05, KEY_6 = 0x06, KEY_9 = 0x09, KEY_Q = 0x10, KEY_A = 0x20,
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

static uint8_t backup_ram_saved[BACKUP_RAM_SIZE];
static int wheel[PLAYERS] = { WHEEL_CENTRE, WHEEL_CENTRE }, gas[PLAYERS], brake[PLAYERS];

/* ---- what the board keeps with the power off ---- */

static void save_eeprom(void)
{
    uint8_t bytes[S32_EEPROM_WORDS * 2];
    FILE *file;

    if (!s32_board.eeprom.dirty || !(file = fopen(EEPROM_FILE, "wb")))
        return;
    for (int word = 0; word < S32_EEPROM_WORDS; word++)
    {
        bytes[word * 2] = (uint8_t)s32_board.eeprom.data[word];
        bytes[word * 2 + 1] = (uint8_t)(s32_board.eeprom.data[word] >> 8);
    }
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
        for (int word = 0; word < S32_EEPROM_WORDS; word++)
            s32_board.eeprom.data[word] = (uint16_t)(bytes[word * 2] | bytes[word * 2 + 1] << 8);
    fclose(file);
}

/* (halfwords in the host's order in the board's memory, low byte first in the file) */
static void swap_halfwords(uint8_t *to, const uint8_t *from)
{
    for (int at = 0; at < BACKUP_RAM_SIZE; at += 2)
    {
        to[at] = from[at + 1];
        to[at + 1] = from[at];
    }
}

static void save_backup_ram(void)
{
    const uint8_t *kept = &s32_board.shared_ram[BACKUP_RAM_START];
    uint8_t bytes[BACKUP_RAM_SIZE];
    FILE *file;

    if (memcmp(kept, backup_ram_saved, BACKUP_RAM_SIZE) == 0 || !(file = fopen(BACKUP_RAM_FILE, "wb")))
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

/* The keys that are the port's own. false: the player leaves */
static bool port_keys(void)
{
    if (!os_poll_events() || os_key_pressed(KEY_ESCAPE))
        return false;
    if (os_key_pressed(KEY_F3))
    {
        show_fps = !show_fps;
        os_display_text(NULL);
    }
    if (os_key_pressed(KEY_F4) && !arguments.both)
    {
        shown_screen ^= 1;
        video_fast_screens(1u << shown_screen);
    }
    return true;
}

static void on_controls_update(void)
{
    s32_inputs *input = &s32_board.input;

    if (!port_keys() || (arguments.seconds && os_ms() >= arguments.seconds * 1000))
    {
        program_stop();
        return;
    }
    for (int player = 0; player < PLAYERS; player++)
    {
        /* (player 2 has the other port, when a joypad and not the mouse is in it) */
        const uint32_t pad = os_pad(player == 0 ? 1 : 0);
        const uint8_t *keys = os_keys;
        const bool first = player == 0;
        const bool up = pad & (PAD_FORWARD), down = pad & (PAD_REVERSE);

        wheel[player] = steer(wheel[player], (first && keys[KEY_LEFT]) || (pad & PAD_LEFT),
            (first && keys[KEY_RIGHT]) || (pad & PAD_RIGHT));
        gas[player] = press(gas[player], (first && keys[KEY_UP]) || (pad & PAD_RED));
        brake[player] = press(brake[player], (first && keys[KEY_DOWN]) || (pad & PAD_BLUE));

        /* the ports are active low: a cleared bit is a pressed button */
        input->port_a[player] = (uint8_t)~(((first && keys[KEY_Q]) || up || (pad & PAD_UP) ? 0x01 : 0)
            | ((first && keys[KEY_A]) || down || (pad & PAD_DOWN) ? 0x02 : 0));
        input->port_b[player] = (uint8_t)~(((first && keys[KEY_SPACE]) || (pad & PAD_YELLOW) ? 0x01 : 0)
            | (first && keys[KEY_BRACKET_LEFT] ? 0x02 : 0) | (first && keys[KEY_BRACKET_RIGHT] ? 0x04 : 0));
        input->port_e[player] = (uint8_t)~((keys[KEY_5 + player] || (pad & PAD_GREEN) ? 0x04 : 0)
            | (keys[KEY_1 + player] || (pad & PAD_PLAY) ? 0x10 : 0));
    }
    if (os_keys[KEY_9])
        input->port_e[0] &= (uint8_t)~0x01;
    if (os_keys[KEY_F2])
        input->port_e[0] &= (uint8_t)~0x02;
    input->analog[0] = (uint8_t)wheel[0];
    input->analog[1] = (uint8_t)gas[0];
    input->analog[2] = (uint8_t)brake[0];
    input->analog[3] = (uint8_t)wheel[1];
    input->analog[6] = (uint8_t)gas[1];
    input->analog[7] = (uint8_t)brake[1];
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
        sound_end_frame(s32_board.cycles);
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
        game_sound_open();
    load_eeprom();
    load_backup_ram();
    program_reset();
    program_frame_done = on_frame_done;
    next_frame = os_us();
    second_start = os_ms();
    if (arguments.seconds)
        arguments.seconds += os_ms() / 1000;    /* (of play, not of loading) */
    program_run();
    save_eeprom();
    save_backup_ram();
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
