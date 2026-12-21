/*
    video_test.c - video_fast.c against the game's video.c: random boards (no game data), every pixel compared.
    Usage: video_test [boards] [first seed]. Prints the time each took, so it is a small benchmark too.
*/
#include "s32/machine.h"
#include "s32/video.h"
#include "video_fast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void reference_init_graphics(const s32_graphics *graphics);
void reference_sprites(bool erase, bool draw);
void reference_draw_frame(void);
const uint32_t *reference_frame(int screen, int *width);

s32_machine s32_board;
static bool enabled[S32_SCREENS] = { true, true };

bool s32_display_enabled(int screen)
{
    return enabled[screen];
}

#define TILES 0x8000u
#define WORDS 0x10000u      /* of sprite graphics, repeated through the four banks */
#define HOLE  0x9000u       /* ... with nothing from here to the end */

static uint8_t pens[1024][256];
static const uint8_t *tile_pens[TILES];
static uint32_t words[WORDS];
static uint32_t colours[32768];
static uint32_t random_state = 1;

static uint32_t rnd(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static int one_in(uint32_t many)
{
    return rnd() % many == 0;
}

static uint32_t sprite_word(uint32_t place)
{
    place &= WORDS - 1;
    return place < HOLE ? words[place] : 0xffffffffu;
}

static const uint32_t *sprite_words(uint32_t place, uint32_t *count)
{
    place &= WORDS - 1;
    if (place >= HOLE)
        return NULL;
    *count = HOLE - place;
    return &words[place];
}

static void video_put(uint32_t offset, uint32_t value)
{
    ((uint16_t *)s32_board.video_ram)[(0x1ff00 + offset) / 2] = (uint16_t)value;
}

static void sprite_put(uint32_t index, uint32_t value)
{
    ((uint16_t *)s32_board.sprite_ram)[index] = (uint16_t)value;
}

static void make_graphics(void)
{
    for (unsigned tile = 0; tile < 1024; tile++)
        for (unsigned pixel = 0; pixel < 256; pixel++)
            pens[tile][pixel] = tile % 4 == 0 ? 0 : tile % 4 == 1 ? 1 + rnd() % 15 : one_in(3) ? rnd() & 15 : 0;
    for (unsigned tile = 0; tile < TILES; tile++)
        tile_pens[tile] = pens[tile % 1024];
    for (unsigned word = 0; word < WORDS; word++)
        words[word] = one_in(9) ? rnd() | 0xf : one_in(5) ? rnd() | 0xff : one_in(4) ? 0 : rnd();
    /* the reference's 8 bits a channel, as it writes them */
    for (uint32_t colour = 0; colour < 32768; colour++)
        colours[colour] = (colour & 31) << 19 | (colour >> 5 & 31) << 11 | (colour >> 10 & 31) << 3;
}

/* A board as a game would set it, with a register now and then as no game would */
static void make_board(int wild)
{
    uint16_t *ram = (uint16_t *)s32_board.video_ram;
    uint32_t list_end = 40 + rnd() % 200;

    for (uint32_t word = 0; word < S32_VIDEO_RAM_SIZE / 2; word++)
        ram[word] = (uint16_t)rnd();
    for (uint32_t offset = 0; offset < 0x100; offset += 2)
        video_put(offset, wild ? rnd() : 0);
    if (!wild)
    {
        video_put(0x00, (one_in(6) ? 0x8000 : 0) | (one_in(8) ? 0x200 : 0) | (one_in(4) ? rnd() & 0x410f : 0) | (one_in(3) ? 0x800 : 0));
        video_put(0x02, one_in(2) ? 0 : (rnd() & 0xffc0) | (one_in(3) ? rnd() & 0x3f : 0));
        video_put(0x04, one_in(2) ? 0 : (rnd() & 0xfc0f) | (one_in(3) ? 0x30 : 0));
        video_put(0x06, rnd());
        for (uint32_t offset = 0x10; offset < 0x40; offset += 2)
            video_put(offset, rnd());
        for (uint32_t offset = 0x40; offset < 0x50; offset += 2)
            video_put(offset, rnd());
        for (uint32_t offset = 0x50; offset < 0x58; offset += 2)
            video_put(offset, one_in(2) ? 0x200 : 0x100 + rnd() % 0x300);
        video_put(0x5c, rnd());
        video_put(0x5e, rnd());
        for (uint32_t offset = 0x60; offset < 0x88; offset += 2)
            video_put(offset, rnd());
        for (uint32_t offset = 0x88; offset < 0x8e; offset += 2)
            video_put(offset, rnd());
    }
    /* the text's page and characters mostly empty, as on a real screen */
    if (!one_in(4))
        for (uint32_t word = 0; word < 0x8000; word++)
            if (!one_in(4))
                ram[word & 0x7fff] = 0;

    for (int screen = 0; screen < S32_SCREENS; screen++)
    {
        for (uint32_t colour = 0; colour < 0x4000; colour++)
            s32_board.palette[screen][colour] = (uint16_t)rnd();
        for (uint32_t reg = 0; reg < 0x40; reg++)
            s32_board.mixer[screen][reg] = (uint16_t)rnd();
        if (!one_in(3))
            s32_board.mixer[screen][0x4e / 2] &= (uint16_t)~0x0800;     /* no blending */
    }
    s32_board.tilebank_external = (uint8_t)rnd();
    for (int reg = 0; reg < 8; reg++)
        s32_board.sprite_control_latched[reg] = (uint8_t)(one_in(3) ? rnd() : 0);

    for (uint32_t word = 0; word < S32_SPRITE_RAM_SIZE / 2; word++)
        sprite_put(word, rnd());
    for (uint32_t entry = 0; entry < list_end; entry++)
    {
        const uint32_t at = entry * 8;

        if (one_in(12))
        {
            sprite_put(at, 0x4000 | (rnd() & 0x3000) | (rnd() % 60));
            sprite_put(at + 1, 60 + rnd() % 200);
            sprite_put(at + 2, rnd() % 120);
            sprite_put(at + 3, 100 + rnd() % 330);
            sprite_put(at + 4, rnd() % 200);
            sprite_put(at + 5, rnd() % 220);
            sprite_put(at + 6, rnd() % 300);
            sprite_put(at + 7, rnd() % 400);
            continue;
        }
        if (one_in(20))
        {
            sprite_put(at, 0x8000 | (rnd() & 0x2000) | (entry + 1));
            sprite_put(at + 1, rnd() % 64);
            sprite_put(at + 2, rnd() % 64);
            continue;
        }
        sprite_put(at, rnd() & (one_in(6) ? 0x3fff : 0x33ff));
        sprite_put(at + 1, (1 + rnd() % 100) << 8 | (rnd() & 0xff));
        sprite_put(at + 2, (rnd() & 0xf000) | (one_in(12) ? rnd() & 0x3ff : rnd() % 160));
        sprite_put(at + 3, (rnd() & 0xa800) | (one_in(12) ? rnd() & 0x3ff : rnd() % 160));
        sprite_put(at + 4, rnd() % 260 - 20);
        sprite_put(at + 5, rnd() % 460 - 40);
    }
    sprite_put(list_end * 8, 0xc000);
    enabled[0] = !one_in(16);
    enabled[1] = !one_in(16);
}

static double seconds(void)
{
    return (double)clock() / CLOCKS_PER_SEC;
}

int main(int argc, char **argv)
{
    const int boards = argc > 1 ? atoi(argv[1]) : 200;
    const uint32_t first_seed = argc > 2 ? (uint32_t)atoi(argv[2]) : 1;
    const s32_graphics graphics = { tile_pens, TILES, sprite_word, 4 };
    double reference_time = 0, fast_time = 0;
    int wrong = 0;

    make_graphics();
    reference_init_graphics(&graphics);
    s32_video_init_graphics(&graphics);
    video_fast_format(4, colours);
    video_fast_sprite_words = sprite_words;
    for (int board = 0; board < boards; board++)
    {
        const bool erase = board == 0 || board % 7 != 0;
        double start;

        random_state = (first_seed + (uint32_t)board) * 2654435761u | 1u;
        make_board(board % 5 == 4);
        start = seconds();
        reference_sprites(erase, true);
        reference_draw_frame();
        reference_time += seconds() - start;
        start = seconds();
        s32_video_sprites(erase, true);
        s32_video_draw_frame();
        fast_time += seconds() - start;

        for (int screen = 0; screen < S32_SCREENS; screen++)
        {
            int width, fast_width, bad = 0;
            const uint32_t *one = reference_frame(screen, &width);
            const uint32_t *other = video_fast_frame(screen, &fast_width);

            for (int y = 0; y < S32_VIDEO_HEIGHT; y++)
                for (int x = 0; x < width; x++)
                    if (one[y * S32_VIDEO_MAX_WIDTH + x] != other[y * S32_VIDEO_MAX_WIDTH + x] && bad++ == 0)
                        printf("board %d screen %d: first difference at %d,%d: %06lx, not %06lx\n", board, screen, x, y,
                            (unsigned long)other[y * S32_VIDEO_MAX_WIDTH + x], (unsigned long)one[y * S32_VIDEO_MAX_WIDTH + x]);
            wrong += bad != 0 || width != fast_width;
        }
    }
    printf("%d boards, %d pictures wrong; a frame of both screens: video.c %.2f ms, video_fast.c %.2f ms\n", boards, wrong,
        1000 * reference_time / boards, 1000 * fast_time / boards);
    return wrong ? 10 : 0;
}
