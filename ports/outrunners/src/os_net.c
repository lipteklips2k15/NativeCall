/* os_net.c - TCP connections through bsdsocket.library (AmiTCP, Roadshow, Miami, UAE) */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/bsdsocket.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>

#include "os.h"

/* (the stacks' numbers, BSD's; the C library has its own) */
#define WOULD_BLOCK  35
#define IN_PROGRESS  36
#define INTERRUPTED  4

struct Library *SocketBase;

static LONG listener = -1, connections[NET_SLOTS] = { -1, -1, -1 };

static BOOL open_library(void)
{
    return SocketBase || (SocketBase = OpenLibrary("bsdsocket.library", 3));
}

/* no waiting in the calls, and no holding small messages back */
static void set_up(LONG at)
{
    LONG one = 1;

    IoctlSocket(at, FIONBIO, (APTR)&one);
    setsockopt(at, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

/* (something comes, with 'at' -1: on any of the connections) */
static BOOL ready(LONG at, BOOL to_write, ULONG ms)
{
    struct { ULONG seconds, micros; } time = { ms / 1000, ms % 1000 * 1000 };
    ULONG set[8] = { 0 };           /* (an fd_set of 256: a bit a socket, the first the lowest) */

    LONG highest = -1;

    for (int slot = 0; slot < NET_SLOTS + (at >= 0); slot++)
    {
        const LONG one = at >= 0 ? at : connections[slot];

        if (one < 0 || one >= 256)
            continue;
        set[one / 32] |= 1UL << (one % 32);
        if (one > highest)
            highest = one;
    }
    if (highest < 0)
        return FALSE;
    return WaitSelect(highest + 1, to_write ? NULL : set, to_write ? set : NULL, NULL, (APTR)&time, NULL) > 0;
}

const char *os_net_listen(int port)
{
    struct sockaddr_in address;
    LONG one = 1;

    os_net_close();
    if (!open_library())
        return "No TCP/IP software is running.";
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = port;
    listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0)
        return "No socket could be opened.";
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(listener, (struct sockaddr *)&address, sizeof(address)) < 0 || listen(listener, 1) < 0)
    {
        os_net_close();
        return "The port is in use.";
    }
    set_up(listener);
    return NULL;
}

int os_net_accept(int slot)
{
    struct sockaddr_in address;
    socklen_t size = sizeof(address);

    if (listener < 0 || !ready(listener, FALSE, 0))
        return 0;
    connections[slot] = accept(listener, (struct sockaddr *)&address, &size);
    if (connections[slot] < 0)
        return 0;
    set_up(connections[slot]);
    return 1;
}

void os_net_deaf(void)
{
    if (listener >= 0)
        CloseSocket(listener);
    listener = -1;
}

const char *os_net_connect(const char *name, int port)
{
    struct sockaddr_in address;
    struct hostent *entry;

    os_net_close();
    if (!open_library())
        return "No TCP/IP software is running.";
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = port;
    address.sin_addr.s_addr = inet_addr((STRPTR)name);
    if (address.sin_addr.s_addr == INADDR_NONE)
    {
        if (!(entry = gethostbyname((STRPTR)name)))
            return "There is no computer of that name.";
        memcpy(&address.sin_addr, entry->h_addr_list[0], sizeof(address.sin_addr));
    }
    connections[0] = socket(AF_INET, SOCK_STREAM, 0);
    if (connections[0] < 0)
        return "No socket could be opened.";
    set_up(connections[0]);
    if (connect(connections[0], (struct sockaddr *)&address, sizeof(address)) < 0
        && Errno() != IN_PROGRESS && Errno() != WOULD_BLOCK)
    {
        os_net_close();
        return "Nobody is hosting there.";
    }
    return NULL;
}

int os_net_connected(void)
{
    LONG error = 0;
    socklen_t size = sizeof(error);

    if (connections[0] < 0)
        return -1;
    if (!ready(connections[0], TRUE, 0))
        return 0;
    if (getsockopt(connections[0], SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error)
        return -1;
    return 1;
}

int os_net_send(int slot, const void *data, int size)
{
    const UBYTE *from = data;

    while (size > 0)
    {
        const LONG sent = send(connections[slot], (APTR)from, size, 0);

        if (sent > 0)
        {
            from += sent;
            size -= sent;
        }
        else if (sent == 0 || (Errno() != WOULD_BLOCK && Errno() != INTERRUPTED) || !ready(connections[slot], TRUE, 5000))
            return 0;
    }
    return 1;
}

int os_net_receive(int slot, void *data, int size)
{
    const LONG got = recv(connections[slot], data, size, 0);

    if (got > 0)
        return got;
    return got < 0 && (Errno() == WOULD_BLOCK || Errno() == INTERRUPTED) ? 0 : -1;
}

void os_net_wait(uint32_t ms)
{
    ready(-1, FALSE, ms);
}

void os_net_address(char *text)
{
    const ULONG own = SocketBase ? gethostid() : 0;

    if (own == 0 || own == INADDR_NONE || own >> 24 == 127)
        strcpy(text, "(see your TCP/IP software)");
    else
        sprintf(text, "%lu.%lu.%lu.%lu", own >> 24, own >> 16 & 255, own >> 8 & 255, own & 255);
}

void os_net_drop(int slot)
{
    if (connections[slot] >= 0)
        CloseSocket(connections[slot]);
    connections[slot] = -1;
}

void os_net_close(void)
{
    os_net_deaf();
    for (int slot = 0; slot < NET_SLOTS; slot++)
        os_net_drop(slot);
    if (SocketBase)
        CloseLibrary(SocketBase);
    SocketBase = NULL;
}
