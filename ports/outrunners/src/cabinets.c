/* cabinets.c - up to four machines as the arcade's linked cabinets (cabinets.h) */
#include "cabinets.h"

#include "os.h"

#include <string.h>

/* The link board's memory, by the game's src/race/link.c */
#define BOARD_COUNT      0          /* the board's answer: how many cabinets, and which this is (from 1) */
#define BOARD_NUMBER     1
#define BOARD_ROLE       2          /* the program's: 1 master, 0 slave ('0' of its greeting "V70" before) */
#define BOARD_PASSED     4          /* the records have been round once */
#define BOARD_ANSWER     8          /* "Z80", to the greeting */
#define BOARD_IN         0x10       /* everybody's records */
#define BOARD_OUT        0x710      /* this cabinet's two */
#define RECORD           0x70

#define RECORDS          (2 * RECORD)
#define MASK             (RECORDS / 8)
#define GUESTS           (CABINETS - 1)
#define RING             64
#define PINGS            6
#define DELAY_LEAST      4          /* (a guest's records go through the host, which looks once a frame) */
#define DELAY_MOST       24
#define HEADER           4          /* every message: a letter, two bytes, and how many follow */
#define SESSIONS         32

struct machine
{
    uint8_t records[RING][RECORDS], last[RECORDS];
    uint32_t heard;                 /* its records are here up to this frame */
    bool paused;
};

static bool playing, host, changed, over;
static int number, count, delay, session;       /* number from 0 */
static uint32_t frame;
static struct machine machines[CABINETS];
static uint8_t sent[RECORDS];

/* by connection: to the guests, or a guest's one to the host */
static struct
{
    bool open;
    int machine;
    int in_size, out_size;
    uint8_t in[2048], out[2048];
    int echoes;
} links[GUESTS];
static int told, said_count;

/* ---- messages ---- */

static void drop(int slot)
{
    if (!links[slot].open)
        return;
    links[slot].open = false;
    os_net_drop(slot);
    if (host)
        changed = true;
    else
        over = true;
}

static void flush(int slot)
{
    if (links[slot].open && links[slot].out_size && !os_net_send(slot, links[slot].out, links[slot].out_size))
        drop(slot);
    links[slot].out_size = 0;
}

static void flush_all(void)
{
    for (int slot = 0; slot < GUESTS; slot++)
        flush(slot);
}

static void put(int slot, const uint8_t *message)
{
    const int size = HEADER + message[3];

    if (!links[slot].open)
        return;
    if (links[slot].out_size + size > (int)sizeof(links[slot].out))
        flush(slot);
    memcpy(&links[slot].out[links[slot].out_size], message, (size_t)size);
    links[slot].out_size += size;
}

static void put_all(const uint8_t *message, int but)
{
    for (int slot = 0; slot < GUESTS; slot++)
        if (slot != but)
            put(slot, message);
}

static void put_short(int slot, char letter, int first, int second)
{
    const uint8_t message[HEADER] = { (uint8_t)letter, (uint8_t)first, (uint8_t)second, 0 };

    put(slot, message);
}

static void new_session(void)
{
    memset(machines, 0, sizeof(machines));
    memset(sent, 0, sizeof(sent));
    for (int machine = 0; machine < CABINETS; machine++)
        machines[machine].heard = (uint32_t)delay;
    frame = 0;
    playing = true;
}

/* The host's: numbers for those there, and off */
static void start_all(void)
{
    session = (session + 1) % SESSIONS;
    number = 0;
    count = 1;
    for (int slot = 0; slot < GUESTS; slot++)
        if (links[slot].open)
            links[slot].machine = count++;
    for (int slot = 0; slot < GUESTS; slot++)
    {
        const uint8_t message[HEADER + 1] = { 'G', (uint8_t)session, (uint8_t)(links[slot].machine | count << 4), 1,
            (uint8_t)delay };

        put(slot, message);
    }
    changed = false;
    new_session();
    flush_all();
}

