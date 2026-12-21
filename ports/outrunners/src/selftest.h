#ifndef OUTRUNNERS_SELFTEST_H
#define OUTRUNNERS_SELFTEST_H

#include <stdbool.h>
#include <stdint.h>

struct os_display;

/* A made-up scene through the port's renderer, screen, sampler and AHI, with no game data: OutRunners TEST */
void selftest_run(const struct os_display *display, bool sound, bool both, uint32_t seconds);

#endif
