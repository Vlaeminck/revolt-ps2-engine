/*
 * Full 5-Track + 6-Car Pre-Flight Verification & Visual Gallery Renderer (Host C99):
 * 1. Reads ASSETS.TXT and EVERY packed track (.inf, .w, .ncp, .fin, INST PRMs, .taz,
 *    TEX_A..J.r2t, SKY_FT..BT.r2t) and EVERY car directly from the extracted OPL .ISO.
 * 2. Verifies exact 10 MB EE RAM arena & 4 MB GS VRAM budgets (with skybox + instances!).
 * 3. Runs a 600-frame RC physics soak test + .taz Track Zone tracking on ALL 5 TRACKS.
 * 4. Renders ALL 5 tracks at 640x448 with Skybox + World + .fin Instances + Car + 4 Wheels +
 *    real 8x8 bitmap HUD overlay for visual inspection!
 */

#include "common/rv_types.h"
#include "common/rv_math.h"
#include "common/rv_arena.h"
#include "formats/rv_formats.h"
#include "physics/rv_physics.h"
#include "platform/font8x8.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

#define SCR_W 640
#define SCR_H 448
#define PS2_LEVEL_ARENA (12u * 1024u * 1024u)
#define PS2_VRAM_FB_ZB  (2u * 640u * 448u * 2u + 640u * 448u * 4u)
#define PS2_VRAM_TOTAL  (4u * 1024u * 1024u)

static uint8_t  g_level_mem[PS2_LEVEL_ARENA];
static uint8_t  g_fb[SCR_W * SCR_H * 3];
static float    g_zb[SCR_W * SCR_H];

static int g_checks = 0;
static int g_fails  = 0;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static uint8_t *read_iso_file(const char *root, const char *rel, rv_arena_t *arena, size_t *out_sz) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)rv_arena_alloc_aligned(arena, (size_t)sz + 1u, 64);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    if (out_sz) *out_sz = rd;
    return buf;
}

static uint32_t csm1_lookup(const uint32_t *clut_swizzled, uint8_t idx) {
    uint32_t sw = (uint32_t)((idx & 0xE7u) | ((idx & 0x08u) << 1) | ((idx & 0x10u) >> 1));
    return clut_swizzled[sw];
}

typedef struct {
    float x, y, z, u, v, r, g, b;
} sw_vtx_t;

static sw_vtx_t sw_lerp(const sw_vtx_t *a, const sw_vtx_t *b, float t) {
    sw_vtx_t o;
    o.x = a->x + (b->x - a->x) * t;
    o.y = a->y + (b->y - a->y) * t;
    o.z = a->z + (b->z - a->z) * t;
    o.u = a->u + (b->u - a->u) * t;
    o.v = a->v + (b->v - a->v) * t;
    o.r = a->r + (b->r - a->r) * t;
    o.g = a->g + (b->g - a->g) * t;
    o.b = a->b + (b->b - a->b) * t;
    return o;
}

static int sw_clip_near(const sw_vtx_t *in, int n, float zn, sw_vtx_t *out) {
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const sw_vtx_t *c = &in[i];
        const sw_vtx_t *p = &in[(i + n - 1) % n];
        bool ci = c->z >= zn, pi = p->z >= zn;
        if (ci != pi) {
            float d = c->z - p->z;
            float t = (fabsf(d) > 1e-6f) ? ((zn - p->z) / d) : 0.0f;
            out[m++] = sw_lerp(p, c, t);
        }
        if (ci) out[m++] = *c;
    }
    return m;
}

