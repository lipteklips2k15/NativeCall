/*
    os_pc.c - os.h on a PC, to test the port without an Amiga: no window and no sound, keys from a script,
    pictures into files, and a clock that does not wait (only the network's waits are real).

        OutRunnersPC [the port's arguments: ASSETS dir, BOTH, RIGHT, HOST, CABINETS, JOIN address, PORT n, SECONDS n, NOSOUND]
        ORUN_SCRIPT   a file of 'POLL down|up|tap CODE' (hex), 'POLL type TEXT', 'POLL shot FILE.ppm', 'POLL poke', 'POLL autopilot', 'POLL easy', 'POLL sleep MS',
                      'POLL end';
                      POLL counts os_poll_events: one a game frame, one each look at the keys in a menu
        ORUN_SUMS     a file for every frame's sum of the game's memory
*/
#include "os.h"
#include "dips.h"
#include "s32/machine.h"
#include "s32/program.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* ---- program ---- */

static struct os_arguments from_line;

__attribute__((constructor)) static void keep_line(int count, char **words)
{
    for (int at = 1; at < count; at++)
    {
        const char *word = words[at], *next = at + 1 < count ? words[at + 1] : "";

        if (!strcasecmp(word, "ASSETS")) { snprintf(from_line.assets, sizeof(from_line.assets), "%s", next); at++; }
        else if (!strcasecmp(word, "JOIN")) { snprintf(from_line.join, sizeof(from_line.join), "%s", next); at++; }
        else if (!strcasecmp(word, "PORT")) { from_line.port = (uint32_t)atoi(next); at++; }
        else if (!strcasecmp(word, "SECONDS")) { from_line.seconds = (uint32_t)atoi(next); at++; }
        else if (!strcasecmp(word, "BOTH")) from_line.both = 1;
        else if (!strcasecmp(word, "RIGHT")) from_line.right = 1;
        else if (!strcasecmp(word, "HOST")) from_line.host = 1;
        else if (!strcasecmp(word, "CABINETS")) from_line.cabinets = 1;
        else if (!strcasecmp(word, "NOSOUND")) from_line.no_sound = 1;
        else { fprintf(stderr, "What is %s?\n", word); exit(20); }
    }
    from_line.automatic = 1;
}

int os_arguments(struct os_arguments *arguments) { *arguments = from_line; return 1; }
int os_run_with_stack(int (*body)(void), uint32_t size) { (void)size; return body(); }
void os_free_game_tasks(void) { }
void os_message(const char *text) { printf("MESSAGE %s\n", text); }

/* ---- time ---- */

static uint64_t clock_us = 1000;

uint64_t os_us(void) { return clock_us; }
uint32_t os_ms(void) { return (uint32_t)(clock_us / 1000); }
void os_wait_until(uint64_t us) { if (us > clock_us) clock_us = us; }

static uint64_t real_us(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

/* ---- display ---- */

static struct os_display display;
static uint32_t colours[32768];
static uint8_t picture[256][1024][3];
static int picture_width, picture_height;

int os_display_choose(int views, uint32_t *mode) { (void)views; (void)mode; return 1; }

const struct os_display *os_display_open(int views, uint32_t mode, uint32_t size, int argb, int integer)
{
    (void)mode; (void)size; (void)argb; (void)integer;
    for (uint32_t colour = 0; colour < 32768; colour++)
        colours[colour] = (colour & 31) * 255 / 31 << 16 | (colour >> 5 & 31) * 255 / 31 << 8 | (colour >> 10) * 255 / 31;
    display.pixel_bytes = 4;
    display.pixels = colours;
    display.width = 320 * views;
    display.height = 240;
    strcpy(display.text, "none");
    return &display;
}

void os_display_close(void) { }
void os_display_clear(void) { }
void os_display_text(const char *text) { if (text) printf("TEXT %s\n", text); }

/* (both views go side by side into one file) */
void os_display_show(int view, int views, const void *pixels, int pitch, int width, int height)
{
    static int total;

    if (view == 0)
        total = 0;
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width && total + x < 1024; x++)
        {
            const uint32_t pixel = ((const uint32_t *)((const uint8_t *)pixels + y * pitch))[x];

            picture[y][total + x][0] = (uint8_t)(pixel >> 16);
            picture[y][total + x][1] = (uint8_t)(pixel >> 8);
            picture[y][total + x][2] = (uint8_t)pixel;
        }
    total += width;
    picture_width = total;
    picture_height = height;
}

