/*
    video_fast.c - the System Multi 32 video for a 68k: the same pictures as the game's own
    runtime/src/video.c (which this file replaces and follows), made with less work per pixel.

    video.c asks a function for every pixel of every layer and works each colour out from its registers.
    Here a tile's row of 16 pixels is read at once, sprites that need no clipping are drawn without tests,
    empty layers leave the mixer's lists row by row, and the palette is turned into the screen's own pixel
    format once a picture. test/video_test.c draws random boards with both and compares every pixel.

    Derived from video.c by Sebastian Toyos, license:BSD-3-Clause, which follows MAME's
    sega/segas32_v.cpp by Aaron Giles, license:BSD-3-Clause.
*/
#include "s32/video.h"

#include "s32/machine.h"
#include "video_fast.h"

#include <stdlib.h>
#include <string.h>

#define WIDTH   S32_VIDEO_MAX_WIDTH
#define HEIGHT  S32_VIDEO_HEIGHT

enum
{
    LAYER_TEXT, LAYER_NBG0, LAYER_NBG1, LAYER_NBG2, LAYER_NBG3, LAYER_BITMAP, LAYER_SPRITES, LAYER_BACKDROP,
    LAYERS
};

typedef struct area
{
    int left, right, top, bottom;
} area;

typedef struct layer
{
    uint16_t pixels[HEIGHT][WIDTH];
    bool empty[HEIGHT];
} layer;

typedef struct clip_runs
{
    uint8_t list_of_row[256];
    uint16_t lists[256][16];
} clip_runs;

/* A row of a layer from column 'from' up to 'to' into 'out' (from the row's start): how many transparent */
typedef int (*span_source)(const void *row, int from, int to, uint16_t *out);

/* The colours of a layer: 5 bits to 5 bits, in place, with the offsets added; the second set darkened */
typedef struct colour_tables
{
    uint16_t red[2][32], green[2][32], blue[2][32];
} colour_tables;

typedef struct mix_layer
{
    uint16_t palette_base;
    uint16_t sprite_blend;
    uint8_t blend;
    uint8_t index;
    uint8_t priority;
    uint8_t shift;
    uint8_t offsets;
} mix_layer;

typedef struct sprite_drawing
{
    uint16_t *row;
    const area *inside;
    const area *outside;
    bool outside_row;
    bool indirect;
    bool shadow;
    bool bits8;
    int color;
    int transparent_bits;
    uint16_t table[16];
    uint32_t pens[2][16];       /* 4 bits a pen: its pixel, or SKIP; [1] for a word's first and last */
} sprite_drawing;

#define SKIP 0x10000u

static struct
{
    s32_graphics graphics;
    area visible;
    layer layers[LAYERS];
    uint16_t backdrop[HEIGHT];
    uint16_t sprites[S32_SCREENS][2][HEIGHT][WIDTH];
    bool sprites_drawn[2];      /* the buffer holds its list */
    bool sprites_dirty[S32_SCREENS][2];
    int shown_sprites;
    uint32_t frame[S32_SCREENS][HEIGHT][WIDTH];     /* in the screen's format */
    clip_runs runs;
} video;

static int pixel_bytes = 4;
static const uint32_t *output;
static unsigned screens = 3;
static bool skip_sprites;

const uint32_t *(*video_fast_sprite_words)(uint32_t place, uint32_t *count);

/* ---- the board's memories ---- */

static inline bool bit(uint32_t value, int number)
{
    return (value >> number) & 1;
}

static int sign_extend(uint32_t value, int bits)
{
    const uint32_t sign = 1u << (bits - 1);

    return (int)((value & ((sign << 1) - 1)) ^ sign) - (int)sign;
}

static inline int shift_down(int value, int count)
{
    return value >= 0 ? value >> count : ~(~value >> count);
}

/* (video_ram and sprite_ram are aligned: s32_machine has words before them) */
static inline uint16_t video_word(uint32_t index)
{
    return ((const uint16_t *)s32_board.video_ram)[index & 0xffff];
}

static inline uint8_t video_byte(uint32_t address)
{
    return s32_board.video_ram[(address ^ S32_BYTE_LANE) & (S32_VIDEO_RAM_SIZE - 1)];
}

static inline uint16_t video_reg(uint32_t offset)
{
    return video_word((0x1ff00 + offset) / 2);
}

static inline uint16_t mixer_register(int screen, uint32_t offset)
{
    return s32_board.mixer[screen][offset / 2];
}

static inline uint16_t sprite_word(uint32_t index)
{
    return ((const uint16_t *)s32_board.sprite_ram)[index & 0xffff];
}

static void clip_area(area *target, const area *bounds)
{
    if (bounds->left > target->left)
        target->left = bounds->left;
    if (bounds->right < target->right)
        target->right = bounds->right;
    if (bounds->top > target->top)
        target->top = bounds->top;
    if (bounds->bottom < target->bottom)
        target->bottom = bounds->bottom;
}

/* ---- clip windows (as video.c has them: they are worked out once a layer, not once a pixel) ---- */

static void window_of(int number, bool flip, area *window)
{
    const uint32_t at = 0x60 + 8 * (uint32_t)number;
    const int left = video_reg(at) & 0x1ff;
    const int top = video_reg(at + 2) & 0xff;
    const int right = (video_reg(at + 4) & 0x1ff) + 1;
    const int bottom = (video_reg(at + 6) & 0xff) + 1;

    if (!flip)
    {
        window->left = left;
        window->right = right;
        window->top = top;
        window->bottom = bottom;
    }
    else
    {
        window->left = video.visible.right + 1 - right;
        window->right = video.visible.right + 1 - left;
        window->top = video.visible.bottom + 1 - bottom;
        window->bottom = video.visible.bottom + 1 - top;
    }
}

static void sort_by_left(const area *windows, int *order)
{
    for (int index = 1; index < 5; index++)
    {
        const int key = order[index];
        int place = index - 1;

        while (place >= 0 && windows[order[place]].left > windows[key].left)
        {
            order[place + 1] = order[place];
            place--;
        }
        order[place + 1] = key;
    }
}

static void merge_windows(uint16_t *list, const area *windows, const int *order, int set, const area *edges)
{
    uint16_t *end = list;

    *end++ = (uint16_t)edges->left;
    for (int index = 0; index < 5; index++)
    {
        const area *window = &windows[order[index]];

        if (!bit((uint32_t)set, order[index]))
            continue;
        if (end != list + 1 && window->left <= end[-1])
        {
            if (window->right > end[-1])
                end[-1] = (uint16_t)window->right;
        }
        else
        {
            *end++ = (uint16_t)window->left;
            *end++ = (uint16_t)window->right;
        }
    }
    *end = (uint16_t)edges->right;
}