/* false: not what it can be */
static bool take_records(const uint8_t *message)
{
    const int from = message[1] & 7;
    const uint8_t *mask = &message[HEADER], *bytes = mask + MASK, *end = mask + message[3];
    struct machine *machine = &machines[from];

    if (!playing || message[1] >> 3 != session)
        return true;                /* (from before a new start) */
    if (from >= count || from == number || message[3] < MASK || message[2] != (uint8_t)machine->heard
        || machine->heard - frame >= RING)
        return false;
    for (int at = 0; at < RECORDS; at++)
        if (mask[at / 8] & 0x80 >> (at & 7))
        {
            if (bytes == end)
                return false;
            machine->last[at] = *bytes++;
        }
    memcpy(machine->records[machine->heard++ % RING], machine->last, RECORDS);
    return bytes == end;
}

static bool take(int slot, const uint8_t *message)
{
    switch (message[0])
    {
        case 'R':
            if (host && playing && message[1] >> 3 == session)
            {
                if ((message[1] & 7) != links[slot].machine)
                    return false;
                put_all(message, slot);
            }
            return take_records(message);
        case 'P':
            if (message[1] >= CABINETS)
                return false;
            if (host)
                put_all(message, slot);
            machines[message[1]].paused = message[2] != 0;
            return true;
        case 'E':
            put_short(slot, 'e', 0, 0);
            flush(slot);
            return true;
        case 'e':
            links[slot].echoes++;
            return true;
        case 'L':
            told = message[1];
            return true;
        case 'G':
            if (host || message[3] != 1 || message[HEADER] < DELAY_LEAST || message[HEADER] > DELAY_MOST
                || (message[2] & 15) >= message[2] >> 4 || message[2] >> 4 > CABINETS || message[1] >= SESSIONS)
                return false;
            session = message[1];
            number = message[2] & 15;
            count = message[2] >> 4;
            delay = message[HEADER];
            new_session();
            changed = true;
            return true;
        default:                    /* 'Q', or no sense */
            return false;
    }
}

static void listen_in(void)
{
    for (int slot = 0; slot < GUESTS; slot++)
        while (links[slot].open)
        {
            const int got = os_net_receive(slot, &links[slot].in[links[slot].in_size],
                (int)sizeof(links[slot].in) - links[slot].in_size);
            int at = 0;

            if (got == 0)
                break;
            if (got < 0)
            {
                drop(slot);
                break;
            }
            links[slot].in_size += got;
            while (links[slot].in_size - at >= HEADER && links[slot].in_size - at >= HEADER + links[slot].in[at + 3])
            {
                if (!take(slot, &links[slot].in[at]))
                {
                    drop(slot);
                    break;
                }
                at += HEADER + links[slot].in[at + 3];
            }
            links[slot].in_size -= at;
            memmove(links[slot].in, &links[slot].in[at], (size_t)links[slot].in_size);
        }
}

/* ---- before the start ---- */

static void open_link(int slot)
{
    memset(&links[slot], 0, sizeof(links[slot]));
    links[slot].open = true;
}

static void begin(bool as_host)
{
    memset(links, 0, sizeof(links));
    host = as_host;
    playing = changed = over = false;
    told = said_count = 0;
}

void cabinets_open(void)
{
    begin(true);
}

int cabinets_free_slot(void)
{
    for (int slot = 0; slot < GUESTS; slot++)
        if (!links[slot].open)
            return slot;
    return -1;
}

void cabinets_add(int slot)
{
    open_link(slot);
    said_count = 0;                 /* (the new one wants to hear it, whatever the number was) */
}

int cabinets_lobby(void)
{
    int there = 1;

    listen_in();
    for (int slot = 0; slot < GUESTS; slot++)
        there += links[slot].open;
    if (there != said_count)
        for (int slot = 0; slot < GUESTS; slot++)
            put_short(slot, 'L', there, 0);
    said_count = there;
    flush_all();
    return there;
}