static void write_picture(const char *name)
{
    FILE *file = fopen(name, "wb");

    if (!file)
        return;
    fprintf(file, "P6 %d %d 255\n", picture_width, picture_height);
    for (int y = 0; y < picture_height; y++)
        fwrite(picture[y], 3, (size_t)picture_width, file);
    fclose(file);
}

const uint8_t *os_letter(char letter)
{
    static const uint8_t font[96][8] = {
#include "font_pc.h"
    };

    return font[letter >= 32 && letter < 127 ? letter - 32 : 0];
}

/* ---- the script ---- */

uint8_t os_keys[128];
static uint8_t pressed[128];
static char typed[64];
static int release;
static FILE *script, *sums;
static unsigned long next_poll;
static char next_words[200];
static unsigned long polls;

static bool autopilot;
int autopilot_steer(void);
int autopilot_finished(void);
int autopilot_offset(void);

static void next_line(void)
{
    next_words[0] = '\0';
    next_poll = ~0ul;
    if (script && fscanf(script, "%lu %199[^\n]", &next_poll, next_words) != 2)
        next_poll = ~0ul;
}

int os_poll_events(void)
{
    static bool begun;
    static uint64_t last = ~0ull;

    if (!begun)
    {
        begun = true;
        if (getenv("ORUN_SCRIPT") && !(script = fopen(getenv("ORUN_SCRIPT"), "r")))
            abort();
        if (getenv("ORUN_SUMS"))
            sums = fopen(getenv("ORUN_SUMS"), "w");
        next_line();
    }
    if (sums && program_frames() != last)
        fprintf(sums, "%llu %08x\n", (unsigned long long)(last = program_frames()), dips_game_sum());
    if (release)
        os_keys[release] = 0;
    release = 0;
    if (autopilot)
    {
        static int finished;
        const int way = autopilot_steer();

        os_keys[0x4f] = way < 0;
        os_keys[0x4e] = way > 0;
        if (getenv("ORUN_AUTOPILOT") && polls % 30 == 0)
            printf("poll %lu off %d way %d\n", polls, autopilot_offset(), way);
        if (autopilot_finished() && !finished)
            printf("GOAL at poll %lu, frame %llu\n", polls, (unsigned long long)program_frames());
        finished = autopilot_finished();
    }
    for (polls++; next_poll <= polls; next_line())
    {
        char word[16], rest[180] = "";
        int code;

        sscanf(next_words, "%15s %179[^\n]", word, rest);
        code = (int)strtol(rest, NULL, 16) & 127;
        if (!strcmp(word, "down") || !strcmp(word, "tap"))
            os_keys[code] = pressed[code] = 1;
        if (!strcmp(word, "up"))
            os_keys[code] = 0;
        if (!strcmp(word, "tap"))
            release = code;
        if (!strcmp(word, "type"))
            strcat(typed, rest);
        if (!strcmp(word, "shot"))
            write_picture(rest);
        if (!strcmp(word, "sleep"))
            usleep((useconds_t)atoi(rest) * 1000);
        if (!strcmp(word, "autopilot"))
            autopilot = true;
        if (!strcmp(word, "easy"))
        {
            char value[32];

            for (int dip = 2; dip < 9; dip++)       /* the difficulty, and the six times */
                do
                {
                    dips_change(dip, 1);
                    dips_value(dip, value, sizeof(value));
                } while (strcmp(value, dip == 2 ? "1 of 8" : "+5 s"));
            dips_store();
        }
        if (!strcmp(word, "poke"))      /* the two games are no longer the same */
            s32_board.work_ram[0x100] ^= 1;
        if (!strcmp(word, "end"))
            return 0;
    }
    return 1;
}

