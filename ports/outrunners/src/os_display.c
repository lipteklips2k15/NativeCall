/* os_display.c - the screen (RTG, or 256 colours through graphics.library) and the controls */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/displayinfo.h>
#include <graphics/modeid.h>
#include <libraries/asl.h>
#include <libraries/lowlevel.h>
#include <devices/inputevent.h>
#include <dos/dos.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <proto/lowlevel.h>
#include <proto/asl.h>
#include <proto/keymap.h>
#include <graphics/text.h>
#include <stdio.h>
#include <string.h>

#include "os.h"

#define VIEW_WIDTH  320
#define MODE_FILE   "PROGDIR:orunners.screenmode"
#define VIEW_HEIGHT 224

extern struct IntuitionBase *IntuitionBase;
extern struct GfxBase *GfxBase;
extern struct Library *CyberGfxBase;
extern struct Library *LowLevelBase;
extern struct Library *AslBase;
extern struct Library *KeymapBase;

static struct Screen *screen;
static struct Window *window;
static UWORD *no_pointer;
static int box_width, box_height;       /* a picture on the screen */
static UBYTE *scaled;                   /* a row of it, and after that, unless it goes to memory, all of it */
static UWORD columns[8192];             /* the picture's column for each of the box's */
static BOOL text_shown, whole_multiples;
static enum { TO_MEMORY, TO_ARGB, TO_CHUNKY } way;    /* how a picture gets to the screen */
static BOOL force_argb;
static ULONG least_width;
static uint32_t pixels[32768];
static struct os_display display = { 0, pixels, 0, 0, "" };

uint8_t os_keys[128];
static uint8_t pressed[128];
static char typed[16];
static unsigned typed_in, typed_out;

/* ---- the pixel formats ---- */

static int bytes_of(LONG format)
{
    switch (format)
    {
        case PIXFMT_LUT8:
            return 1;
        case PIXFMT_RGB15: case PIXFMT_BGR15: case PIXFMT_RGB15PC: case PIXFMT_BGR15PC:
        case PIXFMT_RGB16: case PIXFMT_BGR16: case PIXFMT_RGB16PC: case PIXFMT_BGR16PC:
            return 2;
        case PIXFMT_ARGB32: case PIXFMT_BGRA32: case PIXFMT_RGBA32:
            return 4;
    }
    return 0;                           /* (24 bits without padding: not worth a renderer of its own) */
}

static ULONG swapped(ULONG value)
{
    return (value & 0xff) << 8 | (value >> 8 & 0xff);
}

/* The board's colours are 5 bits each, red lowest */
static ULONG pixel_of(LONG format, ULONG red, ULONG green, ULONG blue)
{
    const ULONG green6 = green << 1 | green >> 4;
    const ULONG red8 = red << 3 | red >> 2, green8 = green << 3 | green >> 2, blue8 = blue << 3 | blue >> 2;

    switch (format)
    {
        case PIXFMT_RGB15:   return red << 10 | green << 5 | blue;
        case PIXFMT_BGR15:   return blue << 10 | green << 5 | red;
        case PIXFMT_RGB15PC: return swapped(red << 10 | green << 5 | blue);
        case PIXFMT_BGR15PC: return swapped(blue << 10 | green << 5 | red);
        case PIXFMT_RGB16:   return red << 11 | green6 << 5 | blue;
        case PIXFMT_BGR16:   return blue << 11 | green6 << 5 | red;
        case PIXFMT_RGB16PC: return swapped(red << 11 | green6 << 5 | blue);
        case PIXFMT_BGR16PC: return swapped(blue << 11 | green6 << 5 | red);
        case PIXFMT_ARGB32:  return red8 << 16 | green8 << 8 | blue8;
        case PIXFMT_BGRA32:  return blue8 << 24 | green8 << 16 | red8 << 8;
        case PIXFMT_RGBA32:  return red8 << 24 | green8 << 16 | blue8 << 8;
        default:             return (red >> 2) << 5 | (green >> 2) << 2 | blue >> 3;    /* 3-3-2 */
    }
}

