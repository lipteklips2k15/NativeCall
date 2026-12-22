/* os_main.c - libraries, the clock and messages */
#include <exec/types.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os.h"

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *CyberGfxBase;
struct Library *LowLevelBase;
struct Device *TimerBase;
struct Library *AslBase;
struct Library *KeymapBase;

static struct MsgPort *timer_port;
static struct timerequest *timer_io;
static BOOL timer_open;
static ULONG clock_rate;
static uint64_t clock_start;

static uint64_t clock_now(void)
{
    struct EClockVal value;

    clock_rate = ReadEClock(&value);
    return (uint64_t)value.ev_hi << 32 | value.ev_lo;
}

uint64_t os_us(void)
{
    const uint64_t ticks = clock_now() - clock_start;

    return ticks * 1000000u / clock_rate;
}

uint32_t os_ms(void)
{
    return (uint32_t)(os_us() / 1000u);
}

/* Sleeps for all but the last millisecond, which it spends looking at the clock */
void os_wait_until(uint64_t us)
{
    uint64_t now;

    while ((now = os_us()) < us)
    {
        const ULONG left = (ULONG)(us - now);

        if (left <= 2000)
            continue;
        timer_io->tr_node.io_Command = TR_ADDREQUEST;
        timer_io->tr_time.tv_secs = (left - 1000) / 1000000;
        timer_io->tr_time.tv_micro = (left - 1000) % 1000000;
        DoIO((struct IORequest *)timer_io);
    }
}

int os_open(void)
{
    IntuitionBase = (struct IntuitionBase *)OpenLibrary("intuition.library", 40);
    GfxBase = (struct GfxBase *)OpenLibrary("graphics.library", 40);
    if (!IntuitionBase || !GfxBase)
    {
        os_message("OutRunners needs AmigaOS 3.1 or newer.");
        return 0;
    }
    CyberGfxBase = OpenLibrary("cybergraphics.library", 41);    /* optional: RTG */
    AslBase = OpenLibrary("asl.library", 38);                  /* optional: the screen mode requester */
    KeymapBase = OpenLibrary("keymap.library", 37);
    LowLevelBase = OpenLibrary("lowlevel.library", 40);         /* optional: joypads */
    timer_port = CreateMsgPort();
    timer_io = timer_port ? (struct timerequest *)CreateIORequest(timer_port, sizeof(*timer_io)) : NULL;
    if (!timer_io || OpenDevice((STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)timer_io, 0) != 0)
    {
        os_message("The timer could not be opened.");
        return 0;
    }
    timer_open = TRUE;
    TimerBase = timer_io->tr_node.io_Device;
    clock_start = clock_now();
    return 1;
}

int os_arguments(struct os_arguments *arguments)
{
    enum { ASSETS, BOTH, RIGHT, MODE, NOSOUND, FPS, TEST, SECONDS, SIZE, ARGB, INTEGER, AUTO, UNIT, HOST, JOIN, PORT, CABINETS_, COUNT };
    LONG values[COUNT] = { 0 };
    struct RDArgs *read;

    memset(arguments, 0, sizeof(*arguments));
    if (!((struct Process *)FindTask(NULL))->pr_CLI)
        return 1;
    read = ReadArgs((STRPTR)"ASSETS/K,BOTH/S,RIGHT/S,MODE/K,NOSOUND/S,FPS/S,TEST/S,SECONDS/K/N,SIZE/K/N,ARGB/S,INTEGER/S,AUTO/S,UNIT/K/N,HOST/S,JOIN/K,PORT/K/N,CABINETS/S", values, NULL);
    if (!read)
    {
        PrintFault(IoErr(), (STRPTR)"OutRunners");
        return 0;
    }
    if (values[ASSETS])
        strncpy(arguments->assets, (const char *)values[ASSETS], sizeof(arguments->assets) - 1);
    arguments->both = values[BOTH] != 0;
    arguments->right = values[RIGHT] != 0;
    arguments->host = values[HOST] != 0;
    arguments->cabinets = values[CABINETS_] != 0;
    if (values[JOIN])
        snprintf(arguments->join, sizeof(arguments->join), "%.63s", (const char *)values[JOIN]);
    arguments->port = values[PORT] ? *(const ULONG *)values[PORT] : 0;
    arguments->mode = values[MODE] ? strtoul((const char *)values[MODE], NULL, 0) : 0;
    arguments->no_sound = values[NOSOUND] != 0;
    arguments->fps = values[FPS] != 0;
    arguments->test = values[TEST] != 0;
    arguments->argb = values[ARGB] != 0;
    arguments->integer = values[INTEGER] != 0;
    arguments->automatic = values[AUTO] != 0;
    arguments->unit = values[UNIT] ? *(const ULONG *)values[UNIT] : 0;
    arguments->size = values[SIZE] ? *(const ULONG *)values[SIZE] : 0;
    arguments->seconds = values[SECONDS] ? *(const ULONG *)values[SECONDS] : 0;
    FreeArgs(read);
    return 1;
}

void os_close(void)
{
    os_net_close();
    os_sound_close();
    os_display_close();
    if (timer_open)
        CloseDevice((struct IORequest *)timer_io);
    timer_open = FALSE;
    if (timer_io)
        DeleteIORequest((struct IORequest *)timer_io);
    timer_io = NULL;
    if (timer_port)
        DeleteMsgPort(timer_port);
    timer_port = NULL;
    if (KeymapBase)
        CloseLibrary(KeymapBase);
    KeymapBase = NULL;
    if (AslBase)
        CloseLibrary(AslBase);
    AslBase = NULL;
    if (LowLevelBase)
        CloseLibrary(LowLevelBase);
    LowLevelBase = NULL;
    if (CyberGfxBase)
        CloseLibrary(CyberGfxBase);
    CyberGfxBase = NULL;
    if (GfxBase)
        CloseLibrary((struct Library *)GfxBase);
    GfxBase = NULL;
    if (IntuitionBase)
        CloseLibrary((struct Library *)IntuitionBase);
    IntuitionBase = NULL;
}

void os_message(const char *text)
{
    static struct EasyStruct box = { sizeof(struct EasyStruct), 0, (STRPTR)"OutRunners", (STRPTR)"%s",
                                     (STRPTR)"OK" };

    if (((struct Process *)FindTask(NULL))->pr_CLI || !IntuitionBase)
        printf("%s\n", text);
    else
    {
        ULONG args[1] = { (ULONG)text };

        EasyRequestArgs(NULL, &box, NULL, args);
    }
}