bool cabinets_start(net_patience patience)
{
    uint32_t longest = 0;

    changed = false;
    for (int slot = 0; slot < GUESTS; slot++)
    {
        links[slot].echoes = 0;
        for (int ping = 0; ping < PINGS && links[slot].open; ping++)
        {
            const uint32_t start = os_ms();

            put_short(slot, 'E', 0, 0);
            flush(slot);
            while (links[slot].open && links[slot].echoes <= ping)
            {
                listen_in();
                if (links[slot].echoes > ping)
                    break;
                if (!patience(os_ms() - start, false))
                    return false;
                os_net_wait(5);
            }
            if (ping && os_ms() - start > longest)
                longest = os_ms() - start;
        }
    }
    if (changed)
        return false;
    /* from guest to guest is half of one's way there and back and half of the other's */
    delay = DELAY_LEAST + (int)(longest * 60 / 1000);
    if (delay > DELAY_MOST)
        delay = DELAY_MOST;
    start_all();
    return true;
}

void cabinets_join(void)
{
    begin(false);
    open_link(0);
}

enum cabinets_result cabinets_wait_start(int *there)
{
    listen_in();
    flush_all();
    *there = told;
    if (over)
        return CABINETS_OVER;
    if (!changed)
        return CABINETS_OK;
    changed = false;
    return CABINETS_CHANGED;
}

/* ---- the game ---- */

bool cabinets_playing(void)
{
    return playing;
}

int cabinets_number(void)
{
    return number + 1;
}

int cabinets_count(void)
{
    return count;
}

int cabinets_delay(void)
{
    return delay;
}

static void send_records(const uint8_t *records)
{
    uint8_t message[HEADER + MASK + RECORDS] = { 'R', (uint8_t)(session << 3 | number),
        (uint8_t)(frame + (uint32_t)delay) };
    int size = HEADER + MASK;

    for (int at = 0; at < RECORDS; at++)
        if (records[at] != sent[at])
        {
            message[HEADER + at / 8] |= 0x80 >> (at & 7);
            message[size++] = sent[at] = records[at];
        }
    message[3] = (uint8_t)(size - HEADER);
    put_all(message, -1);
    flush_all();
}

enum cabinets_result cabinets_frame(uint8_t *memory, bool board_on, net_patience patience)
{
    static const uint8_t nothing[RECORDS];
    /* (the greeting is over: the memory is the board's, not under the program's test) */
    const bool joined = board_on && memcmp(&memory[BOARD_ANSWER], "Z80", 3) == 0 && memory[BOARD_ROLE] != '0';
    uint32_t start = 0;
    bool waiting = false;

    send_records(joined ? &memory[BOARD_OUT] : nothing);
    for (;;)
    {
        bool all = true, paused = false;

        listen_in();
        flush_all();                /* (what a host passes on) */
        if (over)
            return CABINETS_OVER;
        if (changed && host)
        {
            bool anybody = false;

            for (int slot = 0; slot < GUESTS; slot++)
                anybody |= links[slot].open;
            if (!anybody)
                return CABINETS_OVER;
            start_all();
            return CABINETS_CHANGED;
        }
        if (changed)
        {
            changed = false;
            return CABINETS_CHANGED;
        }
        for (int machine = 0; machine < count; machine++)
            if (machine != number)
            {
                all &= machines[machine].heard > frame;
                paused |= machines[machine].paused;
            }
        if (all)
            break;
        if (!waiting)
            start = os_ms();
        waiting = true;
        if (!patience(os_ms() - start, paused))
            return CABINETS_CANCELLED;
        os_net_wait(10);
    }
    if (joined)
    {
        for (int machine = 0; machine < count; machine++)
            memcpy(&memory[BOARD_IN + machine * RECORDS],
                machine == number ? &memory[BOARD_OUT] : machines[machine].records[frame % RING], RECORDS);
        memory[BOARD_COUNT] = (uint8_t)count;
        memory[BOARD_NUMBER] = (uint8_t)(number + 1);
        memory[BOARD_PASSED] = 1;
    }
    frame++;
    return CABINETS_OK;
}

void cabinets_pause(bool paused)
{
    const uint8_t message[HEADER] = { 'P', (uint8_t)number, paused, 0 };

    if (!playing)
        return;
    put_all(message, -1);
    flush_all();
}

void cabinets_end(void)
{
    for (int slot = 0; slot < GUESTS; slot++)
        if (links[slot].open)
            put_short(slot, 'Q', 0, 0);
    flush_all();
    memset(links, 0, sizeof(links));
    playing = false;
    os_net_close();
}
