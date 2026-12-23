#ifndef RV_PLATFORM_H
#define RV_PLATFORM_H

#include "common/rv_types.h"
#include "common/rv_arena.h"

/* DualShock 2 button bitmask (platform-independent) */
enum {
    RV_BTN_UP       = (1u << 0),
    RV_BTN_DOWN     = (1u << 1),
    RV_BTN_LEFT     = (1u << 2),
    RV_BTN_RIGHT    = (1u << 3),
    RV_BTN_CROSS    = (1u << 4),
    RV_BTN_CIRCLE   = (1u << 5),
    RV_BTN_SQUARE   = (1u << 6),
    RV_BTN_TRIANGLE = (1u << 7),
    RV_BTN_L1       = (1u << 8),
    RV_BTN_R1       = (1u << 9),
    RV_BTN_L2       = (1u << 10),
    RV_BTN_R2       = (1u << 11),
    RV_BTN_START    = (1u << 12),
    RV_BTN_SELECT   = (1u << 13)
};

typedef struct {
    uint32_t buttons;   /* Currently held RV_BTN_* */
    uint32_t pressed;   /* Newly pressed this frame */
    float    lx, ly;    /* Left stick  [-1.0f .. +1.0f] */
    float    rx, ry;    /* Right stick [-1.0f .. +1.0f] */
    bool     connected;
    bool     analog;
} rv_pad_state_t;

/* Pack RGBA8888 (alpha 0..255; PS2 backend scales alpha to GS 0..128) */
RV_INLINE uint32_t rv_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

bool     plat_init(void);
void     plat_shutdown(void);

int      plat_screen_width(void);
int      plat_screen_height(void);

void     plat_begin_frame(uint32_t clear_rgba);
void     plat_end_frame(void);

uint64_t plat_get_time_us(void);
float    plat_get_fps(void);
float    plat_get_dt(void);

/* Real PS2 hardware telemetry from ps2_platform.c (GIF DMA queue & GS/VSync timings) */
void     plat_get_gif_queue_usage(uint32_t *out_used, uint32_t *out_total);
void     plat_get_gs_timings_ms(float *out_exec_ms, float *out_vsync_ms);

void     plat_pad_poll(rv_pad_state_t *out);

/* Read entire file into arena (NULL-terminated +1 byte for safe text parsing).
 * Path uses forward slashes relative to disc root, e.g. "TEST.TXT" or "LEVELS/NHOOD1/NHOOD1.W". */
uint8_t *plat_vfs_read_file(const char *rel_path, rv_arena_t *arena, size_t *out_size);
bool     plat_vfs_exists(const char *rel_path);

/* 2D UI primitives & crisp built-in 8x8 bitmap font (always drawn on top, Z-test off) */
void     plat_draw_rect(float x, float y, float w, float h, uint32_t rgba);
void     plat_draw_text(float x, float y, float scale, uint32_t rgba, const char *fmt, ...);

/* 3D untextured Gouraud triangle (screen-space projected coords + 24-bit GS Z [1..0xFFFFFF]) */
void     plat_draw_tri_gouraud_3d(float x1, float y1, int iz1, uint32_t c1,
                                  float x2, float y2, int iz2, uint32_t c2,
                                  float x3, float y3, int iz3, uint32_t c3);

/* Depth test toggle */
void     plat_set_ztest(bool enable);

#endif /* RV_PLATFORM_H */