int os_key_pressed(int code)
{
    const int was = pressed[code];

    pressed[code] = 0;
    return was;
}

char os_typed(void)
{
    const char first = typed[0];

    if (first)
        memmove(typed, typed + 1, strlen(typed));
    return first;
}

uint32_t os_pad(int port) { (void)port; return 0; }

/* ---- sound ---- */

int os_sound_open(uint32_t rate, uint32_t unit) { (void)rate; (void)unit; return 1; }
void os_sound_close(void) { }
void os_sound_queue(const int16_t *samples, uint32_t frames, uint32_t most) { (void)samples; (void)frames; (void)most; }
uint32_t os_sound_gaps(void) { return 0; }

/* ---- the network ---- */

static int listener = -1, connections[NET_SLOTS] = { -1, -1, -1 };

static struct sockaddr_in place(const char *name, int port)
{
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };

    address.sin_addr.s_addr = name ? inet_addr(name) : INADDR_ANY;
    return address;
}

static void set_up(int at)
{
    int one = 1;

    fcntl(at, F_SETFL, O_NONBLOCK);
    setsockopt(at, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

const char *os_net_listen(int port)
{
    struct sockaddr_in address = place(NULL, port);
    int one = 1;

    listener = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(listener, (struct sockaddr *)&address, sizeof(address)) < 0 || listen(listener, 1) < 0)
        return "The port is in use.";
    set_up(listener);
    return NULL;
}

int os_net_accept(int slot)
{
    struct pollfd wait = { listener, POLLIN, 0 };

    poll(&wait, 1, 500);        /* (so that waiting does not use up the script) */
    if ((connections[slot] = accept(listener, NULL, NULL)) < 0)
        return 0;
    set_up(connections[slot]);
    return 1;
}

void os_net_deaf(void)
{
    if (listener >= 0)
        close(listener);
    listener = -1;
}

const char *os_net_connect(const char *name, int port)
{
    struct sockaddr_in address = place(name, port);

    connections[0] = socket(AF_INET, SOCK_STREAM, 0);
    set_up(connections[0]);
    if (connect(connections[0], (struct sockaddr *)&address, sizeof(address)) < 0 && errno != EINPROGRESS)
        return "Nobody is hosting there.";
    return NULL;
}

int os_net_connected(void)
{
    struct pollfd wait = { connections[0], POLLOUT, 0 };
    int error = 0;
    socklen_t size = sizeof(error);

    if (poll(&wait, 1, 1) <= 0)
        return 0;
    getsockopt(connections[0], SOL_SOCKET, SO_ERROR, &error, &size);
    return error ? -1 : 1;
}

int os_net_send(int slot, const void *data, int size)
{
    return send(connections[slot], data, (size_t)size, MSG_NOSIGNAL) == size;
}

int os_net_receive(int slot, void *data, int size)
{
    const ssize_t got = recv(connections[slot], data, (size_t)size, 0);

    return got > 0 ? (int)got : (got < 0 && errno == EAGAIN ? 0 : -1);
}

void os_net_wait(uint32_t ms)
{
    struct pollfd wait[NET_SLOTS] = { { connections[0], POLLIN, 0 }, { connections[1], POLLIN, 0 },
        { connections[2], POLLIN, 0 } };
    const uint64_t start = real_us();

    poll(wait, NET_SLOTS, (int)ms);
    clock_us += real_us() - start;
}

void os_net_address(char *text) { strcpy(text, "127.0.0.1"); }

void os_net_drop(int slot)
{
    if (connections[slot] >= 0)
        close(connections[slot]);
    connections[slot] = -1;
}

void os_net_close(void)
{
    os_net_deaf();
    for (int slot = 0; slot < NET_SLOTS; slot++)
        os_net_drop(slot);
}

int os_open(void) { return 1; }
void os_close(void) { os_net_close(); }