static void load_palette(void)
{
    static ULONG table[1 + 256 * 3 + 1];
    ULONG *out = table;
    ULONG pen;

    *out++ = 256UL << 16;
    for (pen = 0; pen < 256; pen++)
    {
        *out++ = ((pen >> 5) * 255 / 7) * 0x01010101UL;
        *out++ = ((pen >> 2 & 7) * 255 / 7) * 0x01010101UL;
        *out++ = ((pen & 3) * 255 / 3) * 0x01010101UL;
    }
    *out = 0;
    LoadRGB32(&screen->ViewPort, table);
}

/* ---- the screen ---- */

static BOOL is_rtg(ULONG mode)
{
    return CyberGfxBase && IsCyberModeID(mode);
}

static BOOL mode_size(ULONG mode, LONG *width, LONG *height)
{
    struct DimensionInfo size;

    if (is_rtg(mode))
    {
        *width = GetCyberIDAttr(CYBRIDATTR_WIDTH, mode);
        *height = GetCyberIDAttr(CYBRIDATTR_HEIGHT, mode);
        return *width > 0 && *height > 0;
    }
    if (GetDisplayInfoData(NULL, (UBYTE *)&size, sizeof(size), DTAG_DIMS, mode) == 0 || size.MaxDepth < 8)
        return FALSE;
    *width = size.Nominal.MaxX - size.Nominal.MinX + 1;
    *height = size.Nominal.MaxY - size.Nominal.MinY + 1;
    /* (NTSC shows 200 lines, and the picture's 224 with overscan) */
    if (*height < VIEW_HEIGHT && size.MaxOScan.MaxY - size.MaxOScan.MinY + 1 >= VIEW_HEIGHT)
        *height = VIEW_HEIGHT;
    return TRUE;
}

/* The screen's memory, to write its pixels as they are. NULL: the driver does not give it */
static UBYTE *lock_screen(APTR *lock, ULONG *row_bytes, LONG *format)
{
    ULONG base = 0, bytes = 0, pixel_format = ~0UL;

    *lock = LockBitMapTags(screen->RastPort.BitMap, LBMI_BASEADDRESS, (ULONG)&base, LBMI_BYTESPERROW, (ULONG)&bytes,
                           LBMI_PIXFMT, (ULONG)&pixel_format, TAG_END);
    if (*lock && (!base || !bytes))
    {
        UnLockBitMap(*lock);
        *lock = NULL;
    }
    *row_bytes = bytes;
    *format = pixel_format;
    return *lock ? (UBYTE *)base : NULL;
}

/* Fills in 'way' and gives the format of the pixels to make */
static LONG choose_way(ULONG mode)
{
    APTR lock;
    ULONG row_bytes;
    LONG format;

    way = TO_CHUNKY;
    if (!CyberGfxBase || !GetCyberMapAttr(screen->RastPort.BitMap, CYBRMATTR_ISCYBERGFX)
        || (!is_rtg(mode) && !bytes_of(GetCyberMapAttr(screen->RastPort.BitMap, CYBRMATTR_PIXFMT))))
        return PIXFMT_LUT8;             /* (AROS calls planar bitmaps CyberGraphX's too, of no format) */
    if (!force_argb && lock_screen(&lock, &row_bytes, &format))
    {
        UnLockBitMap(lock);
        if (bytes_of(format))
        {
            way = TO_MEMORY;
            return format;
        }
    }
    if (GetCyberMapAttr(screen->RastPort.BitMap, CYBRMATTR_PIXFMT) == PIXFMT_LUT8)
        return PIXFMT_LUT8;
    way = TO_ARGB;
    return PIXFMT_ARGB32;
}

/* The place a picture gets: 4:3, as on the arcade's monitor, as large as fits. A graphics card's pixels are taken
   to be square; the chipset's are not, but each of its modes fills a 4:3 screen */
static void size_box(ULONG mode, int views)
{
    const int width = display.width / views, height = display.height;
    int fit = width * 3 / 4 < height ? width * 3 / 4 : height;

    if (!is_rtg(mode))
    {
        box_width = width / VIEW_WIDTH * VIEW_WIDTH;
        box_height = height / VIEW_HEIGHT * VIEW_HEIGHT;
    }
    else if (whole_multiples || fit < VIEW_HEIGHT * 5 / 4)      /* (too small a change to be worth uneven pixels) */
    {
        const int across = width / VIEW_WIDTH, down = height / VIEW_HEIGHT, times = across < down ? across : down;

        box_width = VIEW_WIDTH * times;
        box_height = VIEW_HEIGHT * times;
    }
    else
    {
        box_width = fit * 4 / 3 & ~3;
        box_height = fit;
    }
}

