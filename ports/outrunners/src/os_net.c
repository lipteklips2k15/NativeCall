/* os_net.c - one TCP connection through bsdsocket.library (AmiTCP, Roadshow, Miami, UAE) */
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

static LONG listener = -1, connection = -1;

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

static BOOL ready(LONG at, BOOL to_write, ULONG ms)
{
    struct { ULONG seconds, micros; } time = { ms / 1000, ms % 1000 * 1000 };
    ULONG set[8] = { 0 };           /* (an fd_set of 256: a bit a socket, the first the lowest) */

    if (at < 0 || at >= 256)
        return FALSE;
    set[at / 32] = 1UL << (at % 32);
    return WaitSelect(at + 1, to_write ? NULL : set, to_write ? set : NULL, NULL, (APTR)&time, NULL) > 0;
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

int os_net_accept(void)
{
    struct sockaddr_in address;
    socklen_t size = sizeof(address);

    if (!ready(listener, FALSE, 0))
        return 0;
    connection = accept(listener, (struct sockaddr *)&address, &size);
    if (connection < 0)
        return 0;
    set_up(connection);
    CloseSocket(listener);
    listener = -1;
    return 1;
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
    connection = socket(AF_INET, SOCK_STREAM, 0);
    if (connection < 0)
        return "No socket could be opened.";
    set_up(connection);
    if (connect(connection, (struct sockaddr *)&address, sizeof(address)) < 0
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

    if (connection < 0)
        return -1;
    if (!ready(connection, TRUE, 0))
        return 0;
    if (getsockopt(connection, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error)
        return -1;
    return 1;
}

int os_net_send(const void *data, int size)
{
    const UBYTE *from = data;

    while (size > 0)
    {
        const LONG sent = send(connection, (APTR)from, size, 0);

        if (sent > 0)
        {
            from += sent;
            size -= sent;
        }
        else if (sent == 0 || (Errno() != WOULD_BLOCK && Errno() != INTERRUPTED) || !ready(connection, TRUE, 5000))
            return 0;
    }
    return 1;
}

int os_net_receive(void *data, int size)
{
    const LONG got = recv(connection, data, size, 0);

    if (got > 0)
        return got;
    return got < 0 && (Errno() == WOULD_BLOCK || Errno() == INTERRUPTED) ? 0 : -1;
}

void os_net_wait(uint32_t ms)
{
    ready(connection, FALSE, ms);
}

void os_net_address(char *text)
{
    const ULONG own = SocketBase ? gethostid() : 0;

    if (own == 0 || own == INADDR_NONE || own >> 24 == 127)
        strcpy(text, "(see your TCP/IP software)");
    else
        sprintf(text, "%lu.%lu.%lu.%lu", own >> 24, own >> 16 & 255, own >> 8 & 255, own & 255);
}

void os_net_close(void)
{
    if (listener >= 0)
        CloseSocket(listener);
    if (connection >= 0)
        CloseSocket(connection);
    listener = connection = -1;
    if (SocketBase)
        CloseLibrary(SocketBase);
    SocketBase = NULL;
}