static void line_window(int number, int line, bool flip, uint32_t table, const area *edges, area *window, int *crossing)
{
    const uint16_t left = video_word(table + 0x100 * (uint32_t)(number - 2) + (uint32_t)line);
    const uint16_t right = video_word(table + 0x200 + 0x100 * (uint32_t)(number - 2) + (uint32_t)line);

    if (left == 0xffff || right == 0xffff)
        *crossing &= ~(1 << number);
    else if (!flip)
    {
        window->left = left & 0x1ff;
        window->right = (right & 0x1ff) + 1;
    }
    else
    {
        window->left = video.visible.right + 1 - ((right & 0x1ff) + 1);
        window->right = video.visible.right + 1 - (left & 0x1ff);
    }
    clip_area(window, edges);
    if (window->left >= window->right)
        *crossing &= ~(1 << number);
}

static bool find_clip_runs(bool enabled, bool outside, int selected, clip_runs *runs)
{
    const bool flip = bit(video_reg(0x00), 9);
    const uint16_t line_control = video_reg(0x04);
    const bool line_windows = bit(line_control, 4) || bit(line_control, 5);
    const area edges = { video.visible.left, video.visible.right + 1, video.visible.top, video.visible.bottom + 1 };
    area windows[5];
    int order[5];

    memset(runs->list_of_row, 0, sizeof(runs->list_of_row));
    memset(runs->lists, 0, enabled ? sizeof(runs->lists) : sizeof(runs->lists[0]));
    runs->lists[0][0] = (uint16_t)edges.left;
    runs->lists[0][1] = (uint16_t)edges.right;
    if (!enabled)
        return true;

    for (int number = 0; number < 5; number++)
    {
        window_of(number, flip, &windows[number]);
        clip_area(&windows[number], &edges);
        order[number] = number;
    }
    sort_by_left(windows, order);
    for (int set = 1; set < 32; set++)
        if (set & selected)
            merge_windows(runs->lists[set], windows, order, set, &edges);

    for (int y = edges.top; y < edges.bottom; y++)
    {
        int crossing = 0;
        area row_windows[5];
        int row_order[5];

        for (int number = 0; number < 5; number++)
            if (bit((uint32_t)selected, number) && y >= windows[number].top && y < windows[number].bottom)
                crossing |= 1 << number;
        if (!line_windows)
        {
            runs->list_of_row[y] = (uint8_t)crossing;
            continue;
        }

        for (int number = 0; number < 5; number++)
        {
            row_windows[number] = windows[number];
            row_order[number] = number;
        }
        for (int number = 2; number <= 3; number++)
            if (bit(line_control, number + 2) && bit((uint32_t)selected, number))
                line_window(number, flip ? video.visible.bottom - y : y, flip, (uint32_t)(line_control >> 10) * 0x400,
                    &edges, &row_windows[number], &crossing);
        sort_by_left(row_windows, row_order);
        merge_windows(runs->lists[32 + y], row_windows, row_order, crossing, &edges);
        runs->list_of_row[y] = (uint8_t)(32 + y);
    }
    return outside;
}

/* (the count of transparent pixels is video.c's to the letter: where windows overlap it counts some twice,
   and 'empty' hides the row or not by it) */
static void draw_row(layer *out, int y, const uint16_t *runs, bool drawn, span_source span, const void *row)
{
    uint16_t *pixels = out->pixels[y];
    int transparent = 0;

    for (;; runs++, drawn = !drawn)
    {
        const int from = runs[0], to = runs[1] < WIDTH ? runs[1] : WIDTH;

        if (from < to)
        {
            if (drawn)
                transparent += span(row, from, to, pixels);
            else
                memset(&pixels[from], 0, (size_t)(to - from) * sizeof(*pixels));
        }
        if (!drawn)
            transparent += runs[1] - runs[0];
        if (runs[1] > video.visible.right)
            break;
    }
    out->empty[y] = transparent == video.visible.right + 1 - video.visible.left;
}

/* ---- the tilemaps ---- */

static int pages_of(int number, int *pages)
{
    const uint16_t upper = video_reg(0x40 + 4 * (uint32_t)number);
    const uint16_t lower = video_reg(0x42 + 4 * (uint32_t)number);

    pages[0] = upper & 0x7f;
    pages[1] = (upper >> 8) & 0x7f;
    pages[2] = lower & 0x7f;
    pages[3] = (lower >> 8) & 0x7f;
    return (s32_board.tilebank_external >> (2 * number)) & 3;
}

static void flips_of(int number, bool *flip_x, bool *flip_y)
{
    const uint16_t control = video_reg(0x00);
    const bool screen_flip = bit(control, 9);
    const bool layer_flip = bit(control, number);

    *flip_x = layer_flip ? !screen_flip : screen_flip;
    *flip_y = (layer_flip && !bit(control, 8)) ? !screen_flip : screen_flip;
}

typedef struct tile_row
{
    const uint16_t *cells[2];   /* the row's 32 cells in the left and right page */
    uint32_t bank;
    int line;                   /* in the tile, 0-15 */
    uint32_t start;             /* the source column at the left edge: whole (scrolled) or 12.20 (zoomed) */
    uint32_t step;
} tile_row;

static void place_row(tile_row *row, const int *pages, int bank, int line)
{
    const uint16_t *words = (const uint16_t *)s32_board.video_ram;

    row->cells[0] = &words[(uint32_t)pages[0] << 9 | (uint32_t)(line >> 4) << 5];
    row->cells[1] = &words[(uint32_t)pages[1] << 9 | (uint32_t)(line >> 4) << 5];
    row->bank = (uint32_t)bank << 13;
    row->line = line & 15;
}

/* The 16 pens of a cell's row in its tile (from the left before its flip) */
static inline const uint8_t *cell_pens(const tile_row *row, uint32_t cell)
{
    const uint32_t tile = row->bank | (cell & 0x1fff);
    const int line = (cell & 0x8000) ? 15 - row->line : row->line;

    return &video.graphics.tile_pens[tile < video.graphics.tile_count ? tile : tile % video.graphics.tile_count][line * 16];
}

/* One source pixel to a screen pixel, left to right: cell by cell */
static int straight_span(const void *source, int from, int to, uint16_t *out)
{
    const tile_row *row = source;
    uint32_t column = row->start + (uint32_t)(from - video.visible.left);
    uint16_t *at = &out[from], *const end = &out[to];
    int transparent = 0;

    while (at < end)
    {
        const uint32_t cell = row->cells[(column >> 9) & 1][(column >> 4) & 31];
        const uint8_t *pens = cell_pens(row, cell);
        const uint32_t colour = (cell & 0x1ff0);
        uint32_t x = column & 15;
        int count = 16 - (int)x;

        if (count > end - at)
            count = (int)(end - at);
        column += (uint32_t)count;
        if (count == 16)
        {
            /* (a whole tile row with nothing in it is common) */
            uint32_t words[4];

            memcpy(words, pens, 16);
            if (!(words[0] | words[1] | words[2] | words[3]))
            {
                memset(at, 0, 16 * sizeof(*at));
                at += 16;
                transparent += 16;
                continue;
            }
        }
        if (cell & 0x4000)
        {
            pens += 16 - x;
            for (; count; count--)
            {
                const uint32_t pen = *--pens;

                *at++ = (uint16_t)(pen ? colour | pen : (transparent++, 0));
            }
        }
        else
        {
            pens += x;
            for (; count; count--)
            {
                const uint32_t pen = *pens++;

                *at++ = (uint16_t)(pen ? colour | pen : (transparent++, 0));
            }
        }
    }
    return transparent;
}

