/* menu.c - the port's own pages over the stopped game, drawn into a copy of its last picture */
#include "menu.h"

#include "dips.h"
#include "os.h"
#include "video_fast.h"
#include "s32/video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LETTER      8
#define LINE        10
#define COLUMNS     38
#define LINES_MOST  19
#define RGB(r, g, b) ((r) | (g) << 5 | (b) << 10)     /* 0-31 each */
#define BLACK       RGB(0, 0, 2)
#define WHITE       RGB(31, 31, 31)
#define GREY        RGB(17, 17, 19)
#define YELLOW      RGB(31, 28, 4)
#define RED         RGB(28, 4, 4)

enum
{
    KEY_P = 0x19, KEY_SPACE = 0x40, KEY_BACKSPACE = 0x41, KEY_ENTER = 0x43, KEY_RETURN = 0x44, KEY_ESCAPE = 0x45,
    KEY_DELETE = 0x46, KEY_UP = 0x4c, KEY_DOWN = 0x4d, KEY_RIGHT = 0x4e, KEY_LEFT = 0x4f
};

static const struct os_display *display;
static int shown_views = 1, shown_screen;
static uint8_t *canvas;
static int canvas_width;
static uint32_t pad_before;

void menu_set_up(const struct os_display *on, int views, int screen)
{
    display = on;
    shown_views = views;
    shown_screen = screen;
}

/* ---- drawing ---- */

static void put(int x, int y, unsigned colour)
{
    const uint32_t pixel = display->pixels[colour];
    uint8_t *at = canvas + (y * S32_VIDEO_MAX_WIDTH + x) * display->pixel_bytes;

    if (display->pixel_bytes == 2)
        *(uint16_t *)(void *)at = (uint16_t)pixel;
    else if (display->pixel_bytes == 4)
        *(uint32_t *)(void *)at = pixel;
    else
        *at = (uint8_t)pixel;
}

static void fill(int left, int top, int width, int height, unsigned colour)
{
    for (int y = top; y < top + height; y++)
        for (int x = left; x < left + width; x++)
            put(x, y, colour);
}

static void letters(int x, int y, const char *text, unsigned colour)
{
    for (; *text; text++, x += LETTER)
    {
        const uint8_t *rows = os_letter(*text);

        for (int row = 0; row < LETTER; row++)
            for (int column = 0; column < LETTER; column++)
                if (rows[row] & 0x80 >> column)
                    put(x + column, y + row, colour);
    }
}

struct line { char left[COLUMNS + 2], right[COLUMNS + 2]; bool chosen, faint; };

/* a box with a title, in the middle of each picture shown */
static void show_box(const char *title, const struct line *lines, int count)
{
    const int width = COLUMNS * LETTER, height = (count + 2) * LINE + 8;

    if (!canvas && !(canvas = calloc(S32_VIDEO_MAX_WIDTH * S32_VIDEO_HEIGHT, 4)))
        return;
    for (int view = 0; view < shown_views; view++)
    {
        const void *picture = video_fast_frame(shown_views == 2 ? view : shown_screen, &canvas_width);
        int left, top;

        if (canvas_width < 320)
            canvas_width = 320;
        memcpy(canvas, picture, (size_t)(S32_VIDEO_MAX_WIDTH * S32_VIDEO_HEIGHT * display->pixel_bytes));
        left = (canvas_width - width) / 2;
        top = (S32_VIDEO_HEIGHT - height) / 2;
        fill(left - 4, top - 2, width + 8, height + 4, WHITE);
        fill(left - 3, top - 1, width + 6, height + 2, BLACK);
        fill(left - 3, top - 1, width + 6, LINE + 3, RED);
        letters((canvas_width - (int)strlen(title) * LETTER) / 2, top + 1, title, WHITE);
        for (int index = 0; index < count; index++)
        {
            const struct line *line = &lines[index];
            const unsigned colour = line->faint ? GREY : (line->chosen ? YELLOW : WHITE);
            const int y = top + LINE + 8 + index * LINE;

            if (line->chosen)
                letters(left + LETTER / 2, y, ">", colour);
            letters(left + 2 * LETTER, y, line->left, colour);
            letters(left + width - LETTER - (int)strlen(line->right) * LETTER, y, line->right, colour);
        }
        os_display_show(view, shown_views, canvas, S32_VIDEO_MAX_WIDTH * display->pixel_bytes, canvas_width,
            S32_VIDEO_HEIGHT);
    }
}