static BOOL try_mode(ULONG mode, int views)
{
    static const char *const names[] = { "direct", "ARGB", "chunky" };
    LONG width, height, format, depth = 8;

    if (mode == INVALID_ID || !mode_size(mode, &width, &height)
        || width < views * VIEW_WIDTH || height < VIEW_HEIGHT || width > 8192)
        return FALSE;
    if (is_rtg(mode))
        depth = GetCyberIDAttr(CYBRIDATTR_DEPTH, mode);
    screen = OpenScreenTags(NULL, SA_DisplayID, mode, SA_Width, width, SA_Height, height, SA_Depth, depth,
                            SA_ColorMapEntries, 256, SA_Overscan, OSCAN_STANDARD, SA_Quiet, TRUE,
                            SA_ShowTitle, FALSE, SA_Type, CUSTOMSCREEN,
                            SA_Title, (ULONG)"OutRunners", TAG_END);
    if (!screen)
        return FALSE;
    format = choose_way(mode);
    display.pixel_bytes = bytes_of(format);
    if (!display.pixel_bytes)
    {
        CloseScreen(screen);
        screen = NULL;
        return FALSE;
    }
    display.width = width;
    display.height = height;
    size_box(mode, views);
    sprintf(display.text, "mode 0x%08lx, %ldx%ld, %d bits, %s, picture %dx%d, format %ld, %s", (unsigned long)mode,
            (long)width, (long)height, display.pixel_bytes * 8, is_rtg(mode) ? "RTG" : "native chipset",
            box_width, box_height, (long)format, names[way]);
    for (ULONG colour = 0; colour < 32768; colour++)
        pixels[colour] = pixel_of(format, colour & 31, colour >> 5 & 31, colour >> 10 & 31);
    return TRUE;
}

/* The smallest RTG mode that holds the pictures: 16 bits a pixel first (the least to copy), then 32 */
static BOOL pick_rtg(int views)
{
    static const UBYTE depths[] = { 16, 15, 32, 24 };
    static const UWORD sizes[][2] = { { 320, 240 }, { 640, 480 }, { 800, 600 }, { 1280, 720 } };

    if (!CyberGfxBase)
        return FALSE;
    for (int size = views - 1; size < 4; size++)
        for (int depth = 0; depth < 4; depth++)
        {
            const ULONG mode = BestCModeIDTags(CYBRBIDTG_NominalWidth, sizes[size][0],
                                               CYBRBIDTG_NominalHeight, sizes[size][1],
                                               CYBRBIDTG_Depth, depths[depth], TAG_END);

            if (sizes[size][0] >= least_width && mode != INVALID_ID && is_rtg(mode)
                && bytes_of(GetCyberIDAttr(CYBRIDATTR_PIXFMT, mode)) && try_mode(mode, views))
                return TRUE;
        }
    return FALSE;
}

static BOOL pick_native(int views)
{
    static const ULONG monitors[] = { PAL_MONITOR_ID, DEFAULT_MONITOR_ID, NTSC_MONITOR_ID };
    const ULONG key = views == 2 ? HIRES_KEY : LORES_KEY;

    for (int monitor = 0; monitor < 3; monitor++)
        if (ModeNotAvailable(monitors[monitor] | key) == 0 && try_mode(monitors[monitor] | key, views))
            return TRUE;
    return try_mode(BestModeID(BIDTAG_NominalWidth, views * VIEW_WIDTH, BIDTAG_NominalHeight, 256,
                               BIDTAG_Depth, 8, TAG_END), views);
}

/* ---- the requester ---- */