/* Any step, in 12.20: the cell is looked up again only when the column leaves it */
static int zoomed_span(const void *source, int from, int to, uint16_t *out)
{
    const tile_row *row = source;
    const uint32_t step = row->step;
    uint32_t column = row->start + step * (uint32_t)(from - video.visible.left);
    uint32_t known = ~0u, colour = 0, flip = 0;
    const uint8_t *pens = NULL;
    int transparent = 0;

    for (int x = from; x < to; x++, column += step)
    {
        const uint32_t place = (column >> 24) & 63;
        uint32_t pen;

        if (place != known)
        {
            const uint32_t cell = row->cells[place >> 5][place & 31];

            known = place;
            pens = cell_pens(row, cell);
            colour = cell & 0x1ff0;
            flip = (cell & 0x4000) ? 15 : 0;
        }
        pen = pens[((column >> 20) & 15) ^ flip];
        out[x] = (uint16_t)(pen ? colour | pen : (transparent++, 0));
    }
    return transparent;
}

static void draw_zoomed(int number)
{
    const uint32_t scroll = 0x10 + 8 * (uint32_t)number;
    const uint32_t center = 0x30 + 4 * (uint32_t)number;
    int pages[4];
    const int bank = pages_of(number, pages);
    bool flip_x, flip_y;
    int x_zoom = video_reg(0x50 + 4 * (uint32_t)number) & 0xfff;
    int y_zoom = bit(video_reg(0x00), 14) ? video_reg(0x52 + 4 * (uint32_t)number) & 0xfff : x_zoom;
    uint32_t x_step, y_step, x_start, source_y;
    const bool first_drawn = find_clip_runs(bit(video_reg(0x02), 11 + number), bit(video_reg(0x02), 6 + number),
        (video_reg(0x06) >> (4 * number)) & 0x0f, &video.runs);

    flips_of(number, &flip_x, &flip_y);
    if (x_zoom < 0x80)
        x_zoom = 0x80;
    if (y_zoom < 0x80)
        y_zoom = 0x80;
    x_step = (0x200u << 20) / (uint32_t)x_zoom;
    y_step = (0x200u << 20) / (uint32_t)y_zoom;

    x_start = (uint32_t)(video_reg(scroll + 2) & 0x3ff) << 20;
    x_start += (uint32_t)(video_reg(scroll) & 0xff00) << 4;
    source_y = (uint32_t)(video_reg(scroll + 6) & 0x1ff) << 20;
    source_y += (uint32_t)(video_reg(scroll + 4) & 0xfe00) << 4;
    x_start -= (uint32_t)sign_extend(video_reg(center), x_zoom != 0x200 ? 10 : 9) * x_step;
    source_y -= (uint32_t)sign_extend(video_reg(center + 2), y_zoom != 0x200 ? 10 : 9) * y_step;
    x_start += (uint32_t)video.visible.left * x_step;
    source_y += (uint32_t)video.visible.top * y_step;
    if (flip_y)
    {
        source_y += (uint32_t)(video.visible.bottom - 2 * video.visible.top) * y_step;
        y_step = 0u - y_step;
    }
    if (flip_x)
    {
        x_start += (uint32_t)(video.visible.right - 2 * video.visible.left) * x_step;
        x_step = 0u - x_step;
    }

    for (int y = video.visible.top; y <= video.visible.bottom; y++, source_y += y_step)
    {
        const bool straight = x_step == 1u << 20;
        tile_row row;

        place_row(&row, &pages[(source_y >> 27) & 2], bank, (source_y >> 20) & 0xff);
        row.start = straight ? x_start >> 20 : x_start;
        row.step = x_step;
        draw_row(&video.layers[LAYER_NBG0 + number], y, video.runs.lists[video.runs.list_of_row[y]], first_drawn,
            straight ? straight_span : zoomed_span, &row);
    }
}

static void draw_scrolled(int number)
{
    const uint16_t line_control = video_reg(0x04);
    const uint32_t table = (uint32_t)(line_control >> 10) * 0x400 + 0x100 * (uint32_t)(number - 2);
    const bool line_windows = bit(line_control, number + 2);
    const bool row_scroll = bit(line_control, number - 2) && !line_windows;
    const bool row_select = bit(line_control, number) && !line_windows;
    const int x_scroll = (video_reg(0x12 + 8 * (uint32_t)number) & 0x3ff) - (video_reg(0x30 + 4 * (uint32_t)number) & 0x1ff);
    const int y_scroll = video_reg(0x16 + 8 * (uint32_t)number) & 0x1ff;
    int pages[4];
    const int bank = pages_of(number, pages);
    bool flip_x, flip_y;
    const bool first_drawn = find_clip_runs(bit(video_reg(0x02), 11 + number), bit(video_reg(0x02), 6 + number),
        (video_reg(0x06) >> (4 * number)) & 0x0f, &video.runs);

    flips_of(number, &flip_x, &flip_y);
    for (int y = video.visible.top; y <= video.visible.bottom; y++)
    {
        const int line = flip_y ? video.visible.bottom - y : y;
        int source_y = y_scroll + line;
        int x_start = (flip_x ? video.visible.right : video.visible.left) + x_scroll;
        tile_row row;

        if (row_scroll)
            x_start += video_word(table + (uint32_t)line) & 0x3ff;
        if (row_select)
            source_y = (y_scroll + video_word(table + 0x200 + (uint32_t)line)) & 0x1ff;
        place_row(&row, &pages[(source_y >> 7) & 2], bank, source_y & 0xff);
        /* (flipped: a step of -1, as the zoomed layers' in 12.20) */
        row.start = flip_x ? (uint32_t)x_start << 20 : (uint32_t)x_start;
        row.step = 0u - (1u << 20);
        draw_row(&video.layers[LAYER_NBG0 + number], y, video.runs.lists[video.runs.list_of_row[y]], first_drawn,
            flip_x ? zoomed_span : straight_span, &row);
    }
}

/* ---- the text, the bitmap and the backdrop ---- */