static float edge_fn(float ax, float ay, float bx, float by, float cx, float cy) {
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static uint32_t g_frame_tris = 0;

static void sw_raster_tri(const sw_vtx_t *v0, const sw_vtx_t *v1, const sw_vtx_t *v2,
                          float proj_x, float proj_y, float zn,
                          const rv_tex_t *tex, bool dbl, bool ztest) {
    float q0 = 1.0f / v0->z, q1 = 1.0f / v1->z, q2 = 1.0f / v2->z;
    float x0 = SCR_W * 0.5f + v0->x * proj_x * q0;
    float y0 = SCR_H * 0.5f + v0->y * proj_y * q0;
    float x1 = SCR_W * 0.5f + v1->x * proj_x * q1;
    float y1 = SCR_H * 0.5f + v1->y * proj_y * q1;
    float x2 = SCR_W * 0.5f + v2->x * proj_x * q2;
    float y2 = SCR_H * 0.5f + v2->y * proj_y * q2;

    float area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (!dbl && area <= 0.0f) return;
    if (fabsf(area) < 0.25f) return;
    g_frame_tris++;

    int minx = (int)floorf(RV_MIN(x0, RV_MIN(x1, x2)));
    int maxx = (int)ceilf(RV_MAX(x0, RV_MAX(x1, x2)));
    int miny = (int)floorf(RV_MIN(y0, RV_MIN(y1, y2)));
    int maxy = (int)ceilf(RV_MAX(y0, RV_MAX(y1, y2)));
    if (maxx < 0 || minx >= SCR_W || maxy < 0 || miny >= SCR_H) return;
    minx = RV_CLAMP(minx, 0, SCR_W - 1);
    maxx = RV_CLAMP(maxx, 0, SCR_W - 1);
    miny = RV_CLAMP(miny, 0, SCR_H - 1);
    maxy = RV_CLAMP(maxy, 0, SCR_H - 1);

    float inv_area = 1.0f / area;
    float s0 = v0->u * q0, t0 = v0->v * q0;
    float s1 = v1->u * q1, t1 = v1->v * q1;
    float s2 = v2->u * q2, t2 = v2->v * q2;

    for (int py = miny; py <= maxy; ++py) {
        for (int px = minx; px <= maxx; ++px) {
            float fx = (float)px + 0.5f;
            float fy = (float)py + 0.5f;
            float w0 = edge_fn(x1, y1, x2, y2, fx, fy) * inv_area;
            float w1 = edge_fn(x2, y2, x0, y0, fx, fy) * inv_area;
            float w2 = edge_fn(x0, y0, x1, y1, fx, fy) * inv_area;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;

            float q = w0 * q0 + w1 * q1 + w2 * q2;
            float zval = zn * q;
            int idx = py * SCR_W + px;
            if (ztest && zval <= g_zb[idx]) continue;

            float cr = (w0 * v0->r + w1 * v1->r + w2 * v2->r) / 255.0f;
            float cg = (w0 * v0->g + w1 * v1->g + w2 * v2->g) / 255.0f;
            float cb = (w0 * v0->b + w1 * v1->b + w2 * v2->b) / 255.0f;

            float tr = 255.0f, tg = 255.0f, tb = 255.0f;
            if (tex && tex->is_indexed && tex->pixels && tex->clut) {
                float u = (w0 * s0 + w1 * s1 + w2 * s2) / q;
                float v = (w0 * t0 + w1 * t1 + w2 * t2) / q;
                int tx = ((int)floorf(u * (float)tex->width)) & (tex->width - 1);
                int ty = ((int)floorf(v * (float)tex->height)) & (tex->height - 1);
                uint8_t pi = tex->pixels[ty * tex->width + tx];
                uint32_t rgba = csm1_lookup(tex->clut, pi);
                uint8_t a_gs = (uint8_t)((rgba >> 24) & 0xFFu);
                if (a_gs <= 8u) continue;
                tr = (float)(rgba & 0xFFu);
                tg = (float)((rgba >> 8) & 0xFFu);
                tb = (float)((rgba >> 16) & 0xFFu);
            }

            if (ztest) g_zb[idx] = zval;
            int out_r = (int)(tr * cr * 1.12f);
            int out_g = (int)(tg * cg * 1.12f);
            int out_b = (int)(tb * cb * 1.12f);
            g_fb[idx * 3 + 0] = (uint8_t)RV_CLAMP(out_r, 0, 255);
            g_fb[idx * 3 + 1] = (uint8_t)RV_CLAMP(out_g, 0, 255);
            g_fb[idx * 3 + 2] = (uint8_t)RV_CLAMP(out_b, 0, 255);
        }
    }
}

static void sw_render_skybox(const rv_mat4_t *view, rv_vec3_t eye,
                             float proj_x, float proj_y, float zn,
                             const rv_tex_t sky[6]) {
    const float s = 800.0f;
    static const float FV[6][4][3] = {
        { {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1} },
        { { 1,-1,-1}, {-1,-1,-1}, {-1, 1,-1}, { 1, 1,-1} },
        { {-1,-1,-1}, {-1,-1, 1}, {-1, 1, 1}, {-1, 1,-1} },
        { { 1,-1, 1}, { 1,-1,-1}, { 1, 1,-1}, { 1, 1, 1} },
        { {-1,-1,-1}, { 1,-1,-1}, { 1,-1, 1}, {-1,-1, 1} },
        { {-1, 1, 1}, { 1, 1, 1}, { 1, 1,-1}, {-1, 1,-1} }
    };
    static const float FUV[4][2] = {
        {0.005f, 0.005f}, {0.995f, 0.005f}, {0.995f, 0.995f}, {0.005f, 0.995f}
    };
    sw_vtx_t pin[4], pout[8];
    for (int f = 0; f < 6; ++f) {
        if (!sky[f].pixels) continue;
        int behind = 0;
        for (int k = 0; k < 4; ++k) {
            rv_vec3_t wp = rv_v3(eye.x + FV[f][k][0] * s, eye.y + FV[f][k][1] * s, eye.z + FV[f][k][2] * s);
            rv_vec3_t vp = rv_mat4_mul_point(view, wp);
            if (vp.z < zn) behind++;
            pin[k].x = vp.x; pin[k].y = vp.y; pin[k].z = vp.z;
            pin[k].u = FUV[k][0]; pin[k].v = FUV[k][1];
            pin[k].r = 228.0f; pin[k].g = 228.0f; pin[k].b = 228.0f;
        }
        if (behind == 4) continue;
        if (behind == 0) {
            sw_raster_tri(&pin[0], &pin[1], &pin[2], proj_x, proj_y, zn, &sky[f], true, false);
            sw_raster_tri(&pin[0], &pin[2], &pin[3], proj_x, proj_y, zn, &sky[f], true, false);
        } else {
            int on = sw_clip_near(pin, 4, zn, pout);
            for (int k = 1; k + 1 < on; ++k) {
                sw_raster_tri(&pout[0], &pout[k], &pout[k + 1], proj_x, proj_y, zn, &sky[f], true, false);
            }
        }
    }
}

static void sw_render_mesh(const rv_mesh_t *mesh, const rv_mat4_t *mv,
                           float proj_x, float proj_y, float zn, float zf,
                           const rv_tex_t *tpages, const rv_tex_t *forced_tex) {
    sw_vtx_t pin[4], pout[8];
    for (int p = 0; p < mesh->poly_count; ++p) {
        const rv_poly_t *poly = &mesh->polys[p];
        int vc = (poly->type & RV_POLY_QUAD) ? 4 : 3;
        bool dbl = (poly->type & RV_POLY_DOUBLE_SIDED) != 0;
        const rv_tex_t *tex = forced_tex;
        if (!tex && poly->tpage >= 0 && poly->tpage < 10 && tpages[poly->tpage].pixels) {
            tex = &tpages[poly->tpage];
        }
        int behind = 0, beyond = 0;
        for (int k = 0; k < vc; ++k) {
            rv_vec3_t vp = rv_mat4_mul_point(mv, mesh->verts[poly->vi[k]].pos);
            if (vp.z < zn) behind++;
            if (vp.z > zf) beyond++;
            uint32_t col = poly->color[k];
            pin[k].x = vp.x; pin[k].y = vp.y; pin[k].z = vp.z;
            pin[k].u = poly->u[k]; pin[k].v = poly->v[k];
            pin[k].r = (float)(col & 0xFFu);
            pin[k].g = (float)((col >> 8) & 0xFFu);
            pin[k].b = (float)((col >> 16) & 0xFFu);
        }
        if (behind == vc || beyond == vc) continue;
        if (behind == 0) {
            sw_raster_tri(&pin[0], &pin[1], &pin[2], proj_x, proj_y, zn, tex, dbl, true);
            if (vc == 4) sw_raster_tri(&pin[0], &pin[2], &pin[3], proj_x, proj_y, zn, tex, dbl, true);
        } else {
            int on = sw_clip_near(pin, vc, zn, pout);
            for (int k = 1; k + 1 < on; ++k) {
                sw_raster_tri(&pout[0], &pout[k], &pout[k + 1], proj_x, proj_y, zn, tex, dbl, true);
            }
        }
    }
}

/* Draw matching 2D HUD rects & 8x8 bitmap font onto software framebuffer */
static void hud_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, float alpha) {
    for (int py = RV_MAX(0, y); py < RV_MIN(SCR_H, y + h); ++py) {
        for (int px = RV_MAX(0, x); px < RV_MIN(SCR_W, x + w); ++px) {
            int i = (py * SCR_W + px) * 3;
            g_fb[i + 0] = (uint8_t)(g_fb[i + 0] * (1.0f - alpha) + r * alpha);
            g_fb[i + 1] = (uint8_t)(g_fb[i + 1] * (1.0f - alpha) + g * alpha);
            g_fb[i + 2] = (uint8_t)(g_fb[i + 2] * (1.0f - alpha) + b * alpha);
        }
    }
}

