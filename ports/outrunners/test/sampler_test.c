/*
    sampler_test.c - the patched sampler_render (a voice at a time) against the original's (every voice for
    each sample): random notes, every sample compared. SAMPLER_ORIGINAL is sampler.c before the patch.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define sampler_render old_render
#define sampler_set_side old_side
#define sampler_set_pitch old_pitch
#define sampler_set_sample old_sample
#define sampler_swap_sample old_swap
#define sampler_glide_level old_glide
#define sampler_set_level old_level
#define sampler_vibrato old_vibrato
#define sampler_tremolo old_tremolo
#define sampler_start old_start
#define sampler_stop old_stop
#include SAMPLER_ORIGINAL
#undef sampler_render
#undef sampler_set_side
#undef sampler_set_pitch
#undef sampler_set_sample
#undef sampler_swap_sample
#undef sampler_glide_level
#undef sampler_set_level
#undef sampler_vibrato
#undef sampler_tremolo
#undef sampler_start
#undef sampler_stop
void sampler_render(int32_t *samples, size_t count);
void sampler_set_side(unsigned voice, sampler_side side);
void sampler_set_pitch(unsigned voice, uint16_t pitch);
void sampler_set_sample(unsigned voice, const sampler_sample *sample);
void sampler_glide_level(unsigned voice, uint8_t level);
void sampler_set_level(unsigned voice, uint8_t level);
void sampler_vibrato(unsigned voice, uint8_t speed_and_depth);
void sampler_tremolo(unsigned voice, uint8_t depth);
void sampler_start(unsigned voice);
void sampler_stop(unsigned voice);

#define BOTH(what, ...) (old_##what(__VA_ARGS__), new_##what(__VA_ARGS__))
#define new_side sampler_set_side
#define new_pitch sampler_set_pitch
#define new_sample sampler_set_sample
#define new_glide sampler_glide_level
#define new_level sampler_set_level
#define new_vibrato sampler_vibrato
#define new_tremolo sampler_tremolo
#define new_start sampler_start
#define new_stop sampler_stop

int main(void)
{
    static int8_t data[20000];
    static sampler_sample samples[64];
    static int32_t one[4000], other[4000];
    long different = 0, loud = 0, total = 0;

    srand(5);
    for (unsigned at = 0; at < sizeof(data); at++)
        data[at] = (int8_t)rand();
    for (int number = 0; number < 64; number++)
    {
        const uint32_t length = 20 + (uint32_t)rand() % 9000;

        samples[number] = (sampler_sample){ data + rand() % 9000, length, (uint32_t)rand() % length, rand() & 15,
            rand() & 15, rand() & 15, rand() & 15, rand() & 15, rand() & 15, rand() & 63, rand() & 7 };
    }
    for (int run = 0; run < 3000; run++)
    {
        const size_t count = 1 + (size_t)rand() % 900;

        for (int event = rand() % 6; event; event--)
        {
            const unsigned voice = (unsigned)rand() % 32;
            const int value = rand();

            switch (rand() % 9)
            {
                case 0: BOTH(side, voice, (sampler_side)(value % 3)); break;
                case 1: BOTH(pitch, voice, (uint16_t)value); break;
                case 2: BOTH(sample, voice, &samples[value & 63]); break;
                case 3: BOTH(glide, voice, value & 127); break;
                case 4: BOTH(level, voice, value & 31); break;
                case 5: BOTH(vibrato, voice, value & 63); break;
                case 6: BOTH(tremolo, voice, value & 7); break;
                case 7: BOTH(start, voice); break;
                default: BOTH(stop, voice); break;
            }
        }
        old_render(one, count);
        sampler_render(other, count);
        for (size_t at = 0; at < count * 2; at++)
        {
            different += one[at] != other[at];
            loud += one[at] != 0;
        }
        total += (long)count * 2;
    }
    printf("%ld samples (%ld not silent), %ld different\n", total, loud, different);
    return different ? 10 : 0;
}