static void draw_text(void)
{
    const bool flip = bit(video_reg(0x00), 9);
    const uint16_t control = video_reg(0x5c);
    const uint32_t page = (uint32_t)((control >> 4) & 0x1f) << 11;
    const uint32_t characters = (uint32_t)(control & 7) << 9;
    layer *text = &video.layers[LAYER_TEXT];

    for (int y = video.visible.top; y <= video.visible.bottom; y++)
    {
        const uint32_t line = (uint32_t)(flip ? 255 - y : y);
        uint16_t *row = text->pixels[y];
        uint32_t any = 0;

        for (int x = video.visible.left; x <= video.visible.right; x += 8)
        {
            /* (both widths, 320 and 416, are whole cells) */
            const uint32_t place = (uint32_t)(flip ? 511 - x : x) >> 3;
            const uint32_t cell = video_word(page | (line >> 3) << 6 | place);
            const uint32_t at = (characters | (cell & 0x1ff)) * 32 + (line & 7) * 4;
            const uint32_t colour = ((cell >> 9) & 0x7f) << 4;
            uint32_t pens = (uint32_t)video_byte(at) << 24 | (uint32_t)video_byte(at + 1) << 16
                | (uint32_t)video_byte(at + 2) << 8 | video_byte(at + 3);

            if (!pens)
            {
                memset(&row[x], 0, 8 * sizeof(*row));
                continue;
            }
            any = 1;
            if (flip)
                for (int index = 0; index < 8; index++, pens >>= 4)
                    row[x + index] = (uint16_t)((pens & 15) ? colour | (pens & 15) : 0);
            else
                for (int index = 0; index < 8; index++, pens <<= 4)
                    row[x + index] = (uint16_t)((pens >> 28) ? colour | (pens >> 28) : 0);
        }
        text->empty[y] = !any;
    }
}

typedef struct bitmap_row
{
    uint32_t start;
    int x_scroll;
    int color;
    bool bits8;
} bitmap_row;

static int bitmap_span(const void *source, int from, int to, uint16_t *out)
{
    const bitmap_row *row = source;
    int transparent = 0;

    for (int x = from; x < to; x++)
    {
        const int column = (x + row->x_scroll) & 0x1ff;
        int pixel;

        if (row->bits8)
        {
            pixel = video_byte(row->start + (uint32_t)column) + row->color;
            out[x] = (pixel & 0xff) ? (uint16_t)pixel : 0;
        }
        else
        {
            pixel = ((video_word(row->start + (uint32_t)column / 4) >> (4 * (column & 3))) & 0x0f) + row->color;
            out[x] = (pixel & 0x0f) ? (uint16_t)pixel : 0;
        }
        transparent += out[x] == 0;
    }
    return transparent;
}

static void draw_bitmap(void)
{
    const bool bits8 = bit(video_reg(0x00), 11);
    const int x_scroll = video_reg(0x88) & 0x1ff;
    const int y_scroll = video_reg(0x8a) & 0x1ff;
    const int color = (video_reg(0x8c) << 4) & 0x1fff0 & ~((1 << (bits8 ? 8 : 4)) - 1);
    const bool first_drawn = find_clip_runs(bit(video_reg(0x02), 15), bit(video_reg(0x02), 10), 0x10, &video.runs);

    for (int y = video.visible.top; y <= video.visible.bottom; y++)
    {
        const bitmap_row row = {
            bits8 ? 512 * (uint32_t)((y + y_scroll) & 0xff) : 128 * (uint32_t)((y + y_scroll) & 0x1ff),
            x_scroll, color, bits8
        };

        draw_row(&video.layers[LAYER_BITMAP], y, video.runs.lists[video.runs.list_of_row[y]], first_drawn,
            bitmap_span, &row);
    }
}

/* One colour a row: the mixer needs no row of pixels for it */
static void draw_backdrop(void)
{
    const uint16_t control = video_reg(0x5e);
    const bool flip = bit(video_reg(0x00), 9);

    for (int y = video.visible.top; y <= video.visible.bottom; y++)
        video.backdrop[flip ? video.visible.bottom - y : y] =
            (uint16_t)((control & 0x1e00) + (bit(control, 15) ? (control + y) & 0x1ff : 0));
}

static int draw_layers(void)
{
    const uint16_t control = video_reg(0x00);
    const uint16_t off = video_reg(0x02);
    const uint16_t more_off = video_reg(0x8e);
    int drawn = 0;

    if (!bit(off, 0) && !bit(more_off, 1))
    {
        draw_zoomed(0);
        drawn |= 1 << LAYER_NBG0;
    }
    if (!bit(off, 1) && !bit(more_off, 2))
    {
        draw_zoomed(1);
        drawn |= 1 << LAYER_NBG1;
    }
    if (!bit(off, 2) && !bit(more_off, 3) && !bit(control, 12))
    {
        draw_scrolled(2);
        drawn |= 1 << LAYER_NBG2;
    }
    if (!bit(off, 3) && !bit(more_off, 4) && !bit(control, 13))
    {
        draw_scrolled(3);
        drawn |= 1 << LAYER_NBG3;
    }
    if (!bit(off, 4) && !bit(more_off, 0))
    {
        draw_text();
        drawn |= 1 << LAYER_TEXT;
    }
    if (!bit(off, 5) && !bit(more_off, 5))
    {
        draw_bitmap();
        drawn |= 1 << LAYER_BITMAP;
    }
    draw_backdrop();
    return drawn;
}

/* ---- sprites ---- */

/* The words of a sprite's row, one after another */
typedef struct word_reader
{
    const uint32_t *words;
    uint32_t left;              /* of those that lie together */
    uint32_t bank, index;
    bool from_ram;
} word_reader;

static uint32_t next_word_slow(word_reader *from)
{
    const uint32_t index = from->index++;

    if (from->from_ram)
    {
        const uint8_t *at = &s32_board.sprite_ram[(index & 0x7fff) * 4];

        return (uint32_t)at[0 ^ S32_BYTE_LANE] << 24 | (uint32_t)at[1 ^ S32_BYTE_LANE] << 16
            | (uint32_t)at[2 ^ S32_BYTE_LANE] << 8 | at[3 ^ S32_BYTE_LANE];
    }
    if (video_fast_sprite_words)
    {
        const uint32_t offset = index & 0xfffff;
        uint32_t count = 0;
        const uint32_t *words = video_fast_sprite_words(from->bank << 20 | offset, &count);

        if (!words)
            return 0xffffffffu;
        if (count > 0x100000 - offset)
            count = 0x100000 - offset;      /* (the bank starts again after its end) */
        from->words = words + 1;
        from->left = count - 1;
        return *words;
    }
    return video.graphics.sprite_word(from->bank << 20 | (index & 0xfffff));
}

static inline uint32_t next_word(word_reader *from)
{
    if (from->left)
    {
        from->left--;
        from->index++;
        return *from->words++;
    }
    return next_word_slow(from);
}

/* What a pen puts in the buffer, or SKIP. 'skipped_pen': as video.c's put_sprite_pixel */
static inline uint32_t pen_pixel(const sprite_drawing *sprite, int pen, int skipped_pen)
{
    int pixel;

    if (pen == skipped_pen)
        return SKIP;
    if (!sprite->indirect)
        return pen == 0 ? SKIP : (uint32_t)(sprite->color | pen);
    pixel = sprite->bits8 ? sprite->table[pen >> 4] | (pen & 0x0f) : sprite->table[pen];
    return (pixel & sprite->transparent_bits) == sprite->transparent_bits ? SKIP : (uint32_t)pixel;
}