static ULONG last_mode(void)
{
    unsigned long mode = 0;
    FILE *file = fopen(MODE_FILE, "r");

    if (file)
    {
        if (fscanf(file, "%lx", &mode) != 1)
            mode = 0;
        fclose(file);
    }
    if (mode && ModeNotAvailable(mode) == 0)
        return mode;
    mode = INVALID_ID;
    if (CyberGfxBase)
        mode = BestCModeIDTags(CYBRBIDTG_NominalWidth, 640, CYBRBIDTG_NominalHeight, 480, CYBRBIDTG_Depth, 16, TAG_END);
    return mode != INVALID_ID ? mode : PAL_MONITOR_ID | LORES_KEY;
}

int os_display_choose(int views, uint32_t *mode_id)
{
    struct ScreenModeRequester *requester;
    BOOL chosen;
    FILE *file;

    *mode_id = 0;
    if (!AslBase || !(requester = AllocAslRequestTags(ASL_ScreenModeRequest,
            ASLSM_TitleText, (ULONG)"OutRunners: choose a screen mode", ASLSM_InitialDisplayID, last_mode(),
            ASLSM_MinWidth, views * VIEW_WIDTH, ASLSM_MinHeight, 200, ASLSM_MinDepth, 8, ASLSM_MaxDepth, 32,
            ASLSM_InitialHeight, 300, TAG_END)))
        return 1;
    chosen = AslRequest(requester, NULL);
    if (chosen)
    {
        *mode_id = requester->sm_DisplayID;
        if ((file = fopen(MODE_FILE, "w")))
        {
            fprintf(file, "0x%08lx\n", (unsigned long)*mode_id);
            fclose(file);
        }
    }
    FreeAslRequest(requester);
    return chosen;
}

const struct os_display *os_display_open(int views, uint32_t mode_id, uint32_t size, int argb, int integer)
{
    whole_multiples = integer != 0;
    text_shown = FALSE;
    force_argb = argb;
    least_width = size;
    os_display_close();
    if (!(mode_id ? try_mode(mode_id, views) : pick_rtg(views) || pick_native(views)))
        return NULL;
    window = OpenWindowTags(NULL, WA_CustomScreen, (ULONG)screen, WA_Left, 0, WA_Top, 0,
                            WA_Width, screen->Width, WA_Height, screen->Height, WA_Backdrop, TRUE,
                            WA_Borderless, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_NoCareRefresh, TRUE,
                            WA_IDCMP, IDCMP_RAWKEY | IDCMP_INACTIVEWINDOW, TAG_END);
    scaled = AllocVec((ULONG)box_width * display.pixel_bytes * (way == TO_MEMORY ? 1 : 1 + box_height), MEMF_ANY);
    if (!window || !scaled)
    {
        os_display_close();
        return NULL;
    }
    if ((no_pointer = AllocVec(16, MEMF_CHIP | MEMF_CLEAR)))
        SetPointer(window, no_pointer, 1, 16, 0, 0);
    load_palette();                     /* (pen 0 black, 255 white, on a screen of any depth) */
    os_display_clear();
    return &display;
}

void os_display_close(void)
{
    if (window)
    {
        if (no_pointer)
            ClearPointer(window);
        CloseWindow(window);
    }
    window = NULL;
    if (screen)
        CloseScreen(screen);
    screen = NULL;
    FreeVec(no_pointer);
    no_pointer = NULL;
    FreeVec(scaled);
    scaled = NULL;
    memset(os_keys, 0, sizeof(os_keys));
}

void os_display_clear(void)
{
    if (window)
        SetRast(window->RPort, 0);
}

