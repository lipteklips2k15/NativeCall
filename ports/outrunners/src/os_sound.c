/*
    os_sound.c - the game's stereo mix to ahi.device.

    The game makes its sound a frame at a time and a frame may come late, so a process of its own feeds AHI
    from a ring buffer: with nothing to play it sends silence, and the game never waits for the sound.
*/
#include <exec/types.h>
#include <exec/memory.h>
#include <devices/ahi.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>

#include "os.h"

#define RING_FRAMES   16384UL           /* a power of two */
#define BUFFER_FRAMES 1024UL
#define FRAME_BYTES   4UL
#define CUSHION       2048UL            /* what must wait before it plays (again) */

static ULONG ring[RING_FRAMES];         /* a stereo sample in each */
static volatile ULONG ring_in, ring_out;    /* one writer each: the game, the process */
static volatile BOOL stop;
static volatile LONG started;           /* 0 not yet, 1 playing, -1 failed */
static volatile BOOL finished;
static volatile ULONG gaps;
static volatile BOOL flowing;
static ULONG sound_rate, sound_unit;
static struct Task *parent;
static BYTE parent_signal = -1;
static BOOL running;

static void fill(ULONG *buffer)
{
    ULONG out = ring_out, count = ring_in - out, frame;

    /* after a gap one silence, not a row of stutters: it goes on once there is something in hand */
    if (count >= CUSHION)
        flowing = TRUE;
    if (!flowing)
        count = 0;
    if (count > BUFFER_FRAMES)
        count = BUFFER_FRAMES;
    for (frame = 0; frame < count; frame++)
        buffer[frame] = ring[(out + frame) & (RING_FRAMES - 1)];
    if (count < BUFFER_FRAMES)
    {
        memset(&buffer[count], 0, (BUFFER_FRAMES - count) * FRAME_BYTES);
        gaps++;
        flowing = FALSE;
    }
    ring_out = out + count;
}

static void sound_process(void)
{
    struct MsgPort *port = CreateMsgPort();
    struct AHIRequest *io[2] = { NULL, NULL };
    ULONG *buffers = AllocVec(2 * BUFFER_FRAMES * FRAME_BYTES, MEMF_PUBLIC | MEMF_CLEAR);
    struct AHIRequest *link = NULL;
    BOOL open = FALSE;
    int turn = 0;

    if (port && buffers && (io[0] = (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest))))
    {
        io[0]->ahir_Version = 4;
        open = OpenDevice((STRPTR)AHINAME, sound_unit, (struct IORequest *)io[0], 0) == 0;
    }
    if (open && (io[1] = AllocVec(sizeof(struct AHIRequest), MEMF_PUBLIC)))
        CopyMem(io[0], io[1], sizeof(struct AHIRequest));
    started = io[1] ? 1 : -1;
    Signal(parent, 1UL << parent_signal);

    while (io[1] && !stop)
    {
        struct AHIRequest *now = io[turn];
        ULONG *buffer = &buffers[turn * BUFFER_FRAMES];

        fill(buffer);
        now->ahir_Std.io_Message.mn_Node.ln_Pri = 0;
        now->ahir_Std.io_Command = CMD_WRITE;
        now->ahir_Std.io_Data = buffer;
        now->ahir_Std.io_Length = BUFFER_FRAMES * FRAME_BYTES;
        now->ahir_Std.io_Offset = 0;
        now->ahir_Frequency = sound_rate;
        now->ahir_Type = AHIST_S16S;
        now->ahir_Volume = 0x10000;
        now->ahir_Position = 0x8000;
        now->ahir_Link = link;
        SendIO((struct IORequest *)now);
        if (link)
            WaitIO((struct IORequest *)link);
        link = now;
        turn ^= 1;
    }
    if (link)
    {
        AbortIO((struct IORequest *)link);
        WaitIO((struct IORequest *)link);
    }
    if (open)
        CloseDevice((struct IORequest *)io[0]);
    if (io[1])
        FreeVec(io[1]);
    if (io[0])
        DeleteIORequest((struct IORequest *)io[0]);
    if (buffers)
        FreeVec(buffers);
    if (port)
        DeleteMsgPort(port);
    Forbid();                           /* until this process is gone: its code may be unloaded after */
    finished = TRUE;
    Signal(parent, 1UL << parent_signal);
}

int os_sound_open(uint32_t rate, uint32_t unit)
{
    sound_unit = unit;
    parent = FindTask(NULL);
    if (parent_signal < 0 && (parent_signal = AllocSignal(-1)) < 0)
        return 0;
    sound_rate = rate;
    stop = FALSE;
    finished = FALSE;
    started = 0;
    ring_in = ring_out = 0;
    flowing = FALSE;
    if (!CreateNewProcTags(NP_Entry, (ULONG)sound_process, NP_Name, (ULONG)"OutRunners sound",
                           NP_Priority, 5, NP_StackSize, 8192, TAG_END))
        return 0;
    running = TRUE;
    while (!started)
        Wait(1UL << parent_signal);
    if (started < 0)
    {
        os_sound_close();
        return 0;
    }
    return 1;
}

void os_sound_close(void)
{
    if (running)
    {
        /* (the flag, not the signal, says so: the two signals of a process that failed can arrive as one) */
        stop = TRUE;
        while (!finished)
            Wait(1UL << parent_signal);
        running = FALSE;
    }
    if (parent_signal >= 0)
        FreeSignal(parent_signal);
    parent_signal = -1;
}

void os_sound_queue(const int16_t *samples, uint32_t frames, uint32_t most)
{
    const ULONG *from = (const ULONG *)samples;
    ULONG in = ring_in, frame;

    if (!running || in - ring_out > most || in - ring_out + frames > RING_FRAMES)
        return;
    for (frame = 0; frame < frames; frame++)
        ring[(in + frame) & (RING_FRAMES - 1)] = from[frame];
    ring_in = in + frames;
}

uint32_t os_sound_gaps(void)
{
    return gaps;
}
