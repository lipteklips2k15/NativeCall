/* net.c - two machines playing one game (net.h) */
#include "net.h"

#include "os.h"

#include <string.h>

#define VERSION      2
#define RING         64
#define SUM_FRAMES   64             /* how often the two compare their games */
#define SUMS         8
#define PINGS        8
#define DELAY_LEAST  2
#define DELAY_MOST   15
#define MESSAGE      8              /* every message's size: a letter, the frame's low byte, six bytes */
#define HELLO        "ORUN"

static bool playing, host, other_paused;
static int delay;
static uint32_t frame, heard;       /* the frame being played; the other's controls are here up to 'heard' */
static struct seat_input mine_at[RING], theirs_at[RING];
static uint32_t my_sums[SUMS], their_sums[SUMS];
static uint32_t my_sum_count, their_sum_count, compared;
static uint8_t incoming[MESSAGE];
static int incoming_bytes;
static bool gone;

bool net_playing(void)
{
    return playing;
}

bool net_is_host(void)
{
    return host;
}

int net_delay(void)
{
    return delay;
}

static bool send_message(char letter, uint32_t number, const void *six)
{
    uint8_t message[MESSAGE] = { (uint8_t)letter, (uint8_t)number };

    if (six)
        memcpy(&message[2], six, 6);
    if (!os_net_send(0, message, MESSAGE))
        gone = true;
    return !gone;
}

/* exactly 'size' bytes, or false: gone, or given up */
static bool receive_all(int slot, void *to, int size, net_patience patience)
{
    const uint32_t start = os_ms();
    uint8_t *at = to;

    while (size)
    {
        const int got = os_net_receive(slot, at, size);

        if (got < 0)
            return false;
        at += got;
        size -= got;
        if (got == 0)
        {
            if (!patience(os_ms() - start, false))
                return false;
            os_net_wait(20);
        }
    }
    return true;
}

static const char lost[] = "The connection was lost.";

const char *net_greet(int slot, enum net_kind mine, enum net_kind *theirs, net_patience patience)
{
    uint8_t hello[MESSAGE] = HELLO, answer[MESSAGE];

    hello[4] = VERSION;
    hello[5] = (uint8_t)mine;
    if (!os_net_send(slot, hello, MESSAGE) || !receive_all(slot, answer, MESSAGE, patience))
        return lost;
    if (memcmp(answer, HELLO, 4) != 0 || answer[4] != VERSION || (answer[5] == NET_GUEST) == (mine == NET_GUEST))
        return "The other side is not this version\nof OutRunners.";
    *theirs = (enum net_kind)answer[5];
    return NULL;
}

const char *net_begin(bool as_host, struct net_start *start, net_patience patience)
{
    static const struct seat_input nothing = { 0xff, 0xff, 0xff, 0x80, 0, 0 };
    uint8_t ping = 0;

    if (as_host)
    {
        uint32_t longest = 0;
        uint8_t delay_byte;

        for (int count = 0; count < PINGS; count++)
        {
            const uint32_t sent = os_ms();
            uint32_t took;

            if (!os_net_send(0, &ping, 1) || !receive_all(0, &ping, 1, patience))
                return lost;
            took = os_ms() - sent;
            if (count && took > longest)        /* (the first one may include looking up the way) */
                longest = took;
        }
        /* half the way there and back, in frames, and some to spare */
        delay = DELAY_LEAST + (int)(longest * 60 / 2000);
        if (delay > DELAY_MOST)
            delay = DELAY_MOST;
        delay_byte = (uint8_t)delay;
        if (!os_net_send(0, &delay_byte, 1) || !os_net_send(0, start, sizeof(*start)))
            return lost;
    }
    else
    {
        uint8_t delay_byte;

        for (int count = 0; count < PINGS; count++)
            if (!receive_all(0, &ping, 1, patience) || !os_net_send(0, &ping, 1))
                return lost;
        if (!receive_all(0, &delay_byte, 1, patience) || !receive_all(0, start, sizeof(*start), patience))
            return lost;
        if (delay_byte < DELAY_LEAST || delay_byte > DELAY_MOST)
            return lost;
        delay = delay_byte;
    }
    host = as_host;
    frame = 0;
    heard = (uint32_t)delay;
    for (int at = 0; at < RING; at++)
        mine_at[at] = theirs_at[at] = nothing;
    my_sum_count = their_sum_count = compared = 0;
    incoming_bytes = 0;
    other_paused = gone = false;
    playing = true;
    return NULL;
}

/* takes in what has come. false: something that cannot be */
static bool listen_in(void)
{
    for (;;)
    {
        const int got = os_net_receive(0, &incoming[incoming_bytes], MESSAGE - incoming_bytes);

        if (got < 0)
        {
            gone = true;
            return true;
        }
        if (got == 0)
            return true;
        if ((incoming_bytes += got) < MESSAGE)
            continue;
        incoming_bytes = 0;
        switch (incoming[0])
        {
            case 'I':
                if (incoming[1] != (uint8_t)heard || heard - frame >= RING)
                    return false;
                memcpy(&theirs_at[heard++ % RING], &incoming[2], sizeof(struct seat_input));
                break;
            case 'S':
                their_sums[their_sum_count++ % SUMS] = (uint32_t)incoming[2] << 24 | (uint32_t)incoming[3] << 16
                    | (uint32_t)incoming[4] << 8 | incoming[5];
                break;
            case 'P':
                other_paused = incoming[2] != 0;
                break;
            case 'Q':
                gone = true;
                return true;
            default:
                return false;
        }
    }
}

bool net_sum_due(void)
{
    return playing && frame % SUM_FRAMES == SUM_FRAMES - 1;
}

enum net_result net_frame(const struct seat_input *mine, uint32_t sum, struct seat_input seats[2],
    net_patience patience)
{
    uint32_t start = 0;
    bool waiting = false;

    if (net_sum_due())
    {
        const uint8_t bytes[6] = { (uint8_t)(sum >> 24), (uint8_t)(sum >> 16), (uint8_t)(sum >> 8), (uint8_t)sum };

        my_sums[my_sum_count++ % SUMS] = sum;
        send_message('S', 0, bytes);
    }
    mine_at[(frame + (uint32_t)delay) % RING] = *mine;
    send_message('I', frame + (uint32_t)delay, mine);
    for (;;)
    {
        if (!listen_in())
            return NET_OUT_OF_STEP;
        for (; compared < my_sum_count && compared < their_sum_count; compared++)
            if (my_sums[compared % SUMS] != their_sums[compared % SUMS])
                return NET_OUT_OF_STEP;
        if (heard > frame)
            break;
        if (gone)
            return NET_LEFT;
        if (!waiting)
            start = os_ms();
        waiting = true;
        if (!patience(os_ms() - start, other_paused))
            return NET_CANCELLED;
        os_net_wait(10);
    }
    seats[host ? 0 : 1] = mine_at[frame % RING];
    seats[host ? 1 : 0] = theirs_at[frame % RING];
    frame++;
    return NET_OK;
}

void net_pause(bool paused)
{
    const uint8_t bytes[6] = { paused };

    if (playing)
        send_message('P', 0, bytes);
}

void net_end(void)
{
    if (playing && !gone)
        send_message('Q', 0, NULL);
    playing = false;
    os_net_close();
}