/* One row of a picture, 'width' pixels made box_width by repeating some */
static void scale_row(const UBYTE *from, int width)
{
    static int mapped_from, mapped_to;
    const int times = box_width % width == 0 ? box_width / width : 0;

    if (!times && (mapped_from != width || mapped_to != box_width))
    {
        for (int x = 0; x < box_width; x++)
            columns[x] = (UWORD)((ULONG)x * width / box_width);
        mapped_from = width;
        mapped_to = box_width;
    }
    if (display.pixel_bytes == 2)
    {
        const UWORD *in = (const UWORD *)from;
        ULONG *out = (ULONG *)scaled;

        if (times == 2 || times == 4)
            for (int x = 0; x < width; x++)
            {
                const ULONG two = (ULONG)in[x] << 16 | in[x];

                *out++ = two;
                if (times == 4)
                    *out++ = two;
            }
        else if (times)
        {
            UWORD *one = (UWORD *)scaled;

            for (int x = 0; x < width; x++)
                for (int time = 0; time < times; time++)
                    *one++ = in[x];
        }
        else
            for (const UWORD *column = columns; column < columns + box_width; column += 2)
                *out++ = (ULONG)in[column[0]] << 16 | in[column[1]];
    }
    else if (display.pixel_bytes == 4)
    {
        const ULONG *in = (const ULONG *)from;
        ULONG *out = (ULONG *)scaled;

        if (times)
            for (int x = 0; x < width; x++)
                for (int time = 0; time < times; time++)
                    *out++ = in[x];
        else
            for (const UWORD *column = columns; column < columns + box_width; column++)
                *out++ = in[*column];
    }
    else
    {
        UBYTE *out = scaled;

        if (times)
            for (int x = 0; x < width; x++)
                for (int time = 0; time < times; time++)
                    *out++ = from[x];
        else
            for (const UWORD *column = columns; column < columns + box_width; column++)
                *out++ = from[*column];
    }
}

/* 'rows' rows of a picture of 'width' x 'height', scaled to the box, one under the other every 'to_bytes' bytes */
static void put_rows(UBYTE *to, ULONG to_bytes, const UBYTE *from, int pitch, int width, int height, int rows)
{
    const ULONG bytes = (ULONG)box_width * display.pixel_bytes;
    int last = -1;

    for (int row = 0; row < rows; row++, to += to_bytes)
    {
        const int source = row * height / box_height;

        if (width == box_width)
        {
            CopyMem((APTR)(from + source * pitch), to, bytes);
            continue;
        }
        if (source != last)
            scale_row(from + source * pitch, width);
        last = source;
        CopyMem(scaled, to, bytes);     /* (the screen's memory is slow to read back) */
    }
}

void os_display_show(int view, int views, const void *picture, int pitch, int width, int height)
{
    const UBYTE *from = picture;
    int left, top, rows = box_height;

    if (!window)
        return;
    if (width > box_width)              /* (the board's wide mode, 416 pixels, on a small screen: its middle) */
    {
        from += (width - box_width) / 2 * display.pixel_bytes;
        width = box_width;
    }
    left = (display.width - views * box_width) / 2 + view * box_width;
    top = (display.height - box_height) / 2;
    if (text_shown && top + rows > display.height - window->RPort->TxHeight)
        rows = display.height - window->RPort->TxHeight - top;
    if (way == TO_MEMORY)
    {
        APTR lock;
        ULONG row_bytes;
        LONG format;
        UBYTE *to = lock_screen(&lock, &row_bytes, &format);

        if (!to)
            return;
        put_rows(to + top * row_bytes + left * display.pixel_bytes, row_bytes, from, pitch, width, height, rows);
        UnLockBitMap(lock);
        return;
    }
    if (width != box_width || height != box_height)
    {
        UBYTE *whole = scaled + box_width * display.pixel_bytes;     /* (after the row scale_row makes) */

        put_rows(whole, box_width * display.pixel_bytes, from, pitch, width, height, rows);
        pitch = box_width * display.pixel_bytes;
        from = whole;
    }
    if (way == TO_ARGB)
        WritePixelArray((APTR)from, 0, 0, pitch, window->RPort, left, top, box_width, rows, RECTFMT_ARGB);
    else
        WriteChunkyPixels(window->RPort, left, top, left + box_width - 1, top + rows - 1, (UBYTE *)from, pitch);
}

void os_display_text(const char *text)
{
    struct RastPort *port;

    if (!window)
        return;
    port = window->RPort;
    SetAPen(port, 0);
    RectFill(port, 0, display.height - port->TxHeight, display.width - 1, display.height - 1);
    text_shown = text != NULL;          /* (the pictures leave the line alone) */
    if (!text)
        return;
    SetAPen(port, 255);
    SetDrMd(port, JAM1);
    Move(port, 4, display.height - port->TxHeight + port->TxBaseline);
    Text(port, (STRPTR)text, strlen(text));
}

/* ---- letters for the menu: the ROM's own ---- */

