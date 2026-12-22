#include "formats/rv_formats.h"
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

static int32_t rd_i32(const uint8_t *p) {
    return (int32_t)rd_u32(p);
}

static float rd_f32(const uint8_t *p) {
    uint32_t u = rd_u32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

/* Re-Volt vertex color is stored as 0xAARRGGBB (BGRA in little-endian memory).
 * Convert to our engine canonical RGBA8888 (R in low byte, A in high byte). */
static uint32_t rv_bgra_to_rgba(uint32_t bgra) {
    uint32_t b = (bgra) & 0xFFu;
    uint32_t g = (bgra >> 8) & 0xFFu;
    uint32_t r = (bgra >> 16) & 0xFFu;
    uint32_t a = (bgra >> 24) & 0xFFu;
    if (a == 0) a = 255u; /* Opaque default if alpha byte was zeroed */
    return r | (g << 8) | (b << 16) | (a << 24);
}

bool rv_parse_world(const uint8_t *data, size_t size, rv_arena_t *arena, rv_world_t *out) {
    if (!data || !arena || !out || size < 4u) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    size_t off = 0;
    int32_t mesh_count = rd_i32(data + off);
    off += 4;
    if (mesh_count <= 0 || mesh_count > 65536) {
        return false;
    }

    rv_mesh_t *meshes = (rv_mesh_t *)rv_arena_calloc(arena, (size_t)mesh_count, sizeof(rv_mesh_t));
    if (!meshes) {
        return false;
    }

    uint32_t total_polys = 0;
    uint32_t total_verts = 0;

    for (int32_t m = 0; m < mesh_count; ++m) {
        if (off + 44u > size) {
            return false;
        }
        rv_mesh_t *mesh = &meshes[m];
        mesh->bound_center.x = rd_f32(data + off + 0);
        mesh->bound_center.y = rd_f32(data + off + 4);
        mesh->bound_center.z = rd_f32(data + off + 8);
        mesh->bound_radius   = rd_f32(data + off + 12);
        for (int b = 0; b < 6; ++b) {
            mesh->bbox[b] = rd_f32(data + off + 16 + (size_t)b * 4u);
        }
        mesh->poly_count = rd_i16(data + off + 40);
        mesh->vert_count = rd_i16(data + off + 42);
        off += 44u;

        if (mesh->poly_count < 0 || mesh->vert_count < 0) {
            return false;
        }
        size_t need = (size_t)mesh->poly_count * 60u + (size_t)mesh->vert_count * 24u;
        if (off + need > size) {
            return false;
        }

        if (mesh->poly_count > 0) {
            mesh->polys = (rv_poly_t *)rv_arena_alloc(arena, (size_t)mesh->poly_count * sizeof(rv_poly_t));
            if (!mesh->polys) return false;
            for (int p = 0; p < mesh->poly_count; ++p) {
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
        }

        if (mesh->vert_count > 0) {
            mesh->verts = (rv_vert_t *)rv_arena_alloc(arena, (size_t)mesh->vert_count * sizeof(rv_vert_t));
            if (!mesh->verts) return false;
            for (int v = 0; v < mesh->vert_count; ++v) {
                const uint8_t *vp = data + off;
                rv_vert_t *vert = &mesh->verts[v];
                vert->pos.x    = rd_f32(vp + 0);
                vert->pos.y    = rd_f32(vp + 4);
                vert->pos.z    = rd_f32(vp + 8);
                vert->normal.x = rd_f32(vp + 12);
                vert->normal.y = rd_f32(vp + 16);
                vert->normal.z = rd_f32(vp + 20);
                off += 24u;
            }
        }

        total_polys += (uint32_t)mesh->poly_count;
        total_verts += (uint32_t)mesh->vert_count;
    }

    out->mesh_count  = mesh_count;
    out->meshes      = meshes;
    out->total_polys = total_polys;
    out->total_verts = total_verts;

    /* Optional BigCubes spatial hierarchy block */
    if (off + 4u <= size) {
        int32_t bc_count = rd_i32(data + off);
        off += 4u;
        if (bc_count > 0 && bc_count <= 16384) {
            rv_bigcube_t *bcs = (rv_bigcube_t *)rv_arena_calloc(arena, (size_t)bc_count, sizeof(rv_bigcube_t));
            if (!bcs) return false;
            bool ok = true;
            for (int32_t i = 0; i < bc_count; ++i) {
                if (off + 20u > size) { ok = false; break; }
                bcs[i].center.x   = rd_f32(data + off + 0);
                bcs[i].center.y   = rd_f32(data + off + 4);
                bcs[i].center.z   = rd_f32(data + off + 8);
                bcs[i].size       = rd_f32(data + off + 12);
                bcs[i].cube_count = rd_u32(data + off + 16);
                off += 20u;
                if (bcs[i].cube_count > (uint32_t)mesh_count ||
                    off + (size_t)bcs[i].cube_count * 4u > size) {
                    ok = false;
                    break;
                }
                if (bcs[i].cube_count > 0) {
                    bcs[i].cube_indices = (uint32_t *)rv_arena_alloc(arena, (size_t)bcs[i].cube_count * sizeof(uint32_t));
                    if (!bcs[i].cube_indices) return false;
                    for (uint32_t k = 0; k < bcs[i].cube_count; ++k) {
                        bcs[i].cube_indices[k] = rd_u32(data + off);
                        off += 4u;
                    }
                }
            }
            if (ok) {
                out->bigcube_count = bc_count;
                out->bigcubes      = bcs;
            }
        }
    }

    return true;
}