/* A row, built four times: with and without clipping, drawn or as a shadow */
static inline __attribute__((always_inline)) void sprite_row(const sprite_drawing *sprite, word_reader *from,
    int x, int x_end, int x_delta, int x_zoom, int end_pen, bool clipped, bool shadow)
{
    const int bits = sprite->bits8 ? 8 : 4;
    const int last = 32 / bits - 1;
    const int pen_mask = (1 << bits) - 1;
    uint16_t *const row = sprite->row;
    int x_accumulator = 0;

    while (x != x_end)
    {
        uint32_t word = next_word(from);
        int pen = 0;

        for (int index = 0; index <= last; index++, word <<= bits)
        {
            const bool end = index == 0 || index == last;

            pen = (int)(word >> (32 - bits));
            if (x_accumulator < 0x10000 && x != x_end)
            {
                const uint32_t pixel = bits == 4 ? sprite->pens[end][pen] : pen_pixel(sprite, pen, end ? end_pen : 0);

                do
                {
                    if (pixel != SKIP
                        && (!clipped || (x >= sprite->inside->left && x <= sprite->inside->right
                            && !(sprite->outside_row && x >= sprite->outside->left && x <= sprite->outside->right))))
                    {
                        if (shadow)
                            row[x] &= 0x7fff;
                        else
                            row[x] = (uint16_t)pixel;
                    }
                    x += x_delta;
                    x_accumulator += x_zoom;
                } while (x_accumulator < 0x10000 && x != x_end);
            }
            x_accumulator -= 0x10000;
        }
        if (end_pen != 0 && pen == pen_mask)
            break;
    }
}

static void draw_sprite_row(const sprite_drawing *sprite, bool from_ram, uint32_t bank, uint32_t address,
    int x, int x_end, int x_delta, int x_zoom, int end_pen)
{
    const int low = x_delta > 0 ? x : x_end + 1, high = x_delta > 0 ? x_end - 1 : x;
    word_reader from = { NULL, 0, bank, address, from_ram };

    if (low >= sprite->inside->left && high <= sprite->inside->right && !sprite->outside_row)
    {
        if (!sprite->shadow)
            sprite_row(sprite, &from, x, x_end, x_delta, x_zoom, end_pen, false, false);
        else
            sprite_row(sprite, &from, x, x_end, x_delta, x_zoom, end_pen, false, true);
    }
    else if (!sprite->shadow)
        sprite_row(sprite, &from, x, x_end, x_delta, x_zoom, end_pen, true, false);
    else
        sprite_row(sprite, &from, x, x_end, x_delta, x_zoom, end_pen, true, true);
}

static int draw_sprite(uint32_t entry, int x_offset, int y_offset, const area *inside, const area *outside)
{
    static const uint16_t transparent_bits[4][4] = {
        { 0x7fff, 0x3fff, 0x1fff, 0x0fff },
        { 0x3fff, 0x1fff, 0x0fff, 0x07ff },
        { 0x3fff, 0x1fff, 0x0fff, 0x07ff },
        { 0x1fff, 0x0fff, 0x07ff, 0x03ff }
    };
    const uint8_t *latched = s32_board.sprite_control_latched;
    const uint16_t flags = sprite_word(entry);
    const uint16_t size = sprite_word(entry + 1);
    const uint16_t height_word = sprite_word(entry + 2);
    const uint16_t width_word = sprite_word(entry + 3);
    const bool table_inline = bit(flags, 12);
    const bool from_ram = bit(flags, 10);
    const bool flip_y = bit(flags, 7);
    const bool flip_x = bit(flags, 6);
    const int source_height = size >> 8;
    const int height = height_word & 0x3ff;
    const int width = width_word & 0x3ff;
    const int screen = bit(width_word, 11);
    const int taken = (bit(flags, 13) && table_inline) ? 2 : 0;
    uint32_t bank;
    sprite_drawing sprite;
    int source_width, end_pen, x, y, x_end, y_end, x_zoom, y_zoom;
    int x_delta = 1, y_delta = 1, y_accumulator = 0;
    uint32_t address = sprite_word(entry + 6) | (uint32_t)(height_word & 0xf000) << 4;

    if (!bit(screens, screen))
        return taken;
    sprite.bits8 = bit(flags, 9);
    source_width = sprite.bits8 ? (size & 0x3f) : ((size >> 1) & 0x3f);
    if (source_width == 0 || source_height == 0 || width == 0 || height == 0)
        return taken;

    /* its place first: many entries are outside the clip, and need nothing else */
    x = sign_extend(sprite_word(entry + 5), 12) + (bit(flags, 4) ? x_offset : 0);
    y = sign_extend(sprite_word(entry + 4), 12) + (bit(flags, 5) ? y_offset : 0);
    switch (flags & 3)
    {
        case 0:
        case 3: x -= (width - 1) / 2; break;
        case 1: x -= width - 1; break;
        default: break;
    }
    switch ((flags >> 2) & 3)
    {
        case 0:
        case 3: y -= (height - 1) / 2; break;
        case 1: y -= height - 1; break;
        default: break;
    }
    if (x > inside->right || x + width - 1 < inside->left || y > inside->bottom || y + height - 1 < inside->top)
        return taken;
    if (flip_x)
    {
        x += width - 1;
        x_delta = -1;
    }
    if (flip_y)
    {
        y += height - 1;
        y_delta = -1;
    }
    x_end = x + x_delta * width;
    y_end = y + y_delta * height;
    if (x_delta > 0 && x_end > inside->right)
    {
        x_end = inside->right + 1;
        if (x >= x_end)
            return taken;
    }
    if (x_delta < 0 && x_end < inside->left)
    {
        x_end = inside->left - 1;
        if (x <= x_end)
            return taken;
    }

    bank = ((width_word & 0x2000) >> 13 | (width_word & 0x8000) >> 14)
        % (video.graphics.sprite_banks ? video.graphics.sprite_banks : 1);
    sprite.inside = inside;
    sprite.outside = outside;
    sprite.indirect = bit(flags, 13);
    sprite.shadow = bit(flags, 11) && bit(latched[5], 0);
    sprite.color = 0x8000 | (sprite_word(entry + 7) & (sprite.bits8 ? 0x7f00 : 0x7ff0));
    end_pen = bit(flags, 8) ? 0 : (sprite.bits8 ? 0xff : 0x0f);
    sprite.transparent_bits = transparent_bits[latched[4] & 3][latched[5] & 3];
    if (sprite.bits8)
        sprite.transparent_bits &= 0xfff0;
    if (sprite.indirect)
    {
        const uint32_t table = table_inline ? entry + 8 : 8 * (uint32_t)(sprite_word(entry + 7) & 0x1fff);

        for (int index = 0; index < 16; index++)
            sprite.table[index] = (uint16_t)((sprite_word(table + (uint32_t)index) & (sprite.bits8 ? 0xfff0 : 0xffff)) |
                (bit(latched[5], 0) ? 0x8000 : 0));
    }
    if (!sprite.bits8)
        for (int pen = 0; pen < 16; pen++)
        {
            sprite.pens[0][pen] = pen_pixel(&sprite, pen, 0);
            sprite.pens[1][pen] = pen_pixel(&sprite, pen, end_pen);
        }
    x_zoom = (((sprite.bits8 ? 4 : 8) * source_width) << 16) / width;
    y_zoom = (source_height << 16) / height;

    video.sprites_dirty[screen][video.shown_sprites ^ 1] = true;
    for (int row = y; row != y_end; row += y_delta)
    {
        if (row >= inside->top && row <= inside->bottom)
        {
            sprite.row = video.sprites[screen][video.shown_sprites ^ 1][row];
            sprite.outside_row = row >= outside->top && row <= outside->bottom;
            draw_sprite_row(&sprite, from_ram, bank, address, x, x_end, x_delta, x_zoom, end_pen);
        }
        else if (y_delta > 0 ? row > inside->bottom : row < inside->top)
            break;
        y_accumulator += y_zoom;
        address += (uint32_t)(source_width * (y_accumulator >> 16));
        y_accumulator &= 0xffff;
    }
    return taken;
}

