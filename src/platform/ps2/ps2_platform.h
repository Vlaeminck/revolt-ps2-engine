#ifndef RV_PS2_PLATFORM_H
#define RV_PS2_PLATFORM_H

#include <gsKit.h>
#include <dmaKit.h>

/* Internal accessor for PS2 renderer / VRAM manager */
GSGLOBAL *ps2_get_gs_global(void);

/* Convert RGBA8888 (alpha 0..255) to GS RGBAQ (alpha 0..128) */
static inline u64 ps2_rgba_to_gs(uint32_t rgba) {
    u8 r = (u8)(rgba & 0xFFu);
    u8 g = (u8)((rgba >> 8) & 0xFFu);
    u8 b = (u8)((rgba >> 16) & 0xFFu);
    u8 a = (u8)((rgba >> 24) & 0xFFu);
    u8 ags = (u8)(((u32)a + 1u) >> 1);
    return GS_SETREG_RGBAQ(r, g, b, ags, 0x00);
}

#endif /* RV_PS2_PLATFORM_H */
