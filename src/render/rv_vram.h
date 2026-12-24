#ifndef RV_VRAM_H
#define RV_VRAM_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"

/*
 * Dynamic GS VRAM LRU Texture Cache (v0.6 — AAA PS2 Streaming Architecture):
 *   Logical texture IDs (0..31) live in 32 MB EE RAM:
 *     0..9   : Track pages (TEX_A..J, 256x256 PSMT8)
 *     10..15 : 6-sided Skybox faces (SKY_FT..BT, 128x128 PSMT8)
 *     16..23 : Up to 8 distinct RC cars (256x256 PSMT8)
 *
 *   Physical GS VRAM Pool (FIXED 848 KB -> total GS VRAM = 3088 / 4096 KB, >1 MB FREE!):
 *     12 reusable 256x256 PSMT8+CLUT slots (780 KB) for visible track pages & cars
 *      4 reusable 128x128 PSMT8+CLUT slots ( 68 KB) for visible skybox faces
 *
 *   On cache HIT  -> 0 bytes DMA, instant draw.
 *   On cache MISS -> evicts Least Recently Used (unseen) slot and streams via
 *                    gsKit_texture_send_inline() directly in the GIF DMA packet chain!
 */
#define RV_MAX_TPAGES       32
#define RV_TPAGE_SKY_FT     10
#define RV_TPAGE_SKY_BK     11
#define RV_TPAGE_SKY_LT     12
#define RV_TPAGE_SKY_RT     13
#define RV_TPAGE_SKY_TP     14
#define RV_TPAGE_SKY_BT     15
#define RV_TPAGE_CAR_BASE   16
#define RV_TPAGE_CAR        16 /* Alias for Player car (racer 0) */
#define RV_TPAGE_FX1        24 /* gfx/Fxpage1.BMP (explosions, lock-on reticle, shockwave orb) */
#define RV_TPAGE_FX2        25 /* gfx/Fxpage2.BMP (official HUD pickup frame + all 11 icons!) */
#define RV_TPAGE_ENV        26 /* gfx/Envroll.bmp (skin-tight glossy power-up aura reflection!) */

#define RV_VRAM_POOL_256    22 /* 22x65KB = 1430KB -> 10 track + 8 cars + 2 FX = 0 thrashing! */
#define RV_VRAM_POOL_128    4  /*  4x17KB =   68KB -> total GS VRAM = 3738/4096KB (358KB FREE!) */

typedef struct {
    uint32_t pool_slots_256;
    uint32_t pool_slots_128;
    uint32_t resident_256;
    uint32_t resident_128;
    uint32_t registered_count;
    uint32_t frame_hits;
    uint32_t frame_misses;
    uint32_t frame_evictions;
    uint32_t frame_dma_bytes;
} rv_vram_stats_t;

void   rv_vram_init(void);
void   rv_vram_reset(void);
void   rv_vram_begin_frame(void);

/* Register a parsed .r2t texture in EE RAM for on-demand LRU streaming into GS VRAM. */
bool   rv_vram_register_tex(int logical_id, const rv_tex_t *tex);
bool   rv_vram_slot_valid(int logical_id);

/* Portable LRU acquire (updates hit/miss/eviction & returns physical slot index >= 0, or -1). */
int    rv_vram_acquire_slot(int logical_id);

/* Telemetry for hardware profiler HUD */
uint32_t rv_vram_used_bytes(void);
uint32_t rv_vram_tex_bytes(void);
uint32_t rv_vram_total_bytes(void);
const rv_vram_stats_t *rv_vram_get_stats(void);

#ifdef _EE
#include <gsKit.h>
/* Acquire resident GSTEXTURE; on cache miss evicts LRU and emits gsKit_texture_send_inline(). */
GSTEXTURE *rv_vram_acquire_gs_tex(int logical_id);
#endif

#endif /* RV_VRAM_H */
