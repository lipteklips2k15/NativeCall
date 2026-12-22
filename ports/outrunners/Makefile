# OutRunners for AmigaOS (68k). ./build.sh runs this in a container; directly it needs m68k-amigaos-gcc.
#
#   GAME    the outrunners-decomp sources, with patches/outrunners-amiga.patch applied (build.sh does both)
#   make            build/OutRunners
#   make tests      build/video_test (the renderer against the game's own), build/OutRunnersHeadless (the
#                   game without a screen, for the scenarios' hashes: tests/controls in outrunners-decomp)
#   make pc         build/OutRunnersPC: the whole port with test/os_pc.c in AmigaOS' place, for scripted runs
#   make check      the port's renderer and sampler against the game's own, on this computer

GAME ?= build/outrunners-decomp
CC   := m68k-amigaos-gcc
B    := build

# As the SDK's 68k programs (sdk/mk/nativecall.mk): runs on 68040, 68060 and Emu68
CPU     ?= -m68040 -mtune=68060 -mhard-float -fno-branch-count-reg
COMMON  := -O2 $(CPU) -noixemul -std=gnu11 -Wall -I$(GAME)/runtime/include -Isrc
CFLAGS_GAME := $(COMMON) -fno-strict-aliasing -DVIDEO_LAYER_ALIGNMENT=4 -DORUNNERS_AMIGA \
               -I$(GAME)/src -I$(GAME)/src/sound
CFLAGS_OS   := $(COMMON) -Wno-pointer-sign
LDFLAGS     := $(CPU) -noixemul

RUNTIME := machine io script memory_census video_layer sound_program sound_schedule sound_requests sound_layer \
           sampler game assets assets_media assets_midi game_sound game_tests video_devices devices \
           layer_memories json png inflate
PORT    := main video_fast selftest dips menu net cabinets
OS      := os_main os_tasks os_display os_sound os_net

GAME_SRCS := $(RUNTIME:%=runtime/src/%.c) $(sort $(patsubst $(GAME)/%,%,$(shell find $(GAME)/src -name '*.c')))
GAME_OBJS := $(GAME_SRCS:%.c=$(B)/game/%.o)
PORT_OBJS := $(PORT:%=$(B)/%.o) $(OS:%=$(B)/%.o)

all: $(B)/OutRunners

tests: $(B)/video_test $(B)/OutRunnersHeadless

$(B)/game/%.o: $(GAME)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS_GAME) -c $< -o $@

$(PORT:%=$(B)/%.o): $(B)/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS_GAME) -c $< -o $@

$(OS:%=$(B)/%.o): $(B)/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS_OS) -c $< -o $@

$(B)/OutRunners: $(GAME_OBJS) $(PORT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ -lm
	m68k-amigaos-strip $@

$(B)/video_test: test/video_test.c test/reference_video.c src/video_fast.c
	$(CC) $(CFLAGS_GAME) $(LDFLAGS) -DVIDEO_C='"$(abspath $(GAME))/runtime/src/video.c"' -o $@ $^ -lm

# (the game's own renderer, and the sound's hashes left in: what the PC's headless run writes)
$(B)/headless/%.o: $(GAME)/%.c
	@mkdir -p $(@D)
	$(CC) $(filter-out -DORUNNERS_AMIGA,$(CFLAGS_GAME)) -c $< -o $@

HEADLESS_SWAPS := $(B)/game/runtime/src/sound_layer.o
$(B)/OutRunnersHeadless: $(filter-out $(HEADLESS_SWAPS),$(GAME_OBJS)) $(B)/os_tasks.o $(B)/dips.o \
        $(B)/headless/runtime/src/sound_layer.o $(B)/headless/runtime/src/video.o $(B)/headless/ports/headless/main.o
	$(CC) $(LDFLAGS) -o $@ $^ -lm

HOSTCC   ?= gcc
HOSTFLAGS := -O2 -std=gnu11 -fno-strict-aliasing -I$(GAME)/runtime/include -Isrc

# (sampler_original.c: the sampler before the patch, left there by build.sh)
check:
	@mkdir -p $(B)/check
	$(HOSTCC) $(HOSTFLAGS) -DVIDEO_C='"$(abspath $(GAME))/runtime/src/video.c"' -o $(B)/check/video_test \
	    test/video_test.c test/reference_video.c src/video_fast.c -lm
	$(HOSTCC) $(HOSTFLAGS) -DSAMPLER_ORIGINAL='"$(abspath $(B))/sampler_original.c"' -o $(B)/check/sampler_test \
	    test/sampler_test.c $(GAME)/runtime/src/sampler.c -lm
	$(B)/check/video_test 500
	$(B)/check/sampler_test

# The whole port on this computer, with test/os_pc.c in AmigaOS' place: keys from a script, pictures into files
PC_FLAGS := -O2 -g -w -Werror=implicit-function-declaration -std=gnu11 -fno-strict-aliasing -DORUNNERS_AMIGA -I$(GAME)/runtime/include -Isrc -Itest \
            -I$(GAME)/src -I$(GAME)/src/sound $(PC_EXTRA)
PC_OBJS  := $(GAME_SRCS:%.c=$(B)/pc/%.o) $(B)/pc/runtime/src/tasks.o $(PORT:%=$(B)/pc/%.o) $(B)/pc/os_pc.o $(B)/pc/autopilot.o

pc: $(B)/OutRunnersPC

$(B)/pc/%.o: $(GAME)/%.c
	@mkdir -p $(@D)
	$(HOSTCC) $(PC_FLAGS) -c $< -o $@

$(PORT:%=$(B)/pc/%.o): $(B)/pc/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(PC_FLAGS) -c $< -o $@

$(B)/pc/os_pc.o $(B)/pc/autopilot.o: $(B)/pc/%.o: test/%.c $(wildcard src/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(PC_FLAGS) -c $< -o $@

$(B)/OutRunnersPC: $(PC_OBJS)
	$(HOSTCC) $(PC_EXTRA) -o $@ $^ -lm

clean:
	rm -rf $(B)/check $(B)/pc $(B)/OutRunnersPC $(B)/game $(B)/headless $(B)/*.o $(B)/OutRunners $(B)/OutRunnersHeadless $(B)/video_test

.PHONY: all tests check pc clean