static void draw_sprite_list(void)
{
    const area screen = { 0, bit(s32_board.sprite_control_latched[6], 0) ? 415 : 319, 0, HEIGHT - 1 };
    area inside = screen;
    area outside = { 0, -1, 0, -1 };
    int x_offset = 0, y_offset = 0, number = 0;

    for (int entries = 0; entries < 0x20000 / 16; entries++)
    {
        const uint32_t entry = 8 * (uint32_t)(number & 0x1fff);
        const uint16_t command = sprite_word(entry);

        switch (command >> 14)
        {
            case 0:
                number += 1 + draw_sprite(entry, x_offset, y_offset, &inside, &outside);
                break;
            case 1:
                if (bit(command, 12))
                {
                    inside.left = sign_extend(sprite_word(entry + 2), 12);
                    inside.right = sign_extend(sprite_word(entry + 3), 12);
                    inside.top = sign_extend(command, 12);
                    inside.bottom = sign_extend(sprite_word(entry + 1), 12);
                    clip_area(&inside, &screen);
                }
                if (bit(command, 13))
                {
                    outside.left = sign_extend(sprite_word(entry + 6), 12);
                    outside.right = sign_extend(sprite_word(entry + 7), 12);
                    outside.top = sign_extend(sprite_word(entry + 4), 12);
                    outside.bottom = sign_extend(sprite_word(entry + 5), 12);
                }
                number++;
                break;
            case 2:
                if (bit(command, 13))
                {
                    y_offset = sign_extend(sprite_word(entry + 1), 12);
                    x_offset = sign_extend(sprite_word(entry + 2), 12);
                }
                number = command & 0x1fff;
                break;
            default:
                return;
        }
    }
}

void s32_video_sprites(bool erase, bool draw)
{
    if (erase)
        for (int screen = 0; screen < S32_SCREENS; screen++)
            if (video.sprites_dirty[screen][video.shown_sprites])
            {
                memset(video.sprites[screen][video.shown_sprites], 0xff, sizeof(video.sprites[screen][0]));
                video.sprites_dirty[screen][video.shown_sprites] = false;
            }
    if (draw)
    {
        video.shown_sprites ^= 1;
        video.sprites_drawn[video.shown_sprites ^ 1] = !skip_sprites;
        if (!skip_sprites)
            draw_sprite_list();
    }
}

void video_fast_skip_sprites(bool skip)
{
    skip_sprites = skip;
}

bool video_fast_ready(void)
{
    return video.sprites_drawn[video.shown_sprites];
}

/* ---- the mixer ---- */

static uint8_t color_offsets(int screen, bool layer_bit, bool layer_flag)
{
    switch ((bit(mixer_register(screen, 0x3e), 15) ? 2 : 0) | (layer_bit ? 1 : 0))
    {
        case 1: return 2;
        case 2: return layer_flag ? 0 : 2;
        default: return layer_flag ? 0 : 1;
    }
}

static uint16_t sprite_blend(int encoding)
{
    const int value = encoding & 0x0f;

    switch ((encoding >> 4) & 3)
    {
        case 0: return (uint16_t)(1 << value);
        case 1: return (uint16_t)((1 << value) | ((1 << value) - 1));
        case 2: return (uint16_t)(~((1 << value) - 1) & 0xffff);
        default: return 0xffff;
    }
}

typedef struct sprite_grouping
{
    uint8_t shift, mask, base;
} sprite_grouping;

static const sprite_grouping groupings[16] = {
    { 14, 0x00, 0x01 }, { 14, 0x01, 0x02 }, { 13, 0x03, 0x04 }, { 12, 0x07, 0x08 },
    { 14, 0x01, 0x00 }, { 13, 0x03, 0x00 }, { 12, 0x07, 0x00 }, { 11, 0x0f, 0x00 },
    { 14, 0x01, 0x00 }, { 13, 0x03, 0x00 }, { 12, 0x07, 0x00 }, { 11, 0x0f, 0x00 },
    { 13, 0x01, 0x00 }, { 12, 0x03, 0x00 }, { 11, 0x07, 0x00 }, { 10, 0x0f, 0x00 }
};

/* A layer in a row's list: only those with something in the row are there, the backdrop last */
typedef struct row_layer
{
    const uint16_t *pixels;
    const mix_layer *layer;
    const colour_tables *tables;
    const uint32_t *direct;     /* its pixels' colours in the screen's format; NULL: to be worked out */
} row_layer;

typedef struct mixing
{
    const uint16_t *palette;
    int offsets[3][3];
    colour_tables tables[3];
    int blend_factor;
    int shadow_mask, sprite_bits, shadow_pen;
    int backdrop;               /* the row's */
    const uint32_t *direct[LAYERS];     /* by layer; the sprites' depend on their group */
} mixing;

/* The palette through each set of offsets, in the screen's format: made in blocks of 0x400 colours, those the
   layers that are on can show, once a picture. It costs less than a look at three tables a pixel */
static uint32_t finished[3][0x4000];
static uint16_t finished_blocks[3];

static inline int clamp5(int value)
{
    return value > 31 ? 31 : (value > 0 ? value : 0);
}

static inline uint32_t palette_place(const mix_layer *layer, int pixel)
{
    return (layer->palette_base + ((uint32_t)(pixel >> layer->shift) & 0xfff0) + (pixel & 0x0f)) & 0x3fff;
}

/* video.c's top_layer on a row's list */
static inline const row_layer *top_layer(const row_layer *entry, const mixing *mix, int x, int sprite_pixel,
    int *pixel, int *shadow)
{
    for (;; entry++)
    {
        const int index = entry->layer->index;

        if (index == LAYER_BACKDROP)
        {
            *pixel = mix->backdrop;
            return entry;
        }
        if (index != LAYER_SPRITES)
        {
            *pixel = entry->pixels[x] & 0x1fff;
            if (*pixel != 0)
                return entry;
            continue;
        }
        *shadow = ~sprite_pixel & mix->shadow_mask;
        if ((sprite_pixel & 0x7fff) != 0x7fff)
        {
            *pixel = sprite_pixel & mix->sprite_bits;
            if ((*pixel & 0x7ffe) != mix->shadow_pen)
                return entry;
            *shadow = 1;
        }
    }
}

