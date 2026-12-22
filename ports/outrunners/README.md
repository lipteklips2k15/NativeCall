# OutRunners for AmigaOS

A port of [outrunners-decomp](https://github.com/cheviman/outrunners-decomp), Sebastian Toyos's decompilation of
Sega's 1992 arcade game *OutRunners*, to 68k Amigas. It is meant for an Emu68/PiStorm machine with a graphics card
driver and AHI, and is plain 68k code: it does not need NativeCall.

**Status: the game plays**, in an emulator (see [What has been tested](#what-has-been-tested)) and on real hardware; the
network game has only been played in emulators so far.

## What you need

- 68040, 68060 or Emu68, with FPU. Slow processors will not reach full speed.
- AmigaOS 3.1 or newer.
- A CyberGraphX or Picasso96 screen of 320x240 or more. Without one it uses an AGA screen in 256 colours, slower and
  with coarser colours.
- `ahi.device` for sound (optional). It plays through AHI unit 0; the AHI preferences
  say which sound card and mode that is. `UNIT` picks another.
- TCP/IP software with `bsdsocket.library` (Roadshow, AmiTCP, Miami) for a network game (optional).
- Your own OutRunners ROM set (MAME's `orunners`), and a PC with Python 3.10 or newer to extract its data once.

## Installing

1. On the PC, get the game's sources, put your `orunners.zip` in the `rom` folder, and extract:

   ```bash
   git clone --recursive https://github.com/cheviman/outrunners-decomp
   cd outrunners-decomp
   git checkout --recurse-submodules cde9ca595e2a6132908e4245a2844d006d89b06c
   python tools/verify_rom.py
   python extract_assets.py
   ```

   This makes the folder `assets`. (The checkout picks the version this port was made from.)
2. Copy `OutRunners` and the whole `assets` folder into one drawer on the Amiga.
   At least three of the data files have names longer than 30 characters, so use a partition that allows them:
   PFS3, SFS, or FFS with long file names. Plain FFS does not.
3. In a Shell, in that drawer: `OutRunners`

To try the machine first, without any game data: `OutRunners TEST`. It shows a moving scene with a tone, and Escape
ends it. It then prints how long a picture takes. The game draws up to 60 a second, so aim for less than about 16 ms
for drawing, screen and sound together, less what the game's own code needs. A slower machine leaves out pictures.

## The screen

At the start a requester asks for the screen mode, and offers the last one chosen (kept in `orunners.screenmode`); Cancel
leaves. The picture is enlarged to fill the mode at 4:3, the shape of the arcade's monitor, so a wide mode has borders at
the sides. In a mode that is hardly larger than the picture, such as 320x240, it is shown as it is. On chipset (AGA)
modes it grows by whole numbers.

16-bit modes are the quickest, and a larger picture takes longer to copy.

## Options

| Option | |
|---|---|
| `ASSETS folder` | where the data is (default: `assets`, next to the program) |
| `BOTH` | both players' screens side by side (needs a screen 640 wide, and twice the drawing) |
| `RIGHT` | start with the right-hand screen |
| `MODE id` | use this screen mode, for example `MODE 0x50001000`, and do not ask |
| `AUTO` | pick a screen mode (the smallest that fits) and do not ask |
| `SIZE n` | pick a graphics card mode at least n wide and do not ask |
| `INTEGER` | enlarge the picture by whole numbers only: even pixels, larger borders |
| `ARGB` | hand the pictures to the graphics library instead of writing to the card's memory: slower, for when the screen stays black |
| `UNIT n` | AHI unit 0 to 3 (default 0) |
| `NOSOUND` | no sound |
| `HOST` | start by waiting for a network game's other player |
| `CABINETS` | with `HOST`: for linked cabinets, up to four Amigas |
| `JOIN address` | start by joining the network game at that address |
| `PORT n` | the network game's TCP port (default 4992; the same on both) |
| `FPS` | show the speed (also F3) |
| `TEST` | the test scene |
| `SECONDS n` | stop after n seconds of play |

## Controls

| | Keyboard (player 1) | CD32 pad |
|---|---|---|
| Wheel | cursor left, right | left, right |
| Gas, brake | cursor up, down | red, blue |
| Gear up, down | Q, A | up or forward, down or reverse |
| DJ | Space | yellow |
| Song back, on | [ and ] | |
| Start | 1 (player 2: 2) | play |
| Pause | P or Escape | green |
| Coin, with free play off | 5 (player 2: 6) | green |

9: service. F2: test. F3: speed. F4: the other player's screen.

Player 1's pad goes in the joystick port, player 2's in the mouse port. The settings and records are kept next to the
program, in `orunners.eeprom` and `orunners.bookkeeping`, the same files as the PC version's.

## Pause menu, dip switches

P, Escape or the pad's green button stops the game and opens a menu: cursor keys or pad, Return or red to choose, Escape
or blue to go back. Quit is there too. (With free play off the green button is the coin.)

*Dip switches* holds the arcade's settings: free play or the price of a game, the difficulty, seconds more or less for
each part of the race, and sound during the attract mode. (The arcade keeps them in a memory chip and has no switches
for them.) They are saved. Free play is on until you change it: the game then asks for the start button instead of coins.

*Arcade test menu* is the machine's own. There, 9 moves and F2 chooses.

## Network game

Up to four Amigas race each other, each with its own screen, over a local network or the internet:

1. On the first: pause menu, *Network game*, then *Host for two players* or *Host linked cabinets*. It shows its address.
2. On the others: *Network game*, *Join either at*, type that address, Return.
3. With linked cabinets, Return on the host starts once at least one other is there; with four it starts by itself.
4. All machines start anew. Each player presses start (1 on the keyboard), the others within ten seconds of the first.

The host's dip switches count, and any player's pause stops all. Everybody runs at the speed of the slowest Amiga. Use the
same version on all. For play over the internet the host's router has to pass the TCP port (4992) on to the Amiga. The
connection is not encrypted, and whoever connects is in.

### Linked cabinets

This is the arcade's own link between up to four cabinets. Each Amiga is one cabinet and drives its own cars, so
steering answers at once; the others' cars are shown a few frames late, 4 on a fast network. A cabinet has two seats: with
`BOTH`, two players share an Amiga, which makes up to eight in a race.

When a guest leaves, the others start again without it. When the host leaves, everybody plays on alone. Nobody can
join once the host has started. The records of the race are kept on the host.

### Two players

Both Amigas are one cabinet here. The host is the left seat, the other the right one, and both use player 1's keys or
pad. When one leaves, the other machine goes back to playing alone.

Both machines run the whole game and exchange only what the players do, so it needs less of the network than linked
cabinets, but steering answers a few frames later than alone: 2 on a fast network, more the longer messages take.

## Building

```bash
./build.sh          # dist/OutRunners
./build.sh test     # the port's renderer and sampler against the game's own, on this computer
```

It needs Docker and git; `test` needs gcc and make instead of Docker. The game's sources are fetched into `build/` and patched with
`patches/outrunners-amiga.patch`; nothing of them is kept in this repository.

- `src/main.c`: the front-end (frame, controls, saved files)
- `src/menu.c`, `src/dips.c`: the pause menu, and the settings it changes
- `src/net.c`: the network game for two
- `src/cabinets.c`: the arcade's link board, over TCP/IP
- `src/video_fast.c`: the board's video, rewritten for a 68k
- `src/os_*.c`: screen, keyboard and pads, AHI, timer, TCP/IP, and the game's tasks
- `test/os_pc.c`: the same for a PC, with keys from a script and pictures into files (`make pc`)
- `src/selftest.c`: `TEST`

## What has been tested

- The new renderer against the game's own: random boards, every pixel compared, on a PC and as 68k code in an
  emulated 68040. No differences.
- The changed sampler against the original, on a PC: no differences.
- The game with its data in FS-UAE (68040, AROS's ROM, RTG): loading, the attract mode, coin, start, and driving into the
  first stage, with the keyboard and with a CD32 pad. On AGA only that it loads, and `TEST`.
- `TEST` on RTG 320x240 and 640x480, direct and `ARGB`, and on AGA.
- The screen mode requester, and scaling on 640x480, 800x600, 1280x720 and AGA 640x512.
- AHI took the sound, but nobody has listened to it there.

- The pause menu, changed settings kept over a restart, playing with coins, and the arcade's test menu: on a PC with
  `test/os_pc.c`, and the menu's pages in the emulator.
- The network game: pairs of PC copies through thousands of frames of head-to-head racing, the game's memory the same on
  both at every frame, also over a slow, broken-up connection; pausing, leaving, nobody there, and games made to
  differ. Two emulated Amigas linked, raced and paused.

- Linked cabinets: two, three and four PC copies in one race, also with all eight seats taken; a race of two to its
  goal; pausing, leaving, the host leaving, and a slow, broken-up connection. Three emulated Amigas linked and
  raced past the first checkpoint.
- A whole race to its goal, on a PC, driven by `test/autopilot.c`.

**Not tested:** two players on one Amiga with two pads, and network games between real Amigas or over the internet.

## Licenses

outrunners-decomp is BSD 3-Clause, copyright Sebastian Toyos (`LICENSE.outrunners-decomp`). Its video and sampler follow
MAME's System 32 driver and MultiPCM (BSD 3-Clause, `LICENSE.mame`), and so does `src/video_fast.c`. `src/main.c` and
`src/video_fast.c` derive from it and are under the same license; the rest of this folder is under NativeCall's MIT
License. OutRunners is a trademark of SEGA; this project is not affiliated with or endorsed by SEGA.
