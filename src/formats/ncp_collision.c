#include "formats/rv_formats.h"
#include <string.h>
#include <math.h>

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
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

bool rv_parse_ncp(const uint8_t *data, size_t size, rv_arena_t *arena, rv_ncp_t *out) {
    if (!data || !arena || !out || size < 2u) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    size_t off = 0;
    uint16_t poly_count = rd_u16(data + off);
    off += 2u;

    size_t polys_bytes = (size_t)poly_count * 112u;
    if (off + polys_bytes > size) {
        return false;
    }

    if (poly_count > 0) {
        out->polys = (rv_ncp_poly_t *)rv_arena_alloc(arena, (size_t)poly_count * sizeof(rv_ncp_poly_t));
        if (!out->polys) return false;
    }
    out->poly_count = poly_count;

    float xmin =  1e30f, xmax = -1e30f;
    float ymin =  1e30f, ymax = -1e30f;
    float zmin =  1e30f, zmax = -1e30f;

    for (uint16_t i = 0; i < poly_count; ++i) {
        const uint8_t *pp = data + off;
        rv_ncp_poly_t *p = &out->polys[i];
        p->type     = rd_u32(pp + 0);
        p->material = rd_u32(pp + 4);
        for (int pl = 0; pl < 5; ++pl) {
            size_t po = 8u + (size_t)pl * 16u;
            p->planes[pl].nx = rd_f32(pp + po + 0);
            p->planes[pl].ny = rd_f32(pp + po + 4);
            p->planes[pl].nz = rd_f32(pp + po + 8);
            p->planes[pl].d  = rd_f32(pp + po + 12);
        }
        for (int b = 0; b < 6; ++b) {
            p->bbox[b] = rd_f32(pp + 88u + (size_t)b * 4u);
        }
        if (p->bbox[0] < xmin) xmin = p->bbox[0];
        if (p->bbox[1] > xmax) xmax = p->bbox[1];
        if (p->bbox[2] < ymin) ymin = p->bbox[2];
        if (p->bbox[3] > ymax) ymax = p->bbox[3];
        if (p->bbox[4] < zmin) zmin = p->bbox[4];
        if (p->bbox[5] > zmax) zmax = p->bbox[5];
        off += 112u;
    }

    if (poly_count > 0) {
        out->total_bbox[0] = xmin; out->total_bbox[1] = xmax;
        out->total_bbox[2] = ymin; out->total_bbox[3] = ymax;
        out->total_bbox[4] = zmin; out->total_bbox[5] = zmax;
        float mx = RV_MAX(fabsf(xmin), fabsf(xmax));
        float my = RV_MAX(fabsf(ymin), fabsf(ymax));
        float mz = RV_MAX(fabsf(zmin), fabsf(zmax));
        out->bound_radius = sqrtf(mx * mx + my * my + mz * mz);
    }

    /* Optional spatial lookup grid (present on all track .ncp files) */
    if (off + 20u <= size) {
        float xs = rd_f32(data + off + 0);
        float zs = rd_f32(data + off + 4);
        float nx_f = rd_f32(data + off + 8);
        float nz_f = rd_f32(data + off + 12);
        float cell_sz = rd_f32(data + off + 16);
        off += 20u;

        int32_t nx = (int32_t)nx_f;
        int32_t nz = (int32_t)nz_f;
        if (nx > 0 && nz > 0 && nx <= 1024 && nz <= 1024 && cell_sz > 1.0f) {
            size_t total_cells = (size_t)nx * (size_t)nz;
            rv_ncp_cell_t *cells = (rv_ncp_cell_t *)rv_arena_calloc(arena, total_cells, sizeof(rv_ncp_cell_t));
            if (!cells) return false;

            /* First pass: verify bounds and count total indices */
            size_t scan_off = off;
            size_t total_indices = 0;
            bool grid_ok = true;
            for (size_t c = 0; c < total_cells; ++c) {
                if (scan_off + 4u > size) { grid_ok = false; break; }
                uint32_t cnt = rd_u32(data + scan_off);
                scan_off += 4u;
                if (cnt > (uint32_t)poly_count || scan_off + (size_t)cnt * 4u > size) {
                    grid_ok = false;
                    break;
                }
                total_indices += cnt;
                scan_off += (size_t)cnt * 4u;
            }

            if (grid_ok) {
                uint32_t *pool = NULL;
                if (total_indices > 0) {
                    pool = (uint32_t *)rv_arena_alloc(arena, total_indices * sizeof(uint32_t));
                    if (!pool) return false;
                }
                size_t pool_pos = 0;
                for (size_t c = 0; c < total_cells; ++c) {
                    uint32_t cnt = rd_u32(data + off);
                    off += 4u;
                    cells[c].count = cnt;
                    cells[c].indices = cnt ? (pool + pool_pos) : NULL;
                    for (uint32_t k = 0; k < cnt; ++k) {
                        uint32_t idx = rd_u32(data + off);
                        off += 4u;
                        if (idx >= (uint32_t)poly_count) idx = 0;
                        pool[pool_pos++] = idx;
                    }
                }
                out->has_grid       = true;
                out->grid_x_start   = xs;
                out->grid_z_start   = zs;
                out->grid_x_size    = nx;
                out->grid_z_size    = nz;
                out->grid_cell_size = cell_sz;
                out->cells          = cells;
            }
        }
    }

    return true;
}

const rv_ncp_cell_t *rv_ncp_get_cell(const rv_ncp_t *ncp, float x, float z) {
    if (!ncp || !ncp->has_grid || !ncp->cells) {
        return NULL;
    }
    int32_t ix = (int32_t)floorf((x - ncp->grid_x_start) / ncp->grid_cell_size);
    int32_t iz = (int32_t)floorf((z - ncp->grid_z_start) / ncp->grid_cell_size);
    if (ix < 0 || ix >= ncp->grid_x_size || iz < 0 || iz >= ncp->grid_z_size) {
        return NULL;
    }
    return &ncp->cells[(size_t)iz * (size_t)ncp->grid_x_size + (size_t)ix];
}