/* The colour (RGB555) of a pixel whose layer blends with the one below, as video.c works it out */
static __attribute__((noinline)) uint32_t blended(const row_layer *first, const mixing *mix, int x, int sprite_pixel,
    int group, uint32_t color, int shadow)
{
    const int *offsets = mix->offsets[first->layer->offsets];
    const int factor = mix->blend_factor;
    int red = (int)(color & 0x1f) + offsets[0];
    int green = (int)((color >> 5) & 0x1f) + offsets[1];
    int blue = (int)((color >> 10) & 0x1f) + offsets[2];
    int below;
    const row_layer *second = top_layer(first + 1, mix, x, sprite_pixel, &below, &shadow);

    if (bit(first->layer->blend, second->layer->index)
        && (second->layer->index != LAYER_SPRITES || bit(first->layer->sprite_blend, group)))
    {
        color = mix->palette[palette_place(second->layer, below)];
        offsets = mix->offsets[second->layer->offsets];
        red = shift_down(red * (7 - factor) + ((int)(color & 0x1f) + offsets[0]) * (factor + 1), 3);
        green = shift_down(green * (7 - factor) + ((int)((color >> 5) & 0x1f) + offsets[1]) * (factor + 1), 3);
        blue = shift_down(blue * (7 - factor) + ((int)((color >> 10) & 0x1f) + offsets[2]) * (factor + 1), 3);
    }
    if (shadow)
    {
        red = shift_down(red, 1);
        green = shift_down(green, 1);
        blue = shift_down(blue, 1);
    }
    return (uint32_t)(clamp5(red) | clamp5(green) << 5 | clamp5(blue) << 10);
}

static inline uint32_t plain_colour(const row_layer *entry, uint32_t color, int shadow)
{
    const colour_tables *tables = entry->tables;
    const int dark = shadow != 0;

    return tables->red[dark][color & 0x1f] | tables->green[dark][(color >> 5) & 0x1f]
        | tables->blue[dark][(color >> 10) & 0x1f];
}

/* A layer's colours by its pixels, 'most' the highest; NULL where they are not its palette's as they lie */
static const uint32_t *direct_colours(const mixing *mix, const mix_layer *layer, uint32_t most)
{
    const int set = layer->offsets;

    if (layer->blend || layer->shift || layer->palette_base + most >= 0x4000)
        return NULL;
    for (uint32_t block = layer->palette_base >> 10; block <= (layer->palette_base + most) >> 10; block++)
    {
        const uint16_t *from = &mix->palette[block << 10];
        uint32_t *to = &finished[set][block << 10];
        const colour_tables *tables = &mix->tables[set];

        if (bit(finished_blocks[set], (int)block))
            continue;
        finished_blocks[set] |= (uint16_t)(1u << block);
        for (int index = 0; index < 0x400; index++)
        {
            const uint32_t color = from[index];

            to[index] = output[tables->red[0][color & 0x1f] | tables->green[0][(color >> 5) & 0x1f]
                | tables->blue[0][(color >> 10) & 0x1f]];
        }
    }
    return &finished[set][layer->palette_base];
}

/* A row's list from a group's order: the layers with nothing in the row left out */
static void row_list(row_layer *list, const mix_layer *order, const uint16_t *const *rows, const mixing *mix,
    bool with_sprites, const uint32_t *sprite_colours)
{
    for (;; order++)
    {
        if (order->index == LAYER_SPRITES ? !with_sprites : order->index != LAYER_BACKDROP && !rows[order->index])
            continue;
        list->pixels = order->index < LAYER_SPRITES ? rows[order->index] : NULL;
        list->layer = order;
        list->tables = &mix->tables[order->offsets];
        list->direct = order->index == LAYER_SPRITES ? sprite_colours : mix->direct[order->index];
        list++;
        if (order->index >= LAYER_BACKDROP)
            return;
    }
}

static inline __attribute__((always_inline)) void put(void *row, int x, uint32_t pixel, int bytes)
{
    if (bytes == 2)
        ((uint16_t *)row)[x] = (uint16_t)pixel;
    else if (bytes == 4)
        ((uint32_t *)row)[x] = pixel;
    else
        ((uint8_t *)row)[x] = (uint8_t)pixel;
}

/* A row in the screen's format (built for each size of pixel) */
static inline __attribute__((always_inline)) void mix_row(void *out, const mixing *mix, row_layer lists[17][9],
    const sprite_grouping *grouping, const uint16_t *sprite, int sprite_dx, int width, int bytes)
{
    /* no sprite here: the layers alone, from the top down */
    const row_layer *const plain = lists[16];

    for (int x = 0; x < width; x++, sprite += sprite_dx)
    {
        const int sprite_pixel = *sprite;
        const row_layer *first;
        uint32_t color;
        int group = 0, shadow = 0, pixel;

        if (sprite_pixel == 0xffff)
        {
            for (first = plain; first->pixels; first++)
                if ((pixel = first->pixels[x] & 0x1fff) != 0)
                    goto found;
            pixel = mix->backdrop;
        found:;
        }
        else
        {
            group = (sprite_pixel >> grouping->shift) & grouping->mask;
            first = top_layer(lists[group], mix, x, sprite_pixel, &pixel, &shadow);
        }
        if (first->direct && !shadow)
        {
            put(out, x, first->direct[pixel], bytes);
            continue;
        }
        color = mix->palette[palette_place(first->layer, pixel)];
        put(out, x, output[first->layer->blend == 0 ? plain_colour(first, color, shadow)
            : blended(first, mix, x, sprite_pixel, group, color, shadow)], bytes);
    }
}

static uint8_t *frame_row(int screen, int y)
{
    return (uint8_t *)video.frame[screen] + (size_t)y * WIDTH * (size_t)pixel_bytes;
}

static void make_tables(mixing *mix)
{
    for (int set = 0; set < 3; set++)
        for (int dark = 0; dark < 2; dark++)
            for (int value = 0; value < 32; value++)
            {
                const int *offsets = mix->offsets[set];
                colour_tables *to = &mix->tables[set];

                to->red[dark][value] = (uint16_t)clamp5(shift_down(value + offsets[0], dark));
                to->green[dark][value] = (uint16_t)(clamp5(shift_down(value + offsets[1], dark)) << 5);
                to->blue[dark][value] = (uint16_t)(clamp5(shift_down(value + offsets[2], dark)) << 10);
            }
}

