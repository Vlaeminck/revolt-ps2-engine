#include "formats/rv_formats.h"
#include "common/rv_math.h"
#include <string.h>

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t rd_i16(const uint8_t *p) {
    return (int16_t)rd_u16(p);
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static float rd_f32(const uint8_t *p) {
    uint32_t u = rd_u32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static uint32_t rv_bgra_to_rgba(uint32_t bgra) {
    uint32_t b = (bgra) & 0xFFu;
    uint32_t g = (bgra >> 8) & 0xFFu;
    uint32_t r = (bgra >> 16) & 0xFFu;
    uint32_t a = (bgra >> 24) & 0xFFu;
    if (a == 0) a = 255u;
    return r | (g << 8) | (b << 16) | (a << 24);
}

bool rv_parse_prm(const uint8_t *data, size_t size, rv_arena_t *arena, rv_prm_t *out) {
    if (!data || !arena || !out || size < 4u) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    /* Chunk 0 is always the highest-detail LOD mesh */
    int16_t poly_count = rd_i16(data + 0);
    int16_t vert_count = rd_i16(data + 2);
    if (poly_count <= 0 || vert_count <= 0) {
        return false;
    }

    size_t need = 4u + (size_t)poly_count * 60u + (size_t)vert_count * 24u;
    if (need > size) {
        return false;
    }

    rv_mesh_t *mesh = &out->mesh;
    mesh->poly_count = poly_count;
    mesh->vert_count = vert_count;
    mesh->polys = (rv_poly_t *)rv_arena_alloc(arena, (size_t)poly_count * sizeof(rv_poly_t));
    mesh->verts = (rv_vert_t *)rv_arena_alloc(arena, (size_t)vert_count * sizeof(rv_vert_t));
    if (!mesh->polys || !mesh->verts) {
        return false;
    }

    size_t off = 4u;
    for (int p = 0; p < poly_count; ++p) {
        const uint8_t *pp = data + off;
        rv_poly_t *poly = &mesh->polys[p];
        poly->type  = rd_i16(pp + 0);
        poly->tpage = rd_i16(pp + 2);
        for (int k = 0; k < 4; ++k) {
            poly->vi[k] = rd_u16(pp + 4 + (size_t)k * 2u);
        }
        for (int k = 0; k < 4; ++k) {
            poly->color[k] = rv_bgra_to_rgba(rd_u32(pp + 12 + (size_t)k * 4u));
        }
        for (int k = 0; k < 4; ++k) {
            poly->u[k] = rd_f32(pp + 28 + (size_t)k * 8u);
            poly->v[k] = rd_f32(pp + 32 + (size_t)k * 8u);
        }
        off += 60u;
    }

    float xmin =  1e30f, xmax = -1e30f;
    float ymin =  1e30f, ymax = -1e30f;
    float zmin =  1e30f, zmax = -1e30f;

    for (int v = 0; v < vert_count; ++v) {
        const uint8_t *vp = data + off;
        rv_vert_t *vert = &mesh->verts[v];
        vert->pos.x    = rd_f32(vp + 0);
        vert->pos.y    = rd_f32(vp + 4);
        vert->pos.z    = rd_f32(vp + 8);
        vert->normal.x = rd_f32(vp + 12);
        vert->normal.y = rd_f32(vp + 16);
        vert->normal.z = rd_f32(vp + 20);
        off += 24u;

        if (vert->pos.x < xmin) xmin = vert->pos.x;
        if (vert->pos.x > xmax) xmax = vert->pos.x;
        if (vert->pos.y < ymin) ymin = vert->pos.y;
        if (vert->pos.y > ymax) ymax = vert->pos.y;
        if (vert->pos.z < zmin) zmin = vert->pos.z;
        if (vert->pos.z > zmax) zmax = vert->pos.z;
    }

    mesh->bbox[0] = xmin; mesh->bbox[1] = xmax;
    mesh->bbox[2] = ymin; mesh->bbox[3] = ymax;
    mesh->bbox[4] = zmin; mesh->bbox[5] = zmax;
    mesh->bound_center = rv_v3(0.5f * (xmin + xmax), 0.5f * (ymin + ymax), 0.5f * (zmin + zmax));
    float max_r2 = 0.0f;
    for (int v = 0; v < vert_count; ++v) {
        rv_vec3_t d = rv_v3_sub(mesh->verts[v].pos, mesh->bound_center);
        float r2 = rv_v3_len_sq(d);
        if (r2 > max_r2) max_r2 = r2;
    }
    mesh->bound_radius = sqrtf(max_r2);
    return true;
}
