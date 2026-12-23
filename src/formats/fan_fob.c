#include "formats/rv_formats.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

static int16_t rd_i16(const uint8_t *p) {
    uint16_t v = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
    return (int16_t)v;
}

static int32_t rd_i32(const uint8_t *p) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)v;
}

static float rd_f32(const uint8_t *p) {
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

/*
 * Clean-room parser for Re-Volt .fan (AI Racing Nodes):
 *   Header:  int16 count, int16 start_node (4 bytes)
 *   Body:    count * 76 bytes per node:
 *            +0  int32 priority
 *            +4  float start_dist
 *            +8  float racing_line (0..1 from red_pos -> green_pos)
 *            +12 float overtake_line
 *            +16 int32 flags
 *            +20 int32 overtake_speed
 *            +24 int32 racing_speed
 *            +28 int32 prev_link[2]
 *            +36 int32 next_link[2]
 *            +44 int32 red_speed
 *            +48 float red_pos[3]
 *            +60 int32 green_speed
 *            +64 float green_pos[3]
 *   Footer:  optional 8 bytes (int32 flags, float total_track_dist)
 */
bool rv_parse_fan(const uint8_t *data, size_t size, rv_arena_t *arena, rv_fan_t *out) {
    if (!data || !arena || !out || size < 4) return false;
    memset(out, 0, sizeof(*out));

    int16_t count      = rd_i16(data + 0);
    int16_t start_node = rd_i16(data + 2);
    if (count < 0 || count > 2048) return false;
    if (count == 0) return true;
    size_t body_end = 4u + (size_t)count * 76u;
    if (body_end > size) return false;

    rv_fan_node_t *nodes = (rv_fan_node_t *)rv_arena_alloc_aligned(arena, (size_t)count * sizeof(rv_fan_node_t), 16);
    if (!nodes) return false;

    for (int16_t i = 0; i < count; ++i) {
        const uint8_t *p = data + 4u + (size_t)i * 76u;
        rv_fan_node_t *n = &nodes[i];
        /* Verified exact Re-Volt .fan 76-byte layout:
         * +0 prio/flags, +4 racing_line (0..1), +8 start_dist (remaining to finish), +12 overtake_line */
        n->priority      = rd_i32(p + 0);
        n->racing_line   = RV_CLAMP(rd_f32(p + 4), 0.10f, 0.90f);
        n->start_dist    = rd_f32(p + 8);
        n->overtake_line = RV_CLAMP(rd_f32(p + 12), 0.10f, 0.90f);
        n->flags         = rd_i32(p + 16);
        n->racing_speed  = rd_i32(p + 24);
        n->prev_link[0]  = rd_i32(p + 28);
        n->prev_link[1]  = rd_i32(p + 32);
        n->next_link[0]  = rd_i32(p + 36);
        n->next_link[1]  = rd_i32(p + 40);
        n->red_pos       = rv_v3(rd_f32(p + 48), rd_f32(p + 52), rd_f32(p + 56));
        n->green_pos     = rv_v3(rd_f32(p + 64), rd_f32(p + 68), rd_f32(p + 72));
        n->center_pos    = rv_v3_lerp(n->red_pos, n->green_pos, n->racing_line);
        n->width         = rv_v3_len(rv_v3_sub(n->green_pos, n->red_pos));
    }

    out->count      = count;
    out->start_node = (start_node >= 0 && start_node < count) ? start_node : 0;
    out->nodes      = nodes;
    out->total_dist = (body_end + 8u <= size) ? rd_f32(data + body_end + 4u) : 0.0f;
    return true;
}

/*
 * Clean-room parser for Re-Volt .fob (Track Objects & Pickups):
 *   Header:  int32 count (4 bytes)
 *   Body:    count * 56 bytes per object:
 *            +0  int32 object_id (30 = Pickup lightning bolt!)
 *            +4  int32 flags[4]
 *            +20 float pos[3]
 *            +32 float dir_up[3]
 *            +44 float dir_fwd[3]
 */
bool rv_parse_fob(const uint8_t *data, size_t size, rv_arena_t *arena, rv_fob_t *out) {
    if (!data || !arena || !out || size < 4) return false;
    memset(out, 0, sizeof(*out));

    int32_t count = rd_i32(data + 0);
    if (count < 0 || count > 2048) return false;
    if (count == 0) return true;
    if (4u + (size_t)count * 56u > size) return false;

    rv_fob_item_t *items = (rv_fob_item_t *)rv_arena_alloc_aligned(arena, (size_t)count * sizeof(rv_fob_item_t), 16);
    if (!items) return false;

    int32_t pickups = 0;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t *p = data + 4u + (size_t)i * 56u;
        rv_fob_item_t *it = &items[i];
        it->object_id = rd_i32(p + 0);
        it->flags[0]  = rd_i32(p + 4);
        it->flags[1]  = rd_i32(p + 8);
        it->flags[2]  = rd_i32(p + 12);
        it->flags[3]  = rd_i32(p + 16);
        it->pos       = rv_v3(rd_f32(p + 20), rd_f32(p + 24), rd_f32(p + 28));
        it->dir_up    = rv_v3(rd_f32(p + 32), rd_f32(p + 36), rd_f32(p + 40));
        it->dir_fwd   = rv_v3(rd_f32(p + 44), rd_f32(p + 48), rd_f32(p + 52));
        if (it->object_id == RV_FOB_PICKUP) pickups++;
    }

    out->count        = count;
    out->items        = items;
    out->pickup_count = pickups;
    return true;
}