static void mix_screen(int screen, int drawn)
{
    const uint16_t blend_control = mixer_register(screen, 0x4e);
    const bool blending = bit(blend_control, 11);
    const uint16_t sprite_control = mixer_register(screen, 0x4c);
    const sprite_grouping grouping = groupings[sprite_control & 0x0f];
    const uint8_t sprite_flips = s32_board.sprite_control_latched[2];
    const int width = video.visible.right + 1;
    static mixing mix;
    static row_layer lists[17][9];          /* a list for each sprite group, and one with no sprites */
    mix_layer sorted[8];
    mix_layer orders[16][9];
    const uint32_t *sprite_colours[16];
    int count = 0, sprite_y, sprite_dy;

    mix.palette = s32_board.palette[screen];
    mix.blend_factor = (blend_control >> 8) & 7;
    mix.shadow_mask = bit(sprite_control, 2) ? 0x8000 : 0;
    mix.sprite_bits = ((1 << grouping.shift) - 1) & 0x3fff;
    mix.shadow_pen = 0x7ffe & mix.sprite_bits;
    for (int channel = 0; channel < 3; channel++)
    {
        mix.offsets[0][channel] = sign_extend(mixer_register(screen, 0x40 + 2 * (uint32_t)channel), 6);
        mix.offsets[1][channel] = sign_extend(mixer_register(screen, 0x46 + 2 * (uint32_t)channel), 6);
        mix.offsets[2][channel] = 0;
    }
    make_tables(&mix);
    memset(finished_blocks, 0, sizeof(finished_blocks));
    memset(mix.direct, 0, sizeof(mix.direct));

    for (int index = LAYER_TEXT; index <= LAYER_BITMAP; index++)
    {
        const uint16_t control = mixer_register(screen, 0x20 + 2 * (uint32_t)index);
        const uint16_t blend = mixer_register(screen, 0x30 + 2 * (uint32_t)index);

        if (!bit((uint32_t)drawn, index) || (control & 0x0f) == 0)
            continue;
        sorted[count].index = (uint8_t)index;
        sorted[count].priority = (uint8_t)((control & 0x0f) << 3 | (6 - index));
        sorted[count].palette_base = (uint16_t)((control & 0x00f0) << 6);
        sorted[count].shift = (control >> 8) & 3;
        sorted[count].blend = blending ? (uint8_t)((blend >> 6) & 0xff) : 0;
        sorted[count].sprite_blend = sprite_blend(blend & 0x3f);
        sorted[count].offsets = color_offsets(screen, bit(mixer_register(screen, 0x3e), index), bit(blend, 14));
        count++;
    }
    sorted[count].index = LAYER_BACKDROP;
    sorted[count].priority = 1 << 3;
    sorted[count].palette_base = (uint16_t)((mixer_register(screen, 0x2c) & 0x00f0) << 6);
    sorted[count].shift = (mixer_register(screen, 0x2c) >> 8) & 3;
    sorted[count].blend = 0;
    sorted[count].sprite_blend = 0;
    sorted[count].offsets = color_offsets(screen, bit(mixer_register(screen, 0x3e), 8), bit(mixer_register(screen, 0x3e), 14));
    count++;
    for (int index = 0; index < count; index++)
        for (int other = index + 1; other < count; other++)
            if (sorted[other].priority > sorted[index].priority)
            {
                const mix_layer swap = sorted[other];

                sorted[other] = sorted[index];
                sorted[index] = swap;
            }
    for (int index = 0; index < count; index++)
        mix.direct[sorted[index].index] = direct_colours(&mix, &sorted[index], 0x1fff);

    for (int group = 0; group <= grouping.mask; group++)
    {
        const uint16_t control = mixer_register(screen, 2 * (uint32_t)(grouping.base | group));
        const int priority = (control & 0x0f) << 3 | 7;
        int place = count, copied = 0;
        mix_layer *sprites;

        for (int index = 0; index < count; index++)
        {
            if (priority > sorted[index].priority && place == count)
                place = copied++;
            orders[group][copied++] = sorted[index];
        }
        sprites = &orders[group][place];
        sprites->index = LAYER_SPRITES;
        sprites->priority = (uint8_t)priority;
        sprites->palette_base = (uint16_t)((((sprite_control & 3) != 3) ? control : sprite_control) & 0x00f0) << 6;
        sprites->shift = (control >> 8) & 3;
        sprites->blend = 0;
        sprites->sprite_blend = 0;
        sprites->offsets = color_offsets(screen, bit(mixer_register(screen, 0x3e), 6), bit(sprite_control, 15));
        sprite_colours[group] = direct_colours(&mix, sprites, (uint32_t)mix.sprite_bits);
    }

    sprite_y = bit(sprite_flips, 1) ? video.visible.bottom : video.visible.top;
    sprite_dy = bit(sprite_flips, 1) ? -1 : 1;
    for (int y = video.visible.top; y <= video.visible.bottom; y++, sprite_y += sprite_dy)
    {
        const uint16_t *rows[LAYER_SPRITES];
        const uint16_t *sprites = video.sprites[screen][video.shown_sprites][sprite_y];
        const uint16_t *from = bit(sprite_flips, 0) ? &sprites[width - 1] : sprites;
        const int step = bit(sprite_flips, 0) ? -1 : 1;
        void *const out = frame_row(screen, y);

        for (int index = LAYER_TEXT; index <= LAYER_BITMAP; index++)
            rows[index] = !bit((uint32_t)drawn, index) || video.layers[index].empty[y] ? NULL
                : video.layers[index].pixels[y];
        mix.backdrop = video.backdrop[y] & 0x1fff;
        for (int group = 0; group <= grouping.mask; group++)
            row_list(lists[group], orders[group], rows, &mix, true, sprite_colours[group]);
        row_list(lists[16], sorted, rows, &mix, false, NULL);
        if (pixel_bytes == 2)
            mix_row(out, &mix, lists, &grouping, from, step, width, 2);
        else if (pixel_bytes == 4)
            mix_row(out, &mix, lists, &grouping, from, step, width, 4);
        else
            mix_row(out, &mix, lists, &grouping, from, step, width, 1);
    }
}

/* ---- the frame ---- */

void s32_video_draw_frame(void)
{
    const int width = bit(video_reg(0x00), 15) ? 416 : 320;
    int drawn = -1;

    video.visible.left = 0;
    video.visible.right = width - 1;
    video.visible.top = 0;
    video.visible.bottom = HEIGHT - 1;

    for (int screen = 0; screen < S32_SCREENS; screen++)
    {
        if (!bit(screens, screen))
            continue;
        if (!s32_display_enabled(screen))
        {
            for (int y = 0; y < HEIGHT; y++)
                for (int x = 0; x < width; x++)
                    put(frame_row(screen, y), x, output[0], pixel_bytes);      /* (black) */
            continue;
        }
        if (drawn < 0)
            drawn = draw_layers();
        mix_screen(screen, drawn);
    }
}

void s32_video_init_graphics(const s32_graphics *graphics)
{
    memset(&video, 0, sizeof(video));
    video.graphics = *graphics;
    video.visible.right = 319;
    video.visible.bottom = HEIGHT - 1;
    /* (the buffers start as the board's: zeros, until they are first erased) */
    memset(video.sprites_dirty, true, sizeof(video.sprites_dirty));
    s32_board.sprites_due = s32_video_sprites;
    s32_board.frame_shown = s32_video_draw_frame;
}

void video_fast_format(int bytes, const uint32_t *pixels)
{
    pixel_bytes = bytes;
    output = pixels;
}

void video_fast_screens(unsigned mask)
{
    screens = mask;
    memset(video.sprites_dirty, true, sizeof(video.sprites_dirty));
}

const void *video_fast_frame(int screen, int *width)
{
    if (width)
        *width = video.visible.right + 1;
    return video.frame[screen & 1];
}
