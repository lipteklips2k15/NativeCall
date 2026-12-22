/* autopilot.c - for test/os_pc.c: keeps the left seat's car on the road, so that a race gets to its goal */
#include "game.h"

/* -1 left, 1 right, 0 straight on */
int autopilot_steer(void)
{
    static int before;
    const int off = (int16_t)game->races[0].state.road_x, wanted = off + 14 * (off - before);

    before = off;
    if (game->races[0].state.time_left && game->races[0].state.time_left < 900)
        game->races[0].state.time_left = 900;       /* (it is no great driver) */
    return wanted > 12 ? -1 : (wanted < -12 ? 1 : 0);
}

int autopilot_finished(void)
{
    return game->races[0].state.finished;
}

int autopilot_offset(void)
{
    return (int16_t)game->races[0].state.road_x;
}
