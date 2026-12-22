#include "formats/rv_formats.h"
#include "common/rv_math.h"
#include <ctype.h>
#include <math.h>
#include <string.h>

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int32_t rd_i32(const uint8_t *p) {
    return (int32_t)rd_u32(p);
}

static float rd_f32(const uint8_t *p) {
    uint32_t u = rd_u32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

bool rv_parse_fin(const uint8_t *data, size_t size, rv_arena_t *arena, rv_fin_t *out) {
    if (!data || !arena || !out || size < 4u) return false;
    memset(out, 0, sizeof(*out));

    int32_t count = rd_i32(data);
    if (count < 0 || count > 4096) return false;
    if (4u + (size_t)count * 72u > size) return false;

    if (count == 0) return true;

    rv_instance_t *items = (rv_instance_t *)rv_arena_calloc(arena, (size_t)count, sizeof(rv_instance_t));
    if (!items) return false;

    for (int32_t i = 0; i < count; ++i) {
        const uint8_t *ep = data + 4u + (size_t)i * 72u;
        rv_instance_t *it = &items[i];

        int n = 0;
        for (int c = 0; c < 9 && ep[c] != '\0'; ++c) {
            it->name[n++] = (char)toupper((unsigned char)ep[c]);
        }
        it->name[n] = '\0';
        it->rgb[0] = ep[9];
        it->rgb[1] = ep[10];
        it->rgb[2] = ep[11];
        it->flags  = ep[17];

        it->pos.x = rd_f32(ep + 24);
        it->pos.y = rd_f32(ep + 28);
        it->pos.z = rd_f32(ep + 32);
        for (int k = 0; k < 9; ++k) {
            it->rot[k] = rd_f32(ep + 36 + (size_t)k * 4u);
        }
        it->model_idx = -1;
        it->ncp_idx   = -1;
    }

    out->count = count;
    out->items = items;
    return true;
}

bool rv_parse_taz(const uint8_t *data, size_t size, rv_arena_t *arena, rv_taz_t *out) {
    if (!data || !arena || !out || size < 4u) return false;
    memset(out, 0, sizeof(*out));

    int32_t count = rd_i32(data);
    if (count < 0 || count > 1024) return false;
    if (4u + (size_t)count * 64u > size) return false;

    if (count == 0) return true;

    rv_taz_zone_t *zones = (rv_taz_zone_t *)rv_arena_calloc(arena, (size_t)count, sizeof(rv_taz_zone_t));
    if (!zones) return false;

    int32_t max_id = 0;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t *zp = data + 4u + (size_t)i * 64u;
        rv_taz_zone_t *z = &zones[i];
        z->id     = rd_i32(zp + 0);
        z->pos.x  = rd_f32(zp + 4);
        z->pos.y  = rd_f32(zp + 8);
        z->pos.z  = rd_f32(zp + 12);
        for (int k = 0; k < 9; ++k) {
            z->rot[k] = rd_f32(zp + 16 + (size_t)k * 4u);
        }
        z->size.x = fabsf(rd_f32(zp + 52));
        z->size.y = fabsf(rd_f32(zp + 56));
        z->size.z = fabsf(rd_f32(zp + 60));
        if (z->id > max_id) max_id = z->id;
    }

    out->count  = count;
    out->max_id = max_id;
    out->zones  = zones;
    return true;
}

int32_t rv_taz_find_zone(const rv_taz_t *taz, rv_vec3_t p) {
    if (!taz || !taz->zones || taz->count <= 0) return -1;

    for (int32_t i = 0; i < taz->count; ++i) {
        const rv_taz_zone_t *z = &taz->zones[i];
        float dx = p.x - z->pos.x;
        float dy = p.y - z->pos.y;
        float dz = p.z - z->pos.z;

        /* Project offset onto OBB local axes */
        float lx = dx * z->rot[0] + dy * z->rot[1] + dz * z->rot[2];
        float ly = dx * z->rot[3] + dy * z->rot[4] + dz * z->rot[5];
        float lz = dx * z->rot[6] + dy * z->rot[7] + dz * z->rot[8];

        if (fabsf(lx) <= z->size.x && fabsf(ly) <= z->size.y && fabsf(lz) <= z->size.z) {
            return z->id;
        }
    }
    return -1;
}
