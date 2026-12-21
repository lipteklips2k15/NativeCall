/*
    selftest.c - OutRunners TEST: a made-up scene (four scrolling layers, one of them zoomed, and 48 zoomed
    sprites, about what the game draws) through the port's own renderer, screen, sampler and AHI output.
    There is no game data in it: it shows that a machine can run the port, and how fast.
*/
#include "s32/machine.h"
#include "s32/video.h"
#include "sound/sampler.h"

#include "os.h"
#include "selftest.h"
#include "video_fast.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TILES      16
#define ALL_TILES  0x8000u
#define BALL       64               /* the sprite: pixels a side */
#define BALL_WORDS (BALL / 8)
#define SPRITES    48
#define TONE       100              /* samples: 446 Hz at the sampler's rate */
#define KEY_ESCAPE 0x45

static uint8_t tiles[TILES][256];
static const uint8_t *tile_pens[ALL_TILES];
static uint32_t ball[BALL * BALL_WORDS];
static int8_t tone[TONE + 1];

static const uint32_t *ball_words(uint32_t place, uint32_t *count)
{
    if (place >= BALL * BALL_WORDS)
        return NULL;
    *count = BALL * BALL_WORDS - place;
    return &ball[place];
}

static uint32_t no_word(uint32_t place)
{
    (void)place;
    return 0;
}

static void video_put(uint32_t offset, int value)
{
    ((uint16_t *)s32_board.video_ram)[(0x1ff00 + offset) / 2] = (uint16_t)value;
}

static uint16_t rgb(int red, int green, int blue)
{
    return (uint16_t)(red | green << 5 | blue << 10);
}

static void make_scene(void)
{
    uint16_t *cells = (uint16_t *)s32_board.video_ram;

    for (int tile = 0; tile < TILES; tile++)
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++)
            {
                const bool edge = x == 0 || y == 0 || x == 15 || y == 15;

                tiles[tile][y * 16 + x] = (uint8_t)(tile == 0 ? 0 : tile < 8 ? 1 + (x + y + tile) / 4 % 15
                    : edge ? 15 : (x + y) % 5 == 0 ? tile - 7 : 0);
            }
    for (uint32_t tile = 0; tile < ALL_TILES; tile++)
        tile_pens[tile] = tiles[tile % TILES];
    /* page 1: full; 2: every other cell; 3: a floor of stripes; 4: a few cells */
    for (int cell = 0; cell < 512; cell++)
    {
        const int x = cell % 32, y = cell / 32;

        cells[1 << 9 | cell] = (uint16_t)(0 << 4 | (1 + (x + y) % 7));
        cells[2 << 9 | cell] = (uint16_t)(1 << 4 | ((x ^ y) & 1 ? 8 + x % 8 : 0));
        cells[3 << 9 | cell] = (uint16_t)(2 << 4 | (y >= 8 ? 1 + x % 7 : 0));
        cells[4 << 9 | cell] = (uint16_t)(3 << 4 | (x % 6 == 0 && y % 4 == 0 ? 9 : 0));
    }
    for (int y = 0; y < BALL; y++)
        for (int x = 0; x < BALL; x++)
        {
            const int dx = 2 * x - BALL + 1, dy = 2 * y - BALL + 1, from = dx * dx + dy * dy;
            const uint32_t pen = from > BALL * BALL ? 0 : 1 + (uint32_t)(from * 12 / (BALL * BALL));

            ball[y * BALL_WORDS + x / 8] |= pen << (28 - 4 * (x % 8));
        }
    for (int screen = 0; screen < S32_SCREENS; screen++)
    {
        uint16_t *palette = s32_board.palette[screen], *mixer = s32_board.mixer[screen];

        for (int pen = 0; pen < 16; pen++)
        {
            palette[0x00 | pen] = rgb(2 + pen / 4, 4 + pen / 3, 12 + pen);          /* (a colour of a cell: 32 apart, */
            palette[0x100 | pen] = rgb(31, 10 + pen, 4);                           /*  bits 4-8 over the tile's own) */
            palette[0x200 | pen] = rgb(5 + pen, 14 + pen, 6);
            palette[0x300 | pen] = rgb(31, 31, pen * 2);
        }
        for (int cell = 0; cell < 0x400; cell++)
            palette[cell] = palette[(cell & 0x300) | (cell & 15)];
        for (int colour = 0; colour < 8; colour++)
            for (int pen = 0; pen < 16; pen++)
                palette[0x1000 | colour << 4 | pen] = rgb(colour & 1 ? 31 - pen * 2 : 6, colour & 2 ? 31 - pen * 2 : 6,
                    colour & 4 || !colour ? 31 - pen * 2 : 6);
        memset(mixer, 0, sizeof(s32_board.mixer[screen]));
        mixer[0x02 / 2] = 0x4a;     /* the sprites: palette from 0x1000, over all but NBG0 */
        mixer[0x22 / 2] = 0x0c;     /* NBG0-3 */
        mixer[0x24 / 2] = 0x02;
        mixer[0x26 / 2] = 0x08;
        mixer[0x28 / 2] = 0x06;
        s32_board.io_cnt[screen] = 2;
    }
}

