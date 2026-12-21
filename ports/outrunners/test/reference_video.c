/* The game's own video.c under other names, so that video_test.c can hold it beside video_fast.c */
#define s32_video_init_graphics reference_init_graphics
#define s32_video_init reference_init
#define s32_video_sprites reference_sprites
#define s32_video_draw_frame reference_draw_frame
#define s32_video_frame reference_frame
#define s32_video_frame_hash reference_frame_hash
#define s32_video_sprite_observer reference_sprite_observer
#define s32_video_sprite_pixel_color reference_sprite_pixel_color
#define s32_video_tile_observer reference_tile_observer
#define s32_video_tile_pen_color reference_tile_pen_color
#include VIDEO_C