const uint8_t *os_letter(char letter)
{
    static uint8_t all[96][8];
    static BOOL ready;

    if (!ready)
    {
        struct TextAttr wanted = { (STRPTR)"topaz.font", 8, 0, FPF_ROMFONT };
        struct TextFont *font = OpenFont(&wanted);

        ready = TRUE;
        if (font)
        {
            const ULONG *places = (const ULONG *)font->tf_CharLoc;
            const UBYTE *bits = (const UBYTE *)font->tf_CharData;

            for (int index = 0; index < 96; index++)
            {
                const int code = index + 32;
                ULONG place, width;

                if (code < font->tf_LoChar || code > font->tf_HiChar)
                    continue;
                place = places[code - font->tf_LoChar] >> 16;
                width = places[code - font->tf_LoChar] & 0xffff;
                for (int row = 0; row < 8 && row < font->tf_YSize; row++)
                    for (ULONG column = 0; column < 8 && column < width; column++)
                    {
                        const ULONG bit = place + column;

                        if (bits[row * font->tf_Modulo + bit / 8] & 0x80 >> (bit & 7))
                            all[index][row] |= 0x80 >> column;
                    }
            }
            CloseFont(font);
        }
    }
    return all[(UBYTE)letter >= 32 && (UBYTE)letter < 128 ? letter - 32 : 0];
}

/* ---- the controls ---- */

static void keep_typed(UWORD code, UWORD qualifier)
{
    struct InputEvent event;
    char text[4];

    if (!KeymapBase)
        return;
    memset(&event, 0, sizeof(event));
    event.ie_Class = IECLASS_RAWKEY;
    event.ie_Code = code;
    event.ie_Qualifier = qualifier;
    if (MapRawKey(&event, (STRPTR)text, sizeof(text), NULL) == 1 && typed_in - typed_out < sizeof(typed))
        typed[typed_in++ % sizeof(typed)] = text[0];
}

char os_typed(void)
{
    return typed_in == typed_out ? 0 : typed[typed_out++ % sizeof(typed)];
}

int os_poll_events(void)
{
    struct IntuiMessage *message;

    while (window && (message = (struct IntuiMessage *)GetMsg(window->UserPort)))
    {
        const ULONG class = message->Class;
        const UWORD code = message->Code, qualifier = message->Qualifier;

        ReplyMsg((struct Message *)message);
        if (class == IDCMP_INACTIVEWINDOW)
            memset(os_keys, 0, sizeof(os_keys));    /* (their releases will go to another window) */
        else if (class == IDCMP_RAWKEY && !(qualifier & IEQUALIFIER_REPEAT))
        {
            os_keys[code & 127] = !(code & IECODE_UP_PREFIX);
            if (!(code & IECODE_UP_PREFIX))
            {
                pressed[code & 127] = 1;
                keep_typed(code, qualifier);
            }
        }
    }
    return !(SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C);
}

int os_key_pressed(int code)
{
    const int was = pressed[code];

    pressed[code] = 0;
    return was;
}

uint32_t os_pad(int port)
{
    static const struct { ULONG bit; uint32_t pad; } buttons[] = {
        { JPF_BUTTON_RED, PAD_RED }, { JPF_BUTTON_BLUE, PAD_BLUE }, { JPF_BUTTON_YELLOW, PAD_YELLOW },
        { JPF_BUTTON_GREEN, PAD_GREEN }, { JPF_BUTTON_FORWARD, PAD_FORWARD },
        { JPF_BUTTON_REVERSE, PAD_REVERSE }, { JPF_BUTTON_PLAY, PAD_PLAY },
        { JPF_JOY_LEFT, PAD_LEFT }, { JPF_JOY_RIGHT, PAD_RIGHT }, { JPF_JOY_UP, PAD_UP }, { JPF_JOY_DOWN, PAD_DOWN }
    };
    uint32_t held = 0;
    ULONG state;

    if (!LowLevelBase)
        return 0;
    state = ReadJoyPort(port);
    if ((state & JP_TYPE_MASK) != JP_TYPE_GAMECTLR && (state & JP_TYPE_MASK) != JP_TYPE_JOYSTK)
        return 0;
    for (unsigned index = 0; index < sizeof(buttons) / sizeof(buttons[0]); index++)
        if (state & buttons[index].bit)
            held |= buttons[index].pad;
    return held;
}