static void move_scene(uint32_t frame)
{
    uint16_t *list = (uint16_t *)s32_board.sprite_ram;
    uint16_t *lines = (uint16_t *)s32_board.video_ram + 0x3000;     /* the line table: 0x04's top bits */
    const int zoom = 0x200 + (int)(0xc0 * sinf((float)frame / 40));

    video_put(0x00, 0);
    video_put(0x02, 0x30);                      /* no text, no bitmap */
    video_put(0x04, 0x3000 | 0x0001);           /* NBG2 scrolls by the row */
    for (int layer = 0; layer < 4; layer++)
    {
        static const uint8_t pages[4] = { 4, 1, 3, 2 };

        video_put(0x40 + 4 * layer, pages[layer] * 0x101);
        video_put(0x42 + 4 * layer, pages[layer] * 0x101);
        video_put(0x12 + 8 * layer, (int)frame * (layer + 1) / 2);
        video_put(0x16 + 8 * layer, layer == 1 ? (int)frame / 2 : 0);
        video_put(0x30 + 4 * layer, layer == 0 ? 160 : 0);
        video_put(0x32 + 4 * layer, layer == 0 ? 112 : 0);
    }
    video_put(0x50, zoom);
    video_put(0x54, 0x200);
    for (int y = 0; y < 224; y++)
        lines[y] = (uint16_t)(y < 128 ? 0 : (int)(frame * (uint32_t)(y - 120) / 16) & 0x3ff);
    for (int sprite = 0; sprite < SPRITES; sprite++)
    {
        const float turn = (float)(frame + (uint32_t)sprite * 13) / 60;
        const int size = 24 + sprite % 24 * 2 + (int)(12 * sinf(turn * 2));
        uint16_t *entry = &list[sprite * 8];

        entry[0] = 0;
        entry[1] = BALL << 8 | BALL_WORDS << 1;
        entry[2] = (uint16_t)size;
        entry[3] = (uint16_t)(size | (sprite & 1 ? 0x800 : 0));
        entry[4] = (uint16_t)(112 + (int)(80 * sinf(turn)));
        entry[5] = (uint16_t)(160 + (int)(130 * cosf(turn * 0.7f + (float)sprite)));
        entry[6] = 0;
        entry[7] = (uint16_t)((sprite >> 1 & 7) << 4);
    }
    list[SPRITES * 8] = 0xc000;
}

/* A chord: three voices on the left, three on the right */
static void start_sound(void)
{
    static const sampler_sample wave = { tone, TONE, 0, 15, 0, 0, 0, 15, 15, 0, 0 };
    static const uint16_t pitches[3] = { 0x0000, 0x0428, 0x07f8 };      /* (a pitch: octave and fraction) */

    for (int at = 0; at < TONE; at++)
        tone[at] = (int8_t)(100 * sinf(6.2831853f * (float)at / TONE));
    for (unsigned voice = 0; voice < 6; voice++)
    {
        sampler_set_side(voice, voice < 3 ? SAMPLER_LEFT : SAMPLER_RIGHT);
        sampler_set_pitch(voice, (uint16_t)(pitches[voice % 3] + (voice < 3 ? 0 : 0x1000)));
        sampler_set_sample(voice, &wave);
        sampler_set_level(voice, 0x18);
        sampler_start(voice);
    }
}

static void play_sound(void)
{
    enum { FRAME = SAMPLER_RATE / S32_FRAME_RATE + 1 };
    static int32_t samples[FRAME * 2];
    static int16_t mix[FRAME * 2];

    sampler_render(samples, FRAME);
    for (int at = 0; at < FRAME * 2; at++)
        mix[at] = (int16_t)(samples[at] / 3);
    os_sound_queue(mix, FRAME, FRAME * 6);
}

void selftest_run(const struct os_display *display, bool sound, bool both, uint32_t seconds)
{
    const s32_graphics graphics = { tile_pens, ALL_TILES, no_word, 4 };
    const int views = both ? 2 : 1;
    const uint64_t start = os_us();
    uint64_t next = start, drawing = 0, showing = 0, sounding = 0, last = start;
    uint32_t frames = 0, last_frames = 0;
    char text[80];

    make_scene();
    s32_video_init_graphics(&graphics);
    video_fast_sprite_words = ball_words;
    video_fast_screens(both ? 3 : 1);
    if (sound)
        start_sound();
    while (os_poll_events() && !os_key_pressed(KEY_ESCAPE) && (!seconds || os_us() - start < seconds * 1000000ull))
    {
        const uint64_t begin = os_us();
        uint64_t drawn, shown, done;

        move_scene(frames);
        s32_video_sprites(true, true);
        s32_video_draw_frame();
        drawn = os_us();
        for (int view = 0; view < views; view++)
        {
            int width;
            const void *pixels = video_fast_frame(view, &width);

            os_display_show(view, views, pixels, S32_VIDEO_MAX_WIDTH * display->pixel_bytes, width, S32_VIDEO_HEIGHT);
        }
        shown = os_us();
        if (sound)
            play_sound();
        done = os_us();
        drawing += drawn - begin;
        showing += shown - drawn;
        sounding += done - shown;
        frames++;
        if (done - last >= 1000000u)
        {
            sprintf(text, "%lu fps   Esc: end", (unsigned long)((frames - last_frames) * 1000000ull / (done - last)));
            os_display_text(text);
            last = done;
            last_frames = frames;
        }
        next += 1000000u / S32_FRAME_RATE;
        if (done > next)
            next = done;
        os_wait_until(next);
    }
    if (!frames)
        return;
    printf("%lu pictures in %lu ms. Each: drawing %.2f ms, to the screen %.2f ms, sound %.2f ms (%s, %lu gaps)\n",
        (unsigned long)frames, (unsigned long)((os_us() - start) / 1000), (double)drawing / frames / 1000,
        (double)showing / frames / 1000, (double)sounding / frames / 1000, sound ? "AHI" : "off",
        (unsigned long)os_sound_gaps());
}
