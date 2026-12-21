# OutRunners for AmigaOS

A port of [outrunners-decomp](https://github.com/cheviman/outrunners-decomp), Sebastian Toyos's decompilation of
Sega's 1992 arcade game *OutRunners*, to 68k Amigas. It is meant for an Emu68/PiStorm machine with a graphics card
driver and AHI, and is plain 68k code: it does not need NativeCall.

**Status: the game plays in an emulator** (see [What has been tested](#what-has-been-tested)); on real hardware it is
still being tried out.

## What you need

- 68040, 68060 or Emu68, with FPU. Slow processors will not reach full speed.
- AmigaOS 3.0 or newer.
- A CyberGraphX or Picasso96 screen of 320x240 or more. Without one it uses an AGA screen in 256 colours, slower and
  with coarser colours.
- `ahi.device` for sound (optional). It plays through AHI's default unit, set in AHI prefs.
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

## Options

| Option | |
|---|---|
| `ASSETS folder` | where the data is (default: `assets`, next to the program) |
| `BOTH` | both players' screens side by side (needs a screen 640 wide, and twice the drawing) |
| `RIGHT` | start with the right-hand screen |
| `MODE id` | use this screen mode, for example `MODE 0x50001000` |
| `SIZE n` | a graphics card screen at least n wide, for example `SIZE 640`, which doubles the picture |
| `ARGB` | hand the pictures to the graphics library instead of writing to the card's memory: slower, for when the screen stays black |
| `NOSOUND` | no sound |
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
| Coin | 5 (player 2: 6) | green |
| Start | 1 (player 2: 2) | play |

9: service. F2: test menu. F3: speed. F4: the other player's screen. Escape: quit.

Player 1's pad goes in the joystick port, player 2's in the mouse port. The settings and records are kept next to the
program, in `orunners.eeprom` and `orunners.bookkeeping`, the same files as the PC version's.

## Building

```bash
./build.sh          # dist/OutRunners
./build.sh test     # the port's renderer and sampler against the game's own, on this computer
```

It needs Docker and git; `test` needs gcc and make instead of Docker. The game's sources are fetched into `build/` and patched with
`patches/outrunners-amiga.patch`; nothing of them is kept in this repository.

- `src/main.c`: the front-end (frame, controls, saved files)
- `src/video_fast.c`: the board's video, rewritten for a 68k
- `src/os_*.c`: screen, keyboard and pads, AHI, timer, and the game's tasks
- `src/selftest.c`: `TEST`

## What has been tested

- The new renderer against the game's own: random boards, every pixel compared, on a PC and as 68k code in an
  emulated 68040. No differences.
- The changed sampler against the original, on a PC: no differences.
- The game with its data in FS-UAE (68040, AROS's ROM, RTG): loading, the attract mode, coin, start, and driving into the
  first stage, with the keyboard and with a CD32 pad. On AGA only that it loads, and `TEST`.
- `TEST` on RTG 320x240 and 640x480, direct and `ARGB`, and on AGA.
- AHI took the sound, but nobody has listened to it there.

**Not tested:** a whole race to a goal, two players, and that the saved settings come back.

## Licenses

outrunners-decomp is BSD 3-Clause, copyright Sebastian Toyos (`LICENSE.outrunners-decomp`). Its video and sampler follow
MAME's System 32 driver and MultiPCM (BSD 3-Clause, `LICENSE.mame`), and so does `src/video_fast.c`. `src/main.c` and
`src/video_fast.c` derive from it and are under the same license; the rest of this folder is under NativeCall's MIT
License. OutRunners is a trademark of SEGA; this project is not affiliated with or endorsed by SEGA.