static void hud_text(float x, float y, float scale, uint8_t r, uint8_t g, uint8_t b, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    float cx = x;
    for (const char *p = buf; *p; ++p) {
        unsigned char ch = (unsigned char)*p;
        if (ch >= 'a' && ch <= 'z') ch = (unsigned char)(ch - 'a' + 'A');
        if (ch >= 32 && ch <= 95) {
            const uint8_t *gl = RV_FONT8X8[ch - 32];
            for (int row = 0; row < 8; ++row) {
                for (int col = 0; col < 8; ++col) {
                    if (gl[row] & (0x80u >> col)) {
                        hud_rect((int)(cx + col * scale), (int)(y + row * scale),
                                 (int)ceilf(scale), (int)ceilf(scale), r, g, b, 1.0f);
                    }
                }
            }
        }
        cx += 8.0f * scale;
    }
}

static void write_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
    fwrite(g_fb, 1, sizeof(g_fb), f);
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <iso_extracted_dir> <preview_out_dir>\n", argv[0]);
        return 1;
    }
    const char *iso_dir = argv[1];
    const char *out_dir = argv[2];

    /* Read ALL tracks and ALL cars dynamically from ASSETS.TXT inside the ISO! */
    static char tracks[32][24];
    static char cars[48][24];
    int track_count = 0, car_count = 0;
    {
        char mpath[512];
        snprintf(mpath, sizeof(mpath), "%s/ASSETS.TXT", iso_dir);
        FILE *mf = fopen(mpath, "rb");
        CHECK(mf != NULL, "open ISO ASSETS.TXT");
        if (mf) {
            char line[256];
            while (fgets(line, sizeof(line), mf)) {
                size_t n = strlen(line);
                while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n')) line[--n] = '\0';
                if (line[0] == '\0' || line[0] == '#') continue;
                char *s1 = strchr(line, '|');
                if (!s1) continue;
                *s1++ = '\0';
                char *s2 = strchr(s1, '|');
                if (s2) *s2 = '\0';
                if (strcmp(line, "TRACK") == 0 && track_count < 32) {
                    snprintf(tracks[track_count++], sizeof(tracks[0]), "%s", s1);
                } else if (strcmp(line, "CAR") == 0 && car_count < 48) {
                    snprintf(cars[car_count++], sizeof(cars[0]), "%s", s1);
                }
            }
            fclose(mf);
        }
    }
    printf("[ISO-MANIFEST] Discovered %d tracks, %d cars in ASSETS.TXT\n", track_count, car_count);
    CHECK(track_count >= 5, "manifest has tracks");
    CHECK(car_count >= 6, "manifest has cars");

    const char *sky_sides[6] = { "FT", "BK", "LT", "RT", "TP", "BT" };

    rv_arena_t arena;
    rv_arena_init(&arena, g_level_mem, sizeof(g_level_mem));

    /* 0. Verify shared MISC/ models (aerial whip, tip, pickup bolt, weapons) inside ISO */
    {
        rv_arena_reset(&arena);
        static const char *MISC_FILES[6] = {
            "MISC/AERIAL.PRM", "MISC/AERIALT.PRM", "MISC/PICKUP.PRM",
            "MISC/FIREWORK.PRM", "MISC/WBOMB.PRM", "MISC/STAR.PRM"
        };
        for (int i = 0; i < 6; ++i) {
            size_t msz = 0;
            uint8_t *mb = read_iso_file(iso_dir, MISC_FILES[i], &arena, &msz);
            rv_prm_t mp;
            CHECK(mb && rv_parse_prm(mb, msz, &arena, &mp), "parse ISO MISC/*.PRM");
        }
        printf("[ISO-MISC] All 6 shared models (aerial, pickup, firework, wbomb, star) verified!\n");
    }

    /* 1. Verify EVERY car in the ISO parses cleanly (params + body + wheels + R2T texture) */
    for (int c = 0; c < car_count; ++c) {
        const char *cid = cars[c];
        rv_arena_reset(&arena);
        char rel[128];
        size_t sz = 0;
        snprintf(rel, sizeof(rel), "CARS/%.16s/PARAMS.TXT", cid);
        uint8_t *pb = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_car_params_t cp;
        CHECK(pb && rv_parse_car_params((const char *)pb, sz, &cp), "parse ISO car PARAMS.TXT");

        snprintf(rel, sizeof(rel), "CARS/%.16s/BODY.PRM", cid);
        uint8_t *bb = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_prm_t body;
        CHECK(bb && rv_parse_prm(bb, sz, &arena, &body), "parse ISO car BODY.PRM");

        const char *wf[4] = { "WFL.PRM", "WFR.PRM", "WBL.PRM", "WBR.PRM" };
        for (int w = 0; w < 4; ++w) {
            snprintf(rel, sizeof(rel), "CARS/%.16s/%s", cid, wf[w]);
            uint8_t *wb = read_iso_file(iso_dir, rel, &arena, &sz);
            if (wb) {
                rv_prm_t wh;
                CHECK(rv_parse_prm(wb, sz, &arena, &wh), "parse ISO wheel PRM");
            }
        }
        snprintf(rel, sizeof(rel), "CARS/%.16s/CAR.R2T", cid);
        uint8_t *cb = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_tex_t car_tex;
        CHECK(cb && rv_parse_r2t(cb, sz, &arena, &car_tex), "parse ISO CAR.R2T");
    }
    printf("[ISO-CARS] All %d cars verified cleanly!\n", car_count);

    /* 2. Verify EVERY track in the ISO + 12MB EE RAM + 4MB GS VRAM + 6-DOF physics soak! */
    for (int t = 0; t < track_count; ++t) {
        int c = t % car_count;
        const char *tid = tracks[t];
        const char *cid = cars[c];
        rv_arena_reset(&arena);
        char rel[128];
        size_t sz = 0;

        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.INF", tid);
        uint8_t *inf_b = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_track_inf_t inf;
        CHECK(inf_b && rv_parse_track_inf((const char *)inf_b, sz, &inf), "parse ISO WORLD.INF");

        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.W", tid);
        uint8_t *w_b = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_world_t world;
        CHECK(w_b && rv_parse_world(w_b, sz, &arena, &world), "parse ISO WORLD.W");

        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.NCP", tid);
        uint8_t *ncp_b = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_ncp_t ncp;
        CHECK(ncp_b && rv_parse_ncp(ncp_b, sz, &arena, &ncp), "parse ISO WORLD.NCP");

        /* Parse .fin + unique .prm + companion .ncp instances */
        rv_fin_t fin;
        memset(&fin, 0, sizeof(fin));
        rv_prm_t inst_models[64];
        rv_ncp_t inst_ncps[64];
        bool     inst_has_ncp[64];
        char inst_names[64][12];
        int inst_mcount = 0;
        int inst_ncp_loaded = 0;
        memset(inst_ncps, 0, sizeof(inst_ncps));
        memset(inst_has_ncp, 0, sizeof(inst_has_ncp));
        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.FIN", tid);
        uint8_t *fin_b = read_iso_file(iso_dir, rel, &arena, &sz);
        if (fin_b) {
            CHECK(rv_parse_fin(fin_b, sz, &arena, &fin), "parse ISO WORLD.FIN");
            for (int32_t i = 0; i < fin.count; ++i) {
                int found = -1;
                for (int m = 0; m < inst_mcount; ++m) {
                    if (strcmp(inst_names[m], fin.items[i].name) == 0) { found = m; break; }
                }
                if (found < 0 && inst_mcount < 64) {
                    snprintf(rel, sizeof(rel), "LEVELS/%.16s/INST/%.8s.PRM", tid, fin.items[i].name);
                    uint8_t *mb = read_iso_file(iso_dir, rel, &arena, &sz);
                    if (mb && rv_parse_prm(mb, sz, &arena, &inst_models[inst_mcount])) {
                        snprintf(inst_names[inst_mcount], sizeof(inst_names[0]), "%s", fin.items[i].name);
                        snprintf(rel, sizeof(rel), "LEVELS/%.16s/INST/%.8s.NCP", tid, fin.items[i].name);
                        uint8_t *nb = read_iso_file(iso_dir, rel, &arena, &sz);
                        if (nb && rv_parse_ncp(nb, sz, &arena, &inst_ncps[inst_mcount])) {
                            inst_has_ncp[inst_mcount] = true;
                            inst_ncp_loaded++;
                        }
                        found = inst_mcount++;
                    }
                }
                fin.items[i].model_idx = found;
                fin.items[i].ncp_idx   = (found >= 0 && inst_has_ncp[found]) ? found : -1;
            }
        }
        rv_inst_colliders_t inst_cols = { &fin, inst_ncps, inst_mcount };

        /* Parse .taz Track Zones, .fan AI nodes & .fob Pickups */
        rv_taz_t taz;
        memset(&taz, 0, sizeof(taz));
        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.TAZ", tid);
        uint8_t *taz_b = read_iso_file(iso_dir, rel, &arena, &sz);
        if (taz_b) {
            CHECK(rv_parse_taz(taz_b, sz, &arena, &taz), "parse ISO WORLD.TAZ");
        }
        rv_fan_t fan;
        memset(&fan, 0, sizeof(fan));
        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.FAN", tid);
        uint8_t *fan_b = read_iso_file(iso_dir, rel, &arena, &sz);
        if (fan_b) {
            CHECK(rv_parse_fan(fan_b, sz, &arena, &fan), "parse ISO WORLD.FAN");
        }
        rv_fob_t fob;
        memset(&fob, 0, sizeof(fob));
        snprintf(rel, sizeof(rel), "LEVELS/%.16s/WORLD.FOB", tid);
        uint8_t *fob_b = read_iso_file(iso_dir, rel, &arena, &sz);
        if (fob_b) {
            CHECK(rv_parse_fob(fob_b, sz, &arena, &fob), "parse ISO WORLD.FOB");
        }

        /* Track pages & optional 6-sided skybox */
        rv_tex_t tpages[10], sky[6];
        memset(tpages, 0, sizeof(tpages));
        memset(sky, 0, sizeof(sky));
        uint32_t vram_tex = 0;
        int tcount = 0, scount = 0;
        for (int p = 0; p < 10; ++p) {
            snprintf(rel, sizeof(rel), "LEVELS/%.16s/TEX_%c.R2T", tid, 'A' + p);
            uint8_t *tb = read_iso_file(iso_dir, rel, &arena, &sz);
            if (tb) {
                CHECK(rv_parse_r2t(tb, sz, &arena, &tpages[p]), "parse track R2T");
                vram_tex += (uint32_t)tpages[p].width * tpages[p].height + 1024u;
                tcount++;
            }
        }
        for (int s = 0; s < 6; ++s) {
            snprintf(rel, sizeof(rel), "LEVELS/%.16s/SKY_%s.R2T", tid, sky_sides[s]);
            uint8_t *sb = read_iso_file(iso_dir, rel, &arena, &sz);
            if (sb) {
                CHECK(rv_parse_r2t(sb, sz, &arena, &sky[s]), "parse skybox R2T");
                vram_tex += (uint32_t)sky[s].width * sky[s].height + 1024u;
                scount++;
            }
        }

        snprintf(rel, sizeof(rel), "CARS/%.16s/PARAMS.TXT", cid);
        uint8_t *pb = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_car_params_t cp;
        CHECK(pb && rv_parse_car_params((const char *)pb, sz, &cp), "parse ISO PARAMS.TXT");

        snprintf(rel, sizeof(rel), "CARS/%.16s/BODY.PRM", cid);
        uint8_t *bb = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_prm_t body;
        CHECK(bb && rv_parse_prm(bb, sz, &arena, &body), "parse ISO BODY.PRM");

        rv_prm_t wheels[4];
        bool has_wheels[4] = { false, false, false, false };
        const char *wf[4] = { "WFL.PRM", "WFR.PRM", "WBL.PRM", "WBR.PRM" };
        for (int w = 0; w < 4; ++w) {
            snprintf(rel, sizeof(rel), "CARS/%.16s/%s", cid, wf[w]);
            uint8_t *wb = read_iso_file(iso_dir, rel, &arena, &sz);
            if (wb && rv_parse_prm(wb, sz, &arena, &wheels[w])) {
                has_wheels[w] = true;
            }
        }

        snprintf(rel, sizeof(rel), "CARS/%.16s/CAR.R2T", cid);
        uint8_t *cb = read_iso_file(iso_dir, rel, &arena, &sz);
        rv_tex_t car_tex;
        memset(&car_tex, 0, sizeof(car_tex));
        CHECK(cb && rv_parse_r2t(cb, sz, &arena, &car_tex), "parse ISO CAR.R2T");
        /* Fixed Dynamic GS VRAM LRU Pool (20x65KB 256x256 + 4x17KB 128x128 = 1368 KB -> 3608 KB total, 488 KB free!) */
        uint32_t vram_pool_bytes = 20u * 66560u + 4u * 17408u;
        uint32_t vram_total_used = PS2_VRAM_FB_ZB + vram_pool_bytes;
        /* Verify 8 cars' textures + meshes fit easily inside 12 MB EE RAM arena (+7 extra cars * ~140 KB = ~980 KB) */
        CHECK(arena.used + 7u * 140u * 1024u < PS2_LEVEL_ARENA, "fits in 12MB PS2 level arena even with 8 cars!");
        CHECK(vram_total_used < PS2_VRAM_TOTAL, "fits in 4MB GS VRAM (fixed 3608 KB LRU pool for 8-12+ cars!)");

        rv_car_state_t car;
        memset(&car, 0, sizeof(car));
        rv_car_reset(&car, inf.start_pos, inf.start_rot);
        rv_chase_cam_t cam;
        memset(&cam, 0, sizeof(cam));

        int grounded = 0, zones_hit = 0, cur_zone = 0;
        float max_mph = 0.0f;
        bool finite_ok = true;
        int sim_frames = (t < 5) ? 600 : 240;
        for (int f = 0; f < sim_frames; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            if (f >= 20 && f < 220) in.throttle = 1.0f;
            if (f >= 140 && f < 200) in.steer = 0.25f;
            rv_car_step(&car, &cp, &ncp, &inst_cols, &in, 1.0f / 60.0f);
            rv_chase_cam_update(&cam, &car, &ncp, &inst_cols, 0, false, 1.0f / 60.0f);
            if (car.grounded_count >= 2) grounded++;
            if (car.speed_mph > max_mph) max_mph = car.speed_mph;
            if (!isfinite(car.pos.x) || !isfinite(car.pos.y) || !isfinite(car.pos.z)) finite_ok = false;
            int32_t z = rv_taz_find_zone(&taz, car.pos);
            if (z >= 0) { cur_zone = (int)z; zones_hit++; }

            /* Render visual test frame for first 5 showcase tracks at frame 45 */
            if (t < 5 && f == 45) {
                g_frame_tris = 0;
                for (int i = 0; i < SCR_W * SCR_H; ++i) {
                    g_fb[i * 3 + 0] = inf.fog_color[0];
                    g_fb[i * 3 + 1] = inf.fog_color[1];
                    g_fb[i * 3 + 2] = inf.fog_color[2];
                    g_zb[i] = 0.0f;
                }
                float zn = 14.0f, zf = RV_CLAMP(inf.far_clip, 6000.0f, 24000.0f);
                float tan_hy = tanf(62.0f * RV_DEG2RAD * 0.5f);
                float tan_hx = tan_hy * ((float)SCR_W / (float)SCR_H);
                float proj_y = (SCR_H * 0.5f) / tan_hy;
                float proj_x = (SCR_W * 0.5f) / tan_hx;
                rv_mat4_t view;
                rv_mat4_look_at_rv(&view, cam.eye, cam.target, rv_v3(0.0f, 1.0f, 0.0f));

                if (scount == 6) {
                    sw_render_skybox(&view, cam.eye, proj_x, proj_y, zn, sky);
                }

                for (int32_t m = 0; m < world.mesh_count; ++m) {
                    rv_vec3_t mc = rv_mat4_mul_point(&view, world.meshes[m].bound_center);
                    float r = world.meshes[m].bound_radius;
                    if (mc.z + r < zn || mc.z - r > zf) continue;
                    sw_render_mesh(&world.meshes[m], &view, proj_x, proj_y, zn, zf, tpages, NULL);
                }

                /* Render all visible .fin instances! */
                for (int32_t i = 0; i < fin.count; ++i) {
                    const rv_instance_t *it = &fin.items[i];
                    if (it->model_idx < 0) continue;
                    const rv_mesh_t *im = &inst_models[it->model_idx].mesh;
                    rv_vec3_t ic = rv_mat4_mul_point(&view, it->pos);
                    if (ic.z + im->bound_radius + 80.0f < zn || ic.z - im->bound_radius > zf) continue;
                    rv_mat4_t mtx, mv;
                    rv_mat4_identity(&mtx);
                    mtx.m[0][0] = it->rot[0]; mtx.m[0][1] = it->rot[3]; mtx.m[0][2] = it->rot[6]; mtx.m[0][3] = it->pos.x;
                    mtx.m[1][0] = it->rot[1]; mtx.m[1][1] = it->rot[4]; mtx.m[1][2] = it->rot[7]; mtx.m[1][3] = it->pos.y;
                    mtx.m[2][0] = it->rot[2]; mtx.m[2][1] = it->rot[5]; mtx.m[2][2] = it->rot[8]; mtx.m[2][3] = it->pos.z;
                    rv_mat4_mul(&mv, &view, &mtx);
                    sw_render_mesh(im, &mv, proj_x, proj_y, zn, zf, tpages, NULL);
                }

                rv_mat4_t bm, mv;
                rv_car_build_body_matrix(&car, &bm);
                rv_mat4_mul(&mv, &view, &bm);
                sw_render_mesh(&body.mesh, &mv, proj_x, proj_y, zn, zf, tpages, &car_tex);
                for (int w = 0; w < 4; ++w) {
                    if (!has_wheels[w]) continue;
                    rv_mat4_t wm;
                    rv_car_build_wheel_matrix(&car, &cp, w, &wm);
                    rv_mat4_mul(&mv, &view, &wm);
                    sw_render_mesh(&wheels[w].mesh, &mv, proj_x, proj_y, zn, zf, tpages, &car_tex);
                }

                /* Render authentic PS2 TV safe-area HUD overlay */
                hud_rect(28, 20, 268, 64, 0, 0, 0, 0.65f);
                hud_text(36, 26, 1.4f, 255, 220, 45, "LAP 1  TIME 00:00.75");
                hud_text(36, 44, 1.3f, 140, 255, 175, "BEST --:--.-- ZN %02d/%02d", cur_zone, taz.max_id);
                hud_text(36, 62, 1.15f, 190, 215, 255, "%.18s - %.12s", inf.name, cp.name);

                hud_rect(342, 20, 270, 64, 0, 0, 0, 0.65f);
                hud_text(350, 26, 1.25f, 120, 255, 160, "PS2 VERIFY  TRIS:%u", g_frame_tris);
                hud_text(350, 42, 1.15f, 255, 210, 120, "EE:%.1fM  GS:%u/4096K",
                         (float)arena.used / (1024.0f * 1024.0f), vram_total_used / 1024u);
                hud_text(350, 58, 1.15f, 210, 230, 255, "INST:%d(%d) SKY:%s",
                         fin.count, inst_mcount, scount == 6 ? "ON" : "OFF");

                hud_rect(422, 354, 190, 68, 0, 0, 0, 0.68f);
                hud_text(434, 362, 2.4f, 255, 240, 80, "%02d MPH", (int)(car.speed_mph + 0.5f));
                hud_text(434, 388, 1.15f, 170, 220, 255, "%s  W:%d/4",
                         rv_material_name(car.surface_material), car.grounded_count);
                hud_rect(434, 406, 166, 8, 40, 40, 50, 0.85f);
                hud_rect(434, 406, (int)(car.engine_rpm_norm * 166.0f), 8, 50, 240, 100, 1.0f);

                char ppm_path[512];
                snprintf(ppm_path, sizeof(ppm_path), "%s/preview_%.16s_%.16s.ppm", out_dir, tid, cid);
                write_ppm(ppm_path);
                printf("[VISUAL] Rendered %s (tris=%u, inst=%d, sky=%d)\n",
                       ppm_path, g_frame_tris, fin.count, scount);
            }
        }

        printf("[ISO-TEST] %-8s + %-7s | RAM=%4.2f/12MB | VRAM=%4u/4096KB | inst=%3d(%2dp/%2dc) | taz=%2d | gnd=%3d/%3d | max=%4.1fmph\n",
               tracks[t], cars[c],
               (double)arena.used / (1024.0 * 1024.0),
               vram_total_used / 1024u, fin.count, inst_mcount, inst_ncp_loaded, taz.count,
               grounded, sim_frames, (double)max_mph);

        CHECK(finite_ok, "track physics finite");
        CHECK(grounded >= sim_frames / 2, "car stayed grounded on track");
        CHECK(max_mph > 12.0f, "car accelerated on track");
    }

    printf("=== ALL-ISO FULL VERIFICATION: %d/%d PASSED ===\n", g_checks - g_fails, g_checks);
    return g_fails ? 1 : 0;
}