void menu_message(const char *text)
{
    static struct line lines[LINES_MOST];
    int count = 0;

    memset(lines, 0, sizeof(lines));
    while (count < LINES_MOST)
    {
        const size_t length = strcspn(text, "\n");

        snprintf(lines[count++].left, sizeof(lines[0].left), "%.*s",
            (int)(length < COLUMNS - 3 ? length : COLUMNS - 3), text);
        text += length;
        if (!*text++)
            break;
    }
    show_box("OUTRUNNERS", lines, count);
}

/* ---- the keys and the pad ---- */

enum press { NOTHING, UP, DOWN, LEFT, RIGHT, CHOOSE, BACK };

static void forget_presses(void)
{
    static const uint8_t keys[] = { KEY_P, KEY_SPACE, KEY_BACKSPACE, KEY_ENTER, KEY_RETURN, KEY_ESCAPE, KEY_DELETE,
        KEY_UP, KEY_DOWN, KEY_RIGHT, KEY_LEFT };

    for (unsigned index = 0; index < sizeof(keys); index++)
        os_key_pressed(keys[index]);
    while (os_typed())
        ;
    pad_before = os_pad(1);
}

/* what was pressed since the last call; only what cannot be typed while an address is being written */
static enum press next_press(bool typing)
{
    const uint32_t pad = os_pad(1), now = pad & ~pad_before;
    enum press press = NOTHING;

    pad_before = pad;
    if (!os_poll_events())
        return BACK;
    if (os_key_pressed(KEY_UP) || (now & PAD_UP))
        press = UP;
    else if (os_key_pressed(KEY_DOWN) || (now & PAD_DOWN))
        press = DOWN;
    else if (os_key_pressed(KEY_LEFT) || (now & PAD_LEFT))
        press = LEFT;
    else if (os_key_pressed(KEY_RIGHT) || (now & PAD_RIGHT))
        press = RIGHT;
    else if (os_key_pressed(KEY_RETURN) || os_key_pressed(KEY_ENTER) || (now & (PAD_RED | PAD_PLAY))
        || (!typing && os_key_pressed(KEY_SPACE)))
        press = CHOOSE;
    else if (os_key_pressed(KEY_ESCAPE) || (now & (PAD_BLUE | PAD_GREEN)) || (!typing && os_key_pressed(KEY_P)))
        press = BACK;
    return press;
}

static void rest(void)
{
    os_wait_until(os_us() + 20000);
}

int menu_answer(void)
{
    const enum press press = next_press(false);

    return press == CHOOSE ? 1 : (press == BACK ? -1 : 0);
}

bool menu_cancelled(void)
{
    return next_press(false) == BACK;
}

void menu_message_wait(const char *text, unsigned ms)
{
    const uint32_t start = os_ms();

    forget_presses();
    menu_message(text);
    while (os_ms() - start < ms && next_press(false) == NOTHING)
        rest();
    forget_presses();
}

/* ---- the pages ---- */

static void line_set(struct line *line, const char *left, const char *right, bool chosen, bool faint)
{
    snprintf(line->left, sizeof(line->left), "%s", left);
    snprintf(line->right, sizeof(line->right), "%s", right);
    line->chosen = chosen;
    line->faint = faint;
}

static int move(int cursor, int count, enum press press)
{
    return (cursor + (press == DOWN ? 1 : count - 1)) % count;
}

static void dips_page(void)
{
    static struct line lines[LINES_MOST];
    const int count = dips_count();
    bool changed = false;
    int cursor = 0;

    for (bool draw = true;;)
    {
        enum press press;

        if (draw)
        {
            for (int dip = 0; dip < count; dip++)
            {
                char value[32];

                dips_value(dip, value, sizeof(value));
                line_set(&lines[dip], dips_name(dip), value, dip == cursor, false);
            }
            line_set(&lines[count], "Back", "", cursor == count, false);
            line_set(&lines[count + 1], "", "", false, false);
            line_set(&lines[count + 2], "Left, right: change. Most are used", "", false, true);
            line_set(&lines[count + 3], "from the next race on.", "", false, true);
            show_box("DIP SWITCHES", lines, count + 4);
        }
        draw = true;
        press = next_press(false);
        if (press == UP || press == DOWN)
            cursor = move(cursor, count + 1, press);
        else if (press == BACK || (press == CHOOSE && cursor == count))
            break;
        else if (press != NOTHING && cursor < count)
        {
            dips_change(cursor, press == LEFT ? -1 : 1);
            changed = true;
        }
        else
        {
            draw = false;
            rest();
        }
    }
    if (changed)
        dips_store();
}

