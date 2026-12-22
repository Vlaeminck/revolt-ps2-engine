#include "formats/rv_formats.h"
#include <string.h>

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int32_t rd_i32(const uint8_t *p) {
    return (int32_t)rd_u32(p);
}

bool rv_parse_bmp24_to_rgba(const uint8_t *data, size_t size, rv_arena_t *arena, rv_tex_t *out) {
    if (!data || !arena || !out || size < 54u) return false;
    if (data[0] != 'B' || data[1] != 'M') return false;

    uint32_t pixel_off = rd_u32(data + 10);
    int32_t  w         = rd_i32(data + 18);
    int32_t  h_signed  = rd_i32(data + 22);
    uint16_t bpp       = rd_u16(data + 28);
    uint32_t comp      = rd_u32(data + 30);

    bool top_down = (h_signed < 0);
    int32_t h = top_down ? -h_signed : h_signed;

    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || bpp != 24u || comp != 0u) {
        return false;
    }

    size_t row_stride = (((size_t)w * 3u) + 3u) & ~3u;
    if ((size_t)pixel_off + row_stride * (size_t)h > size) {
        return false;
    }

    uint8_t *rgba = (uint8_t *)rv_arena_alloc_aligned(arena, (size_t)w * (size_t)h * 4u, 64);
    if (!rgba) return false;

    uint8_t has_ck = 0;
    for (int32_t y = 0; y < h; ++y) {
        int32_t src_y = top_down ? y : (h - 1 - y);
        const uint8_t *src = data + pixel_off + (size_t)src_y * row_stride;
        uint8_t *dst = rgba + (size_t)y * (size_t)w * 4u;
        for (int32_t x = 0; x < w; ++x) {
            uint8_t b = src[x * 3 + 0];
            uint8_t g = src[x * 3 + 1];
            uint8_t r = src[x * 3 + 2];
            uint8_t a = 255u;
            if (r == 0u && g == 0u && b == 0u) {
                a = 0u;
                has_ck = 1;
            }
            dst[x * 4 + 0] = r;
            dst[x * 4 + 1] = g;
            dst[x * 4 + 2] = b;
            dst[x * 4 + 3] = a;
        }
    }

    memset(out, 0, sizeof(*out));
    out->width        = (uint16_t)w;
    out->height       = (uint16_t)h;
    out->is_indexed   = 0;
    out->has_colorkey = has_ck;
    out->pixels       = rgba;
    out->clut         = NULL;
    return true;
}

/*
 * .r2t (Re-Volt PS2 Texture) binary format:
 *   offset 0:  uint32 magic = "R2T1" (0x31543252)
 *   offset 4:  uint16 width
 *   offset 6:  uint16 height
 *   offset 8:  uint8  flags (bit 0: has_colorkey, bit 1: clut_csm1_swizzled)
 *   offset 9:  uint8  reserved[7]
 *   offset 16: uint32 clut[256] (1024 bytes, RGBA32 with GS alpha 0..128)
 *   offset 1040: uint8 pixels[width * height] (8-bit PSMT8 indices)
 */
bool rv_parse_r2t(const uint8_t *data, size_t size, rv_arena_t *arena, rv_tex_t *out) {
    if (!data || !arena || !out || size < 16u + 1024u) return false;
    if (rd_u32(data + 0) != RV_R2T_MAGIC) return false;

    uint16_t w = rd_u16(data + 4);
    uint16_t h = rd_u16(data + 6);
    uint8_t  flags = data[8];
    if (w == 0 || h == 0 || w > 1024 || h > 1024) return false;

    size_t pix_bytes = (size_t)w * (size_t)h;
    if (16u + 1024u + pix_bytes > size) return false;

    uint32_t *clut = (uint32_t *)rv_arena_alloc_aligned(arena, 256u * sizeof(uint32_t), 64);
    uint8_t  *pix  = (uint8_t *)rv_arena_alloc_aligned(arena, pix_bytes, 64);
    if (!clut || !pix) return false;

    memcpy(clut, data + 16u, 1024u);
    memcpy(pix, data + 16u + 1024u, pix_bytes);

    memset(out, 0, sizeof(*out));
    out->width        = w;
    out->height       = h;
    out->is_indexed   = 1;
    out->has_colorkey = (flags & 1u) ? 1u : 0u;
    out->pixels       = pix;
    out->clut         = clut;
    return true;
}