/* MENU_RESUME: back */
static enum menu_choice network_page(char *address)
{
    static struct line lines[LINES_MOST];
    enum { HOST, LINK, JOIN, RETURN_, COUNT };
    int cursor = 0;

    for (bool draw = true;;)
    {
        enum press press;
        char typed, shown[COLUMNS + 2];
        size_t length = strlen(address);

        if (draw)
        {
            snprintf(shown, sizeof(shown), "%.22s%s", length > 22 ? address + length - 22 : address,
                cursor == JOIN ? "_" : "");
            line_set(&lines[HOST], "Host for two players", "", cursor == HOST, false);
            line_set(&lines[LINK], "Host linked cabinets (2 to 4)", "", cursor == LINK, false);
            line_set(&lines[JOIN], "Join either at", shown, cursor == JOIN, false);
            line_set(&lines[RETURN_], "Back", "", cursor == RETURN_, false);
            line_set(&lines[4], "", "", false, false);
            line_set(&lines[5], "To join, type the host's address", "", false, true);
            line_set(&lines[6], "on the third line, then Return. The", "", false, true);
            line_set(&lines[7], "game starts anew on all machines,", "", false, true);
            line_set(&lines[8], "with the host's dip switches.", "", false, true);
            show_box("NETWORK GAME", lines, 9);
        }
        draw = true;
        press = next_press(cursor == JOIN);
        typed = os_typed();
        if (press == UP || press == DOWN)
            cursor = move(cursor, COUNT, press);
        else if (press == BACK || (press == CHOOSE && cursor == RETURN_))
            return MENU_RESUME;
        else if (press == CHOOSE && cursor == HOST)
            return MENU_HOST;
        else if (press == CHOOSE && cursor == LINK)
            return MENU_CABINETS;
        else if (press == CHOOSE && address[0])
            return MENU_JOIN;
        else if (cursor == JOIN && (os_key_pressed(KEY_BACKSPACE) || os_key_pressed(KEY_DELETE)))
            address[length ? length - 1 : 0] = '\0';
        else if (cursor == JOIN && typed > ' ' && typed < 127 && length < 63)
        {
            address[length] = typed;
            address[length + 1] = '\0';
        }
        else
        {
            draw = false;
            rest();
        }
    }
}

enum menu_choice menu_pause(bool *fps, char *address, bool network_game)
{
    static struct line lines[LINES_MOST];
    enum { RESUME, DIPS, NETWORK, FPS, TEST, RESTART, QUIT, COUNT };
    enum menu_choice choice;
    int cursor = 0;

    forget_presses();
    for (bool draw = true;;)
    {
        const bool no_dips = network_game || dips_busy();
        enum press press;

        if (draw)
        {
            line_set(&lines[RESUME], "Resume", "", cursor == RESUME, false);
            line_set(&lines[DIPS], "Dip switches", network_game ? "(host's)" : "", cursor == DIPS, no_dips);
            line_set(&lines[NETWORK], "Network game", network_game ? "(playing)" : "", cursor == NETWORK, network_game);
            line_set(&lines[FPS], "Show the speed", *fps ? "ON" : "OFF", cursor == FPS, false);
            line_set(&lines[TEST], "Arcade test menu", "", cursor == TEST, network_game);
            line_set(&lines[RESTART], network_game ? "Leave the network game" : "Restart the machine", "",
                cursor == RESTART, false);
            line_set(&lines[QUIT], "Quit", "", cursor == QUIT, false);
            show_box("PAUSE", lines, COUNT);
        }
        draw = true;
        press = next_press(false);
        choice = MENU_RESUME;
        if (press == UP || press == DOWN)
            cursor = move(cursor, COUNT, press);
        else if (press == BACK)
            break;
        else if ((press == CHOOSE || press == LEFT || press == RIGHT) && cursor == FPS)
            *fps = !*fps;
        else if (press == CHOOSE && cursor == DIPS && !no_dips)
            dips_page();
        else if (press == CHOOSE && cursor == NETWORK && !network_game)
        {
            if ((choice = network_page(address)) != MENU_RESUME)
                break;
        }
        else if (press == CHOOSE && cursor == TEST && !network_game)
        {
            choice = MENU_TEST;
            break;
        }
        else if (press == CHOOSE && (cursor == RESUME || cursor == RESTART || cursor == QUIT))
        {
            choice = cursor == RESUME ? MENU_RESUME : (cursor == RESTART ? MENU_RESTART : MENU_QUIT);
            break;
        }
        else
        {
            draw = false;
            rest();
        }
    }
    forget_presses();
    return choice;
}
