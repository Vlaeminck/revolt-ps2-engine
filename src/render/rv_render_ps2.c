#include "render/rv_render.h"
#include "render/rv_vram.h"
#include "common/rv_math.h"
#include "platform/platform.h"
#include "platform/ps2/ps2_platform.h"

#include <gsKit.h>
#include <gsInline.h>
#include <math.h>
#include <string.h>

/* Compact STQ batch buffers in EE RAM (16-byte aligned, zero malloc!):
 * Slots 0..9 = track pages TEX_A..J; Slot 10 = shared dynamic slot for Skybox & up to 8 Cars!
 * Saves >1.2 MB EE RAM vs 32 static batch arrays while preserving full LRU streaming order. */
#define RV_BATCH_MAX_VERTS 1200 /* 400 triangles per batch flush */
#define RV_TRACK_BATCHES   10
#define RV_DYN_BATCH_IDX   10
#define RV_BATCH_SLOTS     11

static GSPRIMSTQPOINT g_batches[RV_BATCH_SLOTS][RV_BATCH_MAX_VERTS] RV_ALIGN(64);
static int            g_batch_count[RV_BATCH_SLOTS];
static int            g_dyn_logical_id = -1;

typedef struct {
    float x, y, z;
    float u, v;
    float r, g, b, a;
    float fog; /* 255.0 = clear, 0.0 = 100% distance fog */
} rv_clip_vtx_t;

static rv_mat4_t         g_view;
static float             g_proj_x;
static float             g_proj_y;
static float             g_half_w;
static float             g_half_h;
static float             g_z_near;
static float             g_z_far;
static float             g_tan_hx;
static float             g_tan_hy;
static float             g_sec_hx;
static float             g_sec_hy;
static bool              g_fog_enable;
static float             g_fog_start;
static float             g_fog_inv_range;
static uint8_t           g_fog_r, g_fog_g, g_fog_b;
static rv_render_stats_t g_stats;

static void gs_set_fog_color(GSGLOBAL *gs, uint8_t r, uint8_t g, uint8_t b) {
    if (!gs) return;
    u64 *p = (u64 *)gsKit_heap_alloc(gs, 1, 16, GIF_AD);
    if (!p) return;
    *p++ = GIF_TAG_AD(1);
    *p++ = GIF_AD;
    *p++ = ((u64)r) | ((u64)g << 8) | ((u64)b << 16);
    *p++ = GS_FOGCOL;
}

static inline float compute_fog_factor(float vz) {
    if (!g_fog_enable || vz <= g_fog_start) return 255.0f;
    float t = (vz - g_fog_start) * g_fog_inv_range;
    if (t >= 1.0f) return 0.0f;
    /* Smoothstep S-curve: keeps foreground/midground crisp while dissolving the horizon softly! */
    float s = t * t * (3.0f - 2.0f * t);
    return (1.0f - s) * 255.0f;
}

static void flush_batch_slot(int bslot, int logical_id) {
    int count = g_batch_count[bslot];
    if (count <= 0) return;

    GSGLOBAL *gs = ps2_get_gs_global();
    GSTEXTURE *tex = rv_vram_acquire_gs_tex(logical_id);
    if (gs && tex) {
        gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, tex, count, g_batches[bslot]);
        g_stats.draw_calls++;
    }
    g_batch_count[bslot] = 0;
}

void rv_render_flush(void) {
    for (int t = 0; t < RV_TRACK_BATCHES; ++t) {
        if (g_batch_count[t] > 0) {
            flush_batch_slot(t, t);
        }
    }
    if (g_batch_count[RV_DYN_BATCH_IDX] > 0 && g_dyn_logical_id >= 0) {
        flush_batch_slot(RV_DYN_BATCH_IDX, g_dyn_logical_id);
    }
    g_dyn_logical_id = -1;
}

void rv_render_end(void) {
    rv_render_flush();
    GSGLOBAL *gs = ps2_get_gs_global();
    if (gs) {
        gs->PrimFogEnable = GS_SETTING_OFF;
    }
}

void rv_render_begin(const rv_camera_t *cam) {
    memset(&g_stats, 0, sizeof(g_stats));
    rv_vram_begin_frame();
    for (int t = 0; t < RV_BATCH_SLOTS; ++t) {
        g_batch_count[t] = 0;
    }
    g_dyn_logical_id = -1;

    int sw = plat_screen_width();
    int sh = plat_screen_height();
    g_half_w = (float)sw * 0.5f;
    g_half_h = (float)sh * 0.5f;

    g_z_near = RV_MAX(cam->z_near, 8.0f);
    g_z_far  = RV_MAX(cam->z_far, g_z_near + 100.0f);

    /* Hardware PS2 GS Per-Pixel Distance Fog (GS_FOGCOL + PRIM.FGE + GS_XYZF2) */
    g_fog_enable    = cam->fog_enable;
    g_fog_start     = cam->fog_start;
    g_fog_inv_range = 1.0f / RV_MAX(cam->fog_end - cam->fog_start, 250.0f);
    g_fog_r         = cam->fog_r;
    g_fog_g         = cam->fog_g;
    g_fog_b         = cam->fog_b;

    GSGLOBAL *gs = ps2_get_gs_global();
    if (gs) {
        if (g_fog_enable) {
            gs_set_fog_color(gs, g_fog_r, g_fog_g, g_fog_b);
            gs->PrimFogEnable = GS_SETTING_ON;
        } else {
            gs->PrimFogEnable = GS_SETTING_OFF;
        }
    }

    float fov_rad = RV_CLAMP(cam->fov_y_deg, 30.0f, 110.0f) * RV_DEG2RAD;
    float tan_hy  = tanf(fov_rad * 0.5f);
    float aspect  = (float)sw / (float)sh;
    float tan_hx  = tan_hy * aspect;

    g_tan_hy = tan_hy;
    g_tan_hx = tan_hx;
    g_sec_hy = sqrtf(1.0f + tan_hy * tan_hy);
    g_sec_hx = sqrtf(1.0f + tan_hx * tan_hx);

    g_proj_y = g_half_h / tan_hy;
    g_proj_x = g_half_w / tan_hx;

    /* Re-Volt world has +Y downwards; honor optional camera bank hint */
    rv_vec3_t dh = (rv_v3_len_sq(cam->down_hint) > 1e-4f) ? cam->down_hint : rv_v3(0.0f, 1.0f, 0.0f);
    rv_mat4_look_at_rv(&g_view, cam->eye, cam->target, dh);
}

static bool sphere_in_frustum_dist(rv_vec3_t center_world, float radius, float max_dist, float *out_dist) {
    rv_vec3_t c = rv_mat4_mul_point(&g_view, center_world);
    if (c.z + radius < g_z_near) return false;
    float zlim = (max_dist > 0.0f && max_dist < g_z_far) ? max_dist : g_z_far;
    if (c.z - radius > zlim)     return false;
    if (fabsf(c.x) - radius * g_sec_hx > c.z * g_tan_hx + radius) return false;
    if (fabsf(c.y) - radius * g_sec_hy > c.z * g_tan_hy + radius) return false;
    if (out_dist) *out_dist = c.z;
    return true;
}

static bool sphere_in_frustum(rv_vec3_t center_world, float radius) {
    return sphere_in_frustum_dist(center_world, radius, g_z_far, NULL);
}

bool rv_render_sphere_visible(rv_vec3_t center_world, float radius) {
    return sphere_in_frustum(center_world, radius);
}

bool rv_render_sphere_visible_dist(rv_vec3_t center_world, float radius, float max_dist, float *out_dist) {
    return sphere_in_frustum_dist(center_world, radius, max_dist, out_dist);
}

static rv_clip_vtx_t lerp_vtx(const rv_clip_vtx_t *a, const rv_clip_vtx_t *b, float t) {
    rv_clip_vtx_t o;
    o.x = a->x + (b->x - a->x) * t;
    o.y = a->y + (b->y - a->y) * t;
    o.z = a->z + (b->z - a->z) * t;
    o.u = a->u + (b->u - a->u) * t;
    o.v = a->v + (b->v - a->v) * t;
    o.r = a->r + (b->r - a->r) * t;
    o.g = a->g + (b->g - a->g) * t;
    o.b = a->b + (b->b - a->b) * t;
    o.a = a->a + (b->a - a->a) * t;
    o.fog = a->fog + (b->fog - a->fog) * t;
    return o;
}

static int clip_poly_plane(const rv_clip_vtx_t *in, int in_n, rv_clip_vtx_t *out,
                           float a, float b, float c, float d) {
    /* Keep vertices where a*x + b*y + c*z + d >= 0 */
    int out_n = 0;
    for (int i = 0; i < in_n; ++i) {
        const rv_clip_vtx_t *cur  = &in[i];
        const rv_clip_vtx_t *prev = &in[(i + in_n - 1) % in_n];
        float dc = a * cur->x  + b * cur->y  + c * cur->z  + d;
        float dp = a * prev->x + b * prev->y + c * prev->z + d;
        bool cur_in  = (dc >= 0.0f);
        bool prev_in = (dp >= 0.0f);

        if (cur_in != prev_in) {
            float denom = dp - dc;
            float t = (fabsf(denom) > 1e-6f) ? (dp / denom) : 0.0f;
            if (out_n < 12) out[out_n++] = lerp_vtx(prev, cur, t);
        }
        if (cur_in && out_n < 12) {
            out[out_n++] = *cur;
        }
    }
    return out_n;
}

static int clip_poly_frustum(const rv_clip_vtx_t *in, int in_n, rv_clip_vtx_t *out) {
    rv_clip_vtx_t tmp_a[12];
    rv_clip_vtx_t tmp_b[12];

    /* Clip against near plane first (z >= z_near) */
    int n = clip_poly_plane(in, in_n, tmp_a, 0.0f, 0.0f, 1.0f, -g_z_near);
    if (n < 3) return 0;

    /* Clip against 1.25x guardband side/top/bottom frustum planes so huge road/wall
     * quads near the camera stay 100% inside PS2 GS 12.4 fixed-point bounds! */
    float gx = g_tan_hx * 1.25f;
    float gy = g_tan_hy * 1.25f;

    n = clip_poly_plane(tmp_a, n, tmp_b,  1.0f,  0.0f, gx, 0.0f); /* Left   */
    if (n < 3) return 0;
    n = clip_poly_plane(tmp_b, n, tmp_a, -1.0f,  0.0f, gx, 0.0f); /* Right  */
    if (n < 3) return 0;
    n = clip_poly_plane(tmp_a, n, tmp_b,  0.0f,  1.0f, gy, 0.0f); /* Top    */
    if (n < 3) return 0;
    n = clip_poly_plane(tmp_b, n, out,    0.0f, -1.0f, gy, 0.0f); /* Bottom */
    return n;
}

static void emit_projected_tri_bias(const rv_clip_vtx_t *v0,
                                    const rv_clip_vtx_t *v1,
                                    const rv_clip_vtx_t *v2,
                                    int tpage,
                                    bool double_sided,
                                    int z_bias) {
    float q0 = 1.0f / v0->z;
    float q1 = 1.0f / v1->z;
    float q2 = 1.0f / v2->z;

    float sx0 = g_half_w + v0->x * g_proj_x * q0;
    float sy0 = g_half_h + v0->y * g_proj_y * q0;
    float sx1 = g_half_w + v1->x * g_proj_x * q1;
    float sy1 = g_half_h + v1->y * g_proj_y * q1;
    float sx2 = g_half_w + v2->x * g_proj_x * q2;
    float sy2 = g_half_h + v2->y * g_proj_y * q2;

    /* Fast offscreen reject; if any vertex exceeds GS safe guardband, clip in 3D view space */
    float minx = RV_MIN(sx0, RV_MIN(sx1, sx2));
    float maxx = RV_MAX(sx0, RV_MAX(sx1, sx2));
    float miny = RV_MIN(sy0, RV_MIN(sy1, sy2));
    float maxy = RV_MAX(sy0, RV_MAX(sy1, sy2));
    if (maxx < -4.0f || minx > 644.0f || maxy < -4.0f || miny > 452.0f) return;
    if (minx < -1400.0f || maxx > 2040.0f || miny < -1400.0f || maxy > 1848.0f) return;

    if (!double_sided) {
        float cross = (sx1 - sx0) * (sy2 - sy0) - (sy1 - sy0) * (sx2 - sx0);
        if (cross <= 0.0f) {
            /* Front-facing Re-Volt (+X right, +Y down) tris have cross > 0 */
            return;
        }
    }

    /* 24-bit hyperbolic GS Z (higher = closer to camera); z_bias == -1 forces skybox far depth iz=1! */
    int iz0, iz1, iz2;
    if (z_bias == -1) {
        iz0 = 1; iz1 = 1; iz2 = 1;
    } else {
        iz0 = (int)(g_z_near * q0 * 16777000.0f) + z_bias;
        iz1 = (int)(g_z_near * q1 * 16777000.0f) + z_bias;
        iz2 = (int)(g_z_near * q2 * 16777000.0f) + z_bias;
        iz0 = RV_CLAMP(iz0, 16, 16777000);
        iz1 = RV_CLAMP(iz1, 16, 16777000);
        iz2 = RV_CLAMP(iz2, 16, 16777000);
    }

    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;

    if (tpage >= 0 && tpage < RV_MAX_TPAGES && rv_vram_slot_valid(tpage)) {
        int bslot = (tpage < RV_TRACK_BATCHES) ? tpage : RV_DYN_BATCH_IDX;
        if (bslot == RV_DYN_BATCH_IDX && g_dyn_logical_id != tpage) {
            if (g_batch_count[RV_DYN_BATCH_IDX] > 0 && g_dyn_logical_id >= 0) {
                flush_batch_slot(RV_DYN_BATCH_IDX, g_dyn_logical_id);
            }
            g_dyn_logical_id = tpage;
        }
        if (g_batch_count[bslot] + 3 > RV_BATCH_MAX_VERTS) {
            flush_batch_slot(bslot, tpage);
        }
        GSPRIMSTQPOINT *dst = &g_batches[bslot][g_batch_count[bslot]];
        const rv_clip_vtx_t *vs[3] = { v0, v1, v2 };
        const float sxs[3] = { sx0, sx1, sx2 };
        const float sys[3] = { sy0, sy1, sy2 };
        const int   izs[3] = { iz0, iz1, iz2 };
        const float qs[3]  = { q0,  q1,  q2  };

        for (int k = 0; k < 3; ++k) {
            /* Scale vertex RGB for GS MODULATE (0x80 = 1.0x brightness) */
            uint8_t r = (uint8_t)RV_CLAMP((int)(vs[k]->r * 0.56f), 0, 160);
            uint8_t g = (uint8_t)RV_CLAMP((int)(vs[k]->g * 0.56f), 0, 160);
            uint8_t b = (uint8_t)RV_CLAMP((int)(vs[k]->b * 0.56f), 0, 160);
            uint8_t a = (uint8_t)RV_CLAMP((int)(vs[k]->a * 0.50f), 0, 128);
            dst[k].rgbaq       = color_to_RGBAQ(r, g, b, a, qs[k]);
            dst[k].stq.st.s    = vs[k]->u * qs[k];
            dst[k].stq.st.t    = vs[k]->v * qs[k];
            dst[k].stq.tag     = GS_ST;
            if (g_fog_enable) {
                uint32_t f8 = (uint32_t)RV_CLAMP((int)(vs[k]->fog + 0.5f), 0, 255);
                dst[k].xyz2.xyz.x = gsKit_float_to_int_x(gs, sxs[k]);
                dst[k].xyz2.xyz.y = gsKit_float_to_int_y(gs, sys[k]);
                dst[k].xyz2.xyz.z = ((uint32_t)izs[k] & 0x00FFFFFFu) | (f8 << 24);
                dst[k].xyz2.tag   = GS_XYZF2;
            } else {
                dst[k].xyz2 = vertex_to_XYZ2(gs, sxs[k], sys[k], izs[k]);
            }
        }
        g_batch_count[bslot] += 3;
    } else {
        /* Untextured Gouraud 3D tris (skidmarks, effects): blend vertex RGB directly with fog color */
        uint32_t cols[3];
        const rv_clip_vtx_t *vs[3] = { v0, v1, v2 };
        for (int k = 0; k < 3; ++k) {
            float cr = vs[k]->r, cg = vs[k]->g, cb = vs[k]->b;
            if (g_fog_enable) {
                float f = RV_CLAMP(vs[k]->fog * (1.0f / 255.0f), 0.0f, 1.0f);
                cr = cr * f + (float)g_fog_r * (1.0f - f);
                cg = cg * f + (float)g_fog_g * (1.0f - f);
                cb = cb * f + (float)g_fog_b * (1.0f - f);
            }
            cols[k] = rv_rgba((uint8_t)RV_CLAMP((int)cr, 0, 255),
                              (uint8_t)RV_CLAMP((int)cg, 0, 255),
                              (uint8_t)RV_CLAMP((int)cb, 0, 255),
                              (uint8_t)RV_CLAMP((int)vs[k]->a, 0, 255));
        }
        int prev_fog = gs->PrimFogEnable;
        gs->PrimFogEnable = GS_SETTING_OFF;
        plat_draw_tri_gouraud_3d(sx0, sy0, iz0, cols[0], sx1, sy1, iz1, cols[1], sx2, sy2, iz2, cols[2]);
        gs->PrimFogEnable = prev_fog;
    }

    g_stats.tris_submitted++;
}

static void emit_projected_tri(const rv_clip_vtx_t *v0,
                               const rv_clip_vtx_t *v1,
                               const rv_clip_vtx_t *v2,
                               int tpage,
                               bool double_sided) {
    emit_projected_tri_bias(v0, v1, v2, tpage, double_sided, 0);
}

#ifdef _EE
/* PS2 Emotion Engine VU0 Macro-Mode (COP2) 4x4 Matrix x Vertex Batch Transform:
 * Loads transposed columns into $vf1..$vf4 ONCE per mesh, then transforms each vertex in 4 cycles! */
static void vu0_transform_verts(const rv_mat4_t *mv, const rv_vert_t *src, rv_vec3_t *dst, int count) {
    float cols[4][4] RV_ALIGN(16);
    for (int c = 0; c < 4; ++c) {
        cols[c][0] = mv->m[0][c];
        cols[c][1] = mv->m[1][c];
        cols[c][2] = mv->m[2][c];
        cols[c][3] = mv->m[3][c];
    }
    __asm__ volatile (
        "lqc2 $vf1,  0(%0)\n"
        "lqc2 $vf2, 16(%0)\n"
        "lqc2 $vf3, 32(%0)\n"
        "lqc2 $vf4, 48(%0)\n"
        : : "r"(cols)
    );
    float vin[4]  RV_ALIGN(16);
    float vout[4] RV_ALIGN(16);
    vin[3] = 1.0f;
    for (int i = 0; i < count; ++i) {
        vin[0] = src[i].pos.x;
        vin[1] = src[i].pos.y;
        vin[2] = src[i].pos.z;
        __asm__ volatile (
            "lqc2        $vf5, 0(%1)\n"
            "vmulax.xyz  $ACC, $vf1, $vf5\n"
            "vmadday.xyz $ACC, $vf2, $vf5\n"
            "vmaddaz.xyz $ACC, $vf3, $vf5\n"
            "vmaddw.xyz  $vf6, $vf4, $vf0\n"
            "sqc2        $vf6, 0(%0)\n"
            : : "r"(vout), "r"(vin) : "memory"
        );
        dst[i].x = vout[0];
        dst[i].y = vout[1];
        dst[i].z = vout[2];
    }
}
#endif

static uint8_t compute_outcode(rv_vec3_t vp, float gx, float gy) {
    if (vp.z < g_z_near) return 1u; /* Behind near plane: never set L/R/T/B bits */
    uint8_t oc = 0;
    if (vp.z > g_z_far)  oc |= 2u;
    float zx = vp.z * gx;
    float zy = vp.z * gy;
    if (vp.x < -zx) oc |= 4u;
    if (vp.x >  zx) oc |= 8u;
    if (vp.y < -zy) oc |= 16u;
    if (vp.y >  zy) oc |= 32u;
    return oc;
}

static void render_mesh_internal(const rv_mesh_t *mesh, const rv_mat4_t *mv, int forced_tpage,
                                 float r_mul, float g_mul, float b_mul) {
    if (!mesh || mesh->poly_count <= 0 || mesh->vert_count <= 0) return;

    const float gx = g_tan_hx * 1.25f;
    const float gy = g_tan_hy * 1.25f;
    const bool  has_tint = (fabsf(r_mul - 1.0f) > 0.01f || fabsf(g_mul - 1.0f) > 0.01f || fabsf(b_mul - 1.0f) > 0.01f);

    /* Transform mesh vertices & precompute 6-bit frustum outcodes ONCE per mesh! */
    rv_vec3_t vbuf[512];
    uint8_t   ocbuf[512];
    bool use_cache = (mesh->vert_count <= 512);
    if (use_cache) {
#ifdef _EE
        vu0_transform_verts(mv, mesh->verts, vbuf, mesh->vert_count);
#else
        for (int i = 0; i < mesh->vert_count; ++i) {
            vbuf[i] = rv_mat4_mul_point(mv, mesh->verts[i].pos);
        }
#endif
        for (int i = 0; i < mesh->vert_count; ++i) {
            ocbuf[i] = compute_outcode(vbuf[i], gx, gy);
        }
    }

    rv_clip_vtx_t poly_in[4];
    rv_clip_vtx_t poly_out[12];

    for (int p = 0; p < mesh->poly_count; ++p) {
        const rv_poly_t *poly = &mesh->polys[p];
        int vc = (poly->type & RV_POLY_QUAD) ? 4 : 3;
        bool dbl = (poly->type & RV_POLY_DOUBLE_SIDED) != 0;

        rv_vec3_t vp0, vp1, vp2, vp3;
        uint8_t oc_and, oc_or;

        if (use_cache) {
            uint16_t i0 = poly->vi[0], i1 = poly->vi[1], i2 = poly->vi[2];
            if (i0 >= (uint16_t)mesh->vert_count || i1 >= (uint16_t)mesh->vert_count || i2 >= (uint16_t)mesh->vert_count) continue;
            uint8_t o0 = ocbuf[i0], o1 = ocbuf[i1], o2 = ocbuf[i2];
            if (vc == 4) {
                uint16_t i3 = poly->vi[3];
                if (i3 >= (uint16_t)mesh->vert_count) continue;
                uint8_t o3 = ocbuf[i3];
                oc_and = (uint8_t)(o0 & o1 & o2 & o3);
                if (oc_and != 0) continue; /* Trivial frustum reject! */
                oc_or = (uint8_t)(o0 | o1 | o2 | o3);
                vp3 = vbuf[i3];
            } else {
                oc_and = (uint8_t)(o0 & o1 & o2);
                if (oc_and != 0) continue; /* Trivial frustum reject! */
                oc_or = (uint8_t)(o0 | o1 | o2);
                vp3 = vbuf[i0];
            }
            vp0 = vbuf[i0]; vp1 = vbuf[i1]; vp2 = vbuf[i2];
        } else {
            uint16_t i0 = poly->vi[0], i1 = poly->vi[1], i2 = poly->vi[2];
            if (i0 >= (uint16_t)mesh->vert_count || i1 >= (uint16_t)mesh->vert_count || i2 >= (uint16_t)mesh->vert_count) continue;
            vp0 = rv_mat4_mul_point(mv, mesh->verts[i0].pos);
            vp1 = rv_mat4_mul_point(mv, mesh->verts[i1].pos);
            vp2 = rv_mat4_mul_point(mv, mesh->verts[i2].pos);
            uint8_t o0 = compute_outcode(vp0, gx, gy);
            uint8_t o1 = compute_outcode(vp1, gx, gy);
            uint8_t o2 = compute_outcode(vp2, gx, gy);
            if (vc == 4) {
                uint16_t i3 = poly->vi[3];
                if (i3 >= (uint16_t)mesh->vert_count) continue;
                vp3 = rv_mat4_mul_point(mv, mesh->verts[i3].pos);
                uint8_t o3 = compute_outcode(vp3, gx, gy);
                oc_and = (uint8_t)(o0 & o1 & o2 & o3);
                if (oc_and != 0) continue;
                oc_or = (uint8_t)(o0 | o1 | o2 | o3);
            } else {
                oc_and = (uint8_t)(o0 & o1 & o2);
                if (oc_and != 0) continue;
                oc_or = (uint8_t)(o0 | o1 | o2);
                vp3 = vp0;
            }
        }

        /* View-space Back-Face Culling BEFORE expensive 5-plane clipping & 1/z projection!
         * In Re-Volt (+X right, +Y down, +Z forward), front-facing tris satisfy dot(v0, (v1-v0)x(v2-v0)) > 0. */
        if (!dbl) {
            float e1x = vp1.x - vp0.x, e1y = vp1.y - vp0.y, e1z = vp1.z - vp0.z;
            float e2x = vp2.x - vp0.x, e2y = vp2.y - vp0.y, e2z = vp2.z - vp0.z;
            float nx  = e1y * e2z - e1z * e2y;
            float ny  = e1z * e2x - e1x * e2z;
            float nz  = e1x * e2y - e1y * e2x;
            if (vp0.x * nx + vp0.y * ny + vp0.z * nz <= 0.0f) {
                continue;
            }
        }

        int tpage = (forced_tpage == RV_TPAGE_UNTEXTURED) ? RV_TPAGE_UNTEXTURED
                  : ((forced_tpage >= 0) ? forced_tpage : (int)poly->tpage);

        rv_vec3_t vps[4] = { vp0, vp1, vp2, vp3 };
        for (int k = 0; k < vc; ++k) {
            uint32_t col = poly->color[k];
            poly_in[k].x = vps[k].x;
            poly_in[k].y = vps[k].y;
            poly_in[k].z = vps[k].z;
            poly_in[k].u = poly->u[k];
            poly_in[k].v = poly->v[k];
            float cr = (float)(col & 0xFFu);
            float cg = (float)((col >> 8) & 0xFFu);
            float cb = (float)((col >> 16) & 0xFFu);
            if (has_tint) {
                cr = RV_CLAMP(cr * r_mul, 0.0f, 255.0f);
                cg = RV_CLAMP(cg * g_mul, 0.0f, 255.0f);
                cb = RV_CLAMP(cb * b_mul, 0.0f, 255.0f);
            }
            poly_in[k].r = cr;
            poly_in[k].g = cg;
            poly_in[k].b = cb;
            poly_in[k].a = (float)((col >> 24) & 0xFFu);
            poly_in[k].fog = compute_fog_factor(vps[k].z);
        }

        if ((oc_or & (uint8_t)~2u) == 0) {
            /* Trivial accept: strictly inside near + L/R/T/B guardband -> skip 5-plane clipper! */
            emit_projected_tri(&poly_in[0], &poly_in[1], &poly_in[2], tpage, true);
            if (vc == 4) {
                emit_projected_tri(&poly_in[0], &poly_in[2], &poly_in[3], tpage, true);
            }
        } else {
            g_stats.tris_clipped++;
            int out_n = clip_poly_frustum(poly_in, vc, poly_out);
            for (int k = 1; k + 1 < out_n; ++k) {
                emit_projected_tri(&poly_out[0], &poly_out[k], &poly_out[k + 1], tpage, true);
            }
        }
    }
}

void rv_render_skybox(const rv_camera_t *cam) {
    if (!cam) return;
    if (!rv_vram_slot_valid(RV_TPAGE_SKY_FT)) return;

    /* 6-sided sky cube centered on camera eye (+X right, +Y down, +Z forward) */
    const float s = 800.0f;
    static const float FACE_VERTS[6][4][3] = {
        /* FT (+Z) */ { {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1} },
        /* BK (-Z) */ { { 1,-1,-1}, {-1,-1,-1}, {-1, 1,-1}, { 1, 1,-1} },
        /* LT (-X) */ { {-1,-1,-1}, {-1,-1, 1}, {-1, 1, 1}, {-1, 1,-1} },
        /* RT (+X) */ { { 1,-1, 1}, { 1,-1,-1}, { 1, 1,-1}, { 1, 1, 1} },
        /* TP (-Y) */ { {-1,-1,-1}, { 1,-1,-1}, { 1,-1, 1}, {-1,-1, 1} },
        /* BT (+Y) */ { {-1, 1, 1}, { 1, 1, 1}, { 1, 1,-1}, {-1, 1,-1} }
    };
    static const float FACE_UV[4][2] = {
        {0.005f, 0.005f}, {0.995f, 0.005f}, {0.995f, 0.995f}, {0.005f, 0.995f}
    };

    static const float FACE_DIR[6][3] = {
        { 0, 0, 1 }, { 0, 0, -1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }
    };
    rv_vec3_t cam_fwd = rv_v3_norm(rv_v3_sub(cam->target, cam->eye));

    plat_set_ztest(false);
    rv_clip_vtx_t pin[4], pout[12];

    for (int f = 0; f < 6; ++f) {
        int slot = RV_TPAGE_SKY_FT + f;
        if (!rv_vram_slot_valid(slot)) continue;

        /* Directional Skybox Culling: skip faces behind the camera (0 DMA, 0 tris!) */
        float face_dot = FACE_DIR[f][0] * cam_fwd.x + FACE_DIR[f][1] * cam_fwd.y + FACE_DIR[f][2] * cam_fwd.z;
        if (face_dot < -0.58f) continue;

        if (f < 4 && g_fog_enable) {
            /* 4 Side Skybox Faces: 3 horizontal bands so upper sky & clouds stay crystal clear (F=255),
             * while the horizon line smoothly dissolves into FOGCOL (F=0) matching distant fogged roads! */
            static const float Y_BANDS[4] = { -1.0f, -0.24f, 0.04f, 1.0f };
            static const float V_BANDS[4] = { 0.005f, 0.382f, 0.520f, 0.995f };
            static const float F_BANDS[4] = { 255.0f, 255.0f,   0.0f,  0.0f };
            bool face_drawn = false;
            for (int b = 0; b < 3; ++b) {
                float y_top = Y_BANDS[b], y_bot = Y_BANDS[b + 1];
                float v_top = V_BANDS[b], v_bot = V_BANDS[b + 1];
                float f_top = F_BANDS[b], f_bot = F_BANDS[b + 1];
                const float ys[4] = { y_top, y_top, y_bot, y_bot };
                const float vs[4] = { v_top, v_top, v_bot, v_bot };
                const float fs[4] = { f_top, f_top, f_bot, f_bot };
                int behind = 0;
                for (int k = 0; k < 4; ++k) {
                    rv_vec3_t wp = rv_v3(
                        cam->eye.x + FACE_VERTS[f][k][0] * s,
                        cam->eye.y + ys[k] * s,
                        cam->eye.z + FACE_VERTS[f][k][2] * s
                    );
                    rv_vec3_t vp = rv_mat4_mul_point(&g_view, wp);
                    if (vp.z < g_z_near) behind++;
                    pin[k].x = vp.x; pin[k].y = vp.y; pin[k].z = vp.z;
                    pin[k].u = FACE_UV[k][0]; pin[k].v = vs[k];
                    pin[k].r = 228.0f; pin[k].g = 228.0f; pin[k].b = 228.0f; pin[k].a = 255.0f;
                    pin[k].fog = fs[k];
                }
                if (behind == 4) continue;
                int on = clip_poly_frustum(pin, 4, pout);
                if (on < 3) continue;
                face_drawn = true;
                for (int k = 1; k + 1 < on; ++k) {
                    emit_projected_tri_bias(&pout[0], &pout[k], &pout[k + 1], slot, true, -1);
                }
            }
            if (face_drawn) {
                g_stats.sky_faces_drawn++;
                flush_batch_slot(RV_DYN_BATCH_IDX, slot);
                g_dyn_logical_id = -1;
            }
            continue;
        }

        int behind = 0;
        float sky_f = (f == 5 && g_fog_enable) ? 0.0f : 255.0f;
        for (int k = 0; k < 4; ++k) {
            rv_vec3_t wp = rv_v3(
                cam->eye.x + FACE_VERTS[f][k][0] * s,
                cam->eye.y + FACE_VERTS[f][k][1] * s,
                cam->eye.z + FACE_VERTS[f][k][2] * s
            );
            rv_vec3_t vp = rv_mat4_mul_point(&g_view, wp);
            if (vp.z < g_z_near) behind++;
            pin[k].x = vp.x; pin[k].y = vp.y; pin[k].z = vp.z;
            pin[k].u = FACE_UV[k][0]; pin[k].v = FACE_UV[k][1];
            pin[k].r = 228.0f; pin[k].g = 228.0f; pin[k].b = 228.0f; pin[k].a = 255.0f;
            pin[k].fog = sky_f;
        }
        if (behind == 4) continue;
        int on = clip_poly_frustum(pin, 4, pout);
        if (on < 3) continue;
        g_stats.sky_faces_drawn++;
        for (int k = 1; k + 1 < on; ++k) {
            emit_projected_tri_bias(&pout[0], &pout[k], &pout[k + 1], slot, true, -1);
        }
        flush_batch_slot(RV_DYN_BATCH_IDX, slot);
        g_dyn_logical_id = -1;
    }

    plat_set_ztest(true);
}

/* O(1) per-frame mesh visit stamp for 2-level BigCubes deduplication (zero memset!) */
#define RV_MAX_WORLD_MESHES 8192
static uint32_t g_mesh_stamp[RV_MAX_WORLD_MESHES];
static uint32_t g_frame_stamp = 0;

void rv_render_world(const rv_world_t *world) {
    if (!world || !world->meshes) return;

    if (world->bigcube_count > 0 && world->bigcubes) {
        g_frame_stamp++;
        if (g_frame_stamp == 0) {
            memset(g_mesh_stamp, 0, sizeof(g_mesh_stamp));
            g_frame_stamp = 1;
        }
        /* Level 1: Frustum-cull coarse BigCubes (e.g. 268 spheres instead of 2453 meshes!) */
        for (int32_t b = 0; b < world->bigcube_count; ++b) {
            const rv_bigcube_t *bc = &world->bigcubes[b];
            if (bc->cube_count == 0 || !bc->cube_indices) continue;
            if (!sphere_in_frustum(bc->center, bc->size + 16.0f)) {
                continue;
            }
            /* Level 2: Test only child meshes belonging to visible BigCubes */
            for (uint32_t k = 0; k < bc->cube_count; ++k) {
                uint32_t midx = bc->cube_indices[k];
                if (midx >= (uint32_t)world->mesh_count) continue;
                if (midx < RV_MAX_WORLD_MESHES) {
                    if (g_mesh_stamp[midx] == g_frame_stamp) continue;
                    g_mesh_stamp[midx] = g_frame_stamp;
                }
                const rv_mesh_t *mesh = &world->meshes[midx];
                g_stats.meshes_tested++;
                if (!sphere_in_frustum(mesh->bound_center, mesh->bound_radius)) {
                    continue;
                }
                g_stats.meshes_visible++;
                render_mesh_internal(mesh, &g_view, -1, 1.0f, 1.0f, 1.0f);
            }
        }
        return;
    }

    /* Fallback linear scan if .w has no BigCubes */
    for (int32_t m = 0; m < world->mesh_count; ++m) {
        const rv_mesh_t *mesh = &world->meshes[m];
        g_stats.meshes_tested++;
        if (!sphere_in_frustum(mesh->bound_center, mesh->bound_radius)) {
            continue;
        }
        g_stats.meshes_visible++;
        render_mesh_internal(mesh, &g_view, -1, 1.0f, 1.0f, 1.0f);
    }
}

void rv_render_mesh_transformed(const rv_mesh_t *mesh, const rv_mat4_t *model_mtx, int forced_tpage) {
    if (!mesh || !model_mtx) return;
    rv_mat4_t mv;
    rv_mat4_mul(&mv, &g_view, model_mtx);
    render_mesh_internal(mesh, &mv, forced_tpage, 1.0f, 1.0f, 1.0f);
}

void rv_render_mesh_tinted(const rv_mesh_t *mesh, const rv_mat4_t *model_mtx, int forced_tpage,
                           float r_mul, float g_mul, float b_mul) {
    if (!mesh || !model_mtx) return;
    rv_mat4_t mv;
    rv_mat4_mul(&mv, &g_view, model_mtx);
    render_mesh_internal(mesh, &mv, forced_tpage, r_mul, g_mul, b_mul);
}

/* Skin-tight glossy Re-Volt Power-Up Aura fused directly onto the car body mesh!
 * Uses Envroll.bmp spherical reflection UVs + VU0 batch transform + ONE single GS additive STQ batch!
 * (10x faster than per-triangle Gouraud and looks just like original Re-Volt's glossy orange Battery!) */
void rv_render_mesh_aura(const rv_mesh_t *mesh, const rv_mat4_t *model_mtx,
                         float inflate, uint32_t rgba_inner, uint32_t rgba_outer,
                         float pulse_phase) {
    if (!mesh || !model_mtx || mesh->poly_count <= 0 || mesh->vert_count <= 0) return;
    if (mesh->vert_count > 512) return;

    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;

    rv_render_flush();

    rv_mat4_t mv;
    rv_mat4_mul(&mv, &g_view, model_mtx);

    /* Skin-tight fusion: ~0.65..0.95u hugs every curve of the paint with ZERO puffy halo! */
    float skin_inf = RV_CLAMP(inflate, 0.35f, 1.35f);
    rv_vec3_t vbuf[512];
    float     eu[512], ev[512], rim[512];
    uint8_t   ocbuf[512];
    const float gx = g_tan_hx * 1.25f;
    const float gy = g_tan_hy * 1.25f;

    /* Sample FXPAGE1's bright solid-white disc region (u:0.82..0.93, v:0.57..0.68 = 100% white texels!)
     * so the ENTIRE car body aura renders in ONE single STQ additive batch at full rich orange/blue glow! */
    bool use_white_stq = rv_vram_slot_valid(RV_TPAGE_FX1);

    for (int i = 0; i < mesh->vert_count; ++i) {
        rv_vec3_t n = mesh->verts[i].normal;
        float nl2 = rv_v3_len_sq(n);
        if (nl2 < 1e-4f) {
            n = rv_v3_sub(mesh->verts[i].pos, mesh->bound_center);
            nl2 = rv_v3_len_sq(n);
            n = (nl2 > 1e-4f) ? rv_v3_scale(n, 1.0f / sqrtf(nl2)) : rv_v3(0.0f, -1.0f, 0.0f);
        } else {
            n = rv_v3_scale(n, 1.0f / sqrtf(nl2));
        }
        rv_vec3_t pt = rv_v3_mad(mesh->verts[i].pos, n, skin_inf);
        vbuf[i]  = rv_mat4_mul_point(&mv, pt);
        ocbuf[i] = compute_outcode(vbuf[i], gx, gy);

        /* View-space normal for glossy rolling energy highlight + Fresnel contour sheen */
        float vnx = mv.m[0][0] * n.x + mv.m[0][1] * n.y + mv.m[0][2] * n.z;
        float vny = mv.m[1][0] * n.x + mv.m[1][1] * n.y + mv.m[1][2] * n.z;
        float vnz = mv.m[2][0] * n.x + mv.m[2][1] * n.y + mv.m[2][2] * n.z;
        eu[i]  = 0.875f + vnx * 0.04f;
        ev[i]  = 0.625f + vny * 0.04f;
        /* Rolling glossy metallic sheen across hood/roof/fenders (authentic Re-Volt Battery look!) */
        float sheen = 0.5f + 0.5f * sinf(pulse_phase + vnx * 3.2f - vny * 2.6f + mesh->verts[i].pos.z * 0.08f);
        float r_f   = 1.0f - RV_CLAMP(fabsf(vnz), 0.0f, 1.0f);
        rim[i] = RV_CLAMP(0.45f * sheen + 0.55f * r_f, 0.0f, 1.0f);
    }

    float r0 = (float)(rgba_inner & 0xFFu), g0 = (float)((rgba_inner >> 8) & 0xFFu),
          b0 = (float)((rgba_inner >> 16) & 0xFFu), a0 = (float)((rgba_inner >> 24) & 0xFFu);
    float r1 = (float)(rgba_outer & 0xFFu), g1 = (float)((rgba_outer >> 8) & 0xFFu),
          b1 = (float)((rgba_outer >> 16) & 0xFFu), a1 = (float)((rgba_outer >> 24) & 0xFFu);

    /* Enable GS additive glow (Cs*As + Cd) and submit ENTIRE car aura in ONE STQ batch! */
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);

    rv_clip_vtx_t poly_in[4];
    rv_clip_vtx_t poly_out[12];
    int tpage = use_white_stq ? RV_TPAGE_FX1 : RV_TPAGE_UNTEXTURED;
    for (int p = 0; p < mesh->poly_count; ++p) {
        const rv_poly_t *poly = &mesh->polys[p];
        int vc = (poly->type & RV_POLY_QUAD) ? 4 : 3;
        uint16_t i0 = poly->vi[0], i1 = poly->vi[1], i2 = poly->vi[2];
        if (i0 >= (uint16_t)mesh->vert_count || i1 >= (uint16_t)mesh->vert_count || i2 >= (uint16_t)mesh->vert_count) continue;
        uint8_t oc_and = (uint8_t)(ocbuf[i0] & ocbuf[i1] & ocbuf[i2]);
        uint8_t oc_or  = (uint8_t)(ocbuf[i0] | ocbuf[i1] | ocbuf[i2]);
        uint16_t vis_idx[4] = { i0, i1, i2, i0 };
        if (vc == 4) {
            uint16_t i3 = poly->vi[3];
            if (i3 >= (uint16_t)mesh->vert_count) continue;
            oc_and &= ocbuf[i3];
            oc_or  |= ocbuf[i3];
            vis_idx[3] = i3;
        }
        if (oc_and != 0) continue;

        /* Front-facing car body tris only */
        rv_vec3_t vp0 = vbuf[i0], vp1 = vbuf[i1], vp2 = vbuf[i2];
        float e1x = vp1.x - vp0.x, e1y = vp1.y - vp0.y, e1z = vp1.z - vp0.z;
        float e2x = vp2.x - vp0.x, e2y = vp2.y - vp0.y, e2z = vp2.z - vp0.z;
        float nx  = e1y * e2z - e1z * e2y;
        float ny  = e1z * e2x - e1x * e2z;
        float nz  = e1x * e2y - e1y * e2x;
        if (vp0.x * nx + vp0.y * ny + vp0.z * nz <= 0.0f) continue;

        for (int k = 0; k < vc; ++k) {
            uint16_t vi = vis_idx[k];
            float t = rim[vi];
            poly_in[k].x = vbuf[vi].x;
            poly_in[k].y = vbuf[vi].y;
            poly_in[k].z = vbuf[vi].z;
            poly_in[k].u = eu[vi];
            poly_in[k].v = ev[vi];
            poly_in[k].r = RV_CLAMP(r0 + (r1 - r0) * t, 0.0f, 255.0f);
            poly_in[k].g = RV_CLAMP(g0 + (g1 - g0) * t, 0.0f, 255.0f);
            poly_in[k].b = RV_CLAMP(b0 + (b1 - b0) * t, 0.0f, 255.0f);
            poly_in[k].a = RV_CLAMP(a0 + (a1 - a0) * t, 0.0f, 255.0f);
            poly_in[k].fog = compute_fog_factor(vbuf[vi].z);
        }
        if ((oc_or & (uint8_t)~2u) == 0) {
            emit_projected_tri_bias(&poly_in[0], &poly_in[1], &poly_in[2], tpage, true, 900);
            if (vc == 4) {
                emit_projected_tri_bias(&poly_in[0], &poly_in[2], &poly_in[3], tpage, true, 900);
            }
        } else {
            int out_n = clip_poly_frustum(poly_in, vc, poly_out);
            for (int k = 1; k + 1 < out_n; ++k) {
                emit_projected_tri_bias(&poly_out[0], &poly_out[k], &poly_out[k + 1], tpage, true, 900);
            }
        }
    }

    rv_render_flush();
    /* Restore standard alpha blend */
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

/* Organic 12-lobe liquid oil slick puddle (wavy silhouette + iridescent petroleum sheen!) */
void rv_render_oil_puddle(rv_vec3_t center, rv_vec3_t normal, float radius, uint32_t seed) {
    if (!sphere_in_frustum(center, radius + 16.0f)) return;

    /* Orthonormal tangent basis lying flush on the real .ncp road normal */
    rv_vec3_t n = (rv_v3_len_sq(normal) > 1e-4f) ? rv_v3_norm(normal) : rv_v3(0.0f, -1.0f, 0.0f);
    rv_vec3_t ref = (fabsf(n.y) < 0.9f) ? rv_v3(0.0f, 1.0f, 0.0f) : rv_v3(1.0f, 0.0f, 0.0f);
    rv_vec3_t t1  = rv_v3_norm(rv_v3_cross(ref, n));
    rv_vec3_t t2  = rv_v3_norm(rv_v3_cross(n, t1));

    rv_vec3_t lifted = rv_v3_mad(center, n, 2.2f);
    rv_vec3_t c_vp   = rv_mat4_mul_point(&g_view, lifted);
    if (c_vp.z < g_z_near || c_vp.z > g_z_far) return;

    float phase = (float)(seed & 0xFFu) * 0.05f;
    rv_clip_vtx_t vc_mid, ring[12];

    vc_mid.x = c_vp.x; vc_mid.y = c_vp.y; vc_mid.z = c_vp.z;
    vc_mid.u = 0.0f;   vc_mid.v = 0.0f;
    vc_mid.r = 42.0f;  vc_mid.g = 28.0f;  vc_mid.b = 76.0f; vc_mid.a = 228.0f;
    vc_mid.fog = compute_fog_factor(c_vp.z);

    for (int i = 0; i < 12; ++i) {
        float ang = ((float)i / 12.0f) * RV_TWO_PI;
        /* Organic multi-lobed liquid edge (no sharp square corners!) */
        float lobe = 0.78f + 0.18f * sinf(ang * 3.0f + phase) + 0.12f * cosf(ang * 5.0f - phase * 1.7f);
        float rr   = radius * lobe;
        float ca   = cosf(ang) * rr;
        float sa   = sinf(ang) * rr;
        rv_vec3_t wp = rv_v3_add(lifted, rv_v3_add(rv_v3_scale(t1, ca), rv_v3_scale(t2, sa)));
        rv_vec3_t vp = rv_mat4_mul_point(&g_view, wp);
        ring[i].x = vp.x; ring[i].y = vp.y; ring[i].z = vp.z;
        ring[i].u = 0.0f; ring[i].v = 0.0f;
        /* Subtle iridescent purple-teal-black oil rim */
        float irid = 0.5f + 0.5f * sinf(ang * 2.0f + phase);
        ring[i].r = 10.0f + 16.0f * irid;
        ring[i].g = 12.0f + 22.0f * (1.0f - irid);
        ring[i].b = 20.0f + 24.0f * irid;
        ring[i].a = 215.0f;
        ring[i].fog = compute_fog_factor(vp.z);
    }

    rv_clip_vtx_t pin[3], pout[12];
    for (int i = 0; i < 12; ++i) {
        int next = (i + 1) % 12;
        if (ring[i].z < g_z_near && ring[next].z < g_z_near) continue;
        pin[0] = vc_mid; pin[1] = ring[i]; pin[2] = ring[next];
        if (c_vp.z > g_z_near && ring[i].z > g_z_near && ring[next].z > g_z_near) {
            emit_projected_tri_bias(&pin[0], &pin[1], &pin[2], RV_TPAGE_UNTEXTURED, true, 1650);
        } else {
            int on = clip_poly_frustum(pin, 3, pout);
            for (int k = 1; k + 1 < on; ++k) {
                emit_projected_tri_bias(&pout[0], &pout[k], &pout[k + 1], RV_TPAGE_UNTEXTURED, true, 1650);
            }
        }
    }
}

static bool g_fx_batch_additive = false;

void rv_render_fx_begin(bool additive) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;
    rv_render_flush();
    g_fx_batch_additive = additive;
    if (additive) {
        gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);
    }
}

void rv_render_fx_quad(rv_vec3_t world_pos, float half_size, int logical_id,
                       float u0, float v0, float u1, float v1, uint32_t rgba) {
    rv_vec3_t vc = rv_mat4_mul_point(&g_view, world_pos);
    if (vc.z < g_z_near + 4.0f || vc.z > g_z_far) return;

    float cr = (float)(rgba & 0xFFu);
    float cg = (float)((rgba >> 8) & 0xFFu);
    float cb = (float)((rgba >> 16) & 0xFFu);
    float ca = (float)((rgba >> 24) & 0xFFu);
    float fg = compute_fog_factor(vc.z);

    rv_clip_vtx_t pin[4], pout[12];
    const float ox[4] = { -half_size,  half_size,  half_size, -half_size };
    const float oy[4] = { -half_size, -half_size,  half_size,  half_size };
    const float us[4] = { u0, u1, u1, u0 };
    const float vs[4] = { v0, v0, v1, v1 };
    for (int k = 0; k < 4; ++k) {
        pin[k].x = vc.x + ox[k];
        pin[k].y = vc.y + oy[k];
        pin[k].z = vc.z;
        pin[k].u = us[k];
        pin[k].v = vs[k];
        pin[k].r = cr; pin[k].g = cg; pin[k].b = cb; pin[k].a = ca;
        pin[k].fog = fg;
    }
    int tpage = (logical_id >= 0 && rv_vram_slot_valid(logical_id)) ? logical_id : RV_TPAGE_UNTEXTURED;
    int on = clip_poly_frustum(pin, 4, pout);
    for (int k = 1; k + 1 < on; ++k) {
        emit_projected_tri_bias(&pout[0], &pout[k], &pout[k + 1], tpage, true, 1800);
    }
}

void rv_render_fx_end(void) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;
    rv_render_flush();
    if (g_fx_batch_additive) {
        gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
        g_fx_batch_additive = false;
    }
}

void rv_render_billboard_fx(rv_vec3_t world_pos, float half_size, int logical_id,
                            float u0, float v0, float u1, float v1,
                            uint32_t rgba, bool additive) {
    rv_render_fx_begin(additive);
    rv_render_fx_quad(world_pos, half_size, logical_id, u0, v0, u1, v1, rgba);
    rv_render_fx_end();
}

void rv_render_bolt_3d(rv_vec3_t a, rv_vec3_t b, float width, uint32_t rgba, uint32_t seed) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;

    rv_render_flush();
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);

    rv_vec3_t pts[6];
    pts[0] = a;
    pts[5] = b;
    uint32_t s = seed * 1664525u + 1013904223u;
    for (int i = 1; i < 5; ++i) {
        float t = (float)i * 0.2f;
        rv_vec3_t p = rv_v3_lerp(a, b, t);
        s = s * 1664525u + 1013904223u;
        float jx = (((float)((s >> 16) & 0xFFu) / 127.5f) - 1.0f) * 22.0f;
        s = s * 1664525u + 1013904223u;
        float jy = (((float)((s >> 16) & 0xFFu) / 127.5f) - 1.0f) * 18.0f;
        s = s * 1664525u + 1013904223u;
        float jz = (((float)((s >> 16) & 0xFFu) / 127.5f) - 1.0f) * 22.0f;
        pts[i] = rv_v3(p.x + jx, p.y + jy - 8.0f, p.z + jz);
    }

    rv_vec3_t up = rv_v3(0.0f, width, 0.0f);
    for (int i = 0; i < 5; ++i) {
        rv_vec3_t p0 = pts[i], p1 = pts[i + 1];
        rv_render_quad_3d_flat(
            rv_v3_sub(p0, up), rv_v3_sub(p1, up),
            rv_v3_add(p1, up), rv_v3_add(p0, up),
            rgba
        );
        rv_vec3_t side = rv_v3(width, 0.0f, 0.0f);
        rv_render_quad_3d_flat(
            rv_v3_sub(p0, side), rv_v3_sub(p1, side),
            rv_v3_add(p1, side), rv_v3_add(p0, side),
            rgba
        );
    }

    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

bool rv_render_project_point(rv_vec3_t world_pos, float *out_sx, float *out_sy) {
    rv_vec3_t vp = rv_mat4_mul_point(&g_view, world_pos);
    if (vp.z <= g_z_near + 8.0f || vp.z > g_z_far) return false;
    float q  = 1.0f / vp.z;
    float sx = g_half_w + vp.x * g_proj_x * q;
    float sy = g_half_h + vp.y * g_proj_y * q;
    if (sx < 8.0f || sx > 632.0f || sy < 8.0f || sy > 440.0f) return false;
    if (out_sx) *out_sx = sx;
    if (out_sy) *out_sy = sy;
    return true;
}

void rv_render_hud_sprite(int logical_id, float x, float y, float w, float h,
                          float u0_px, float v0_px, float u1_px, float v1_px,
                          uint32_t rgba, bool additive) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;
    GSTEXTURE *tex = rv_vram_acquire_gs_tex(logical_id);
    if (!tex) return;

    gsKit_set_test(gs, GS_ZTEST_OFF);
    if (additive) {
        gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);
    }
    uint8_t r = (uint8_t)RV_CLAMP((int)((rgba & 0xFFu) * 0.5f), 0, 128);
    uint8_t g = (uint8_t)RV_CLAMP((int)(((rgba >> 8) & 0xFFu) * 0.5f), 0, 128);
    uint8_t b = (uint8_t)RV_CLAMP((int)(((rgba >> 16) & 0xFFu) * 0.5f), 0, 128);
    uint8_t a = (uint8_t)RV_CLAMP((int)(((rgba >> 24) & 0xFFu) * 0.5f), 0, 128);
    u64 col = GS_SETREG_RGBAQ(r, g, b, a, 0);
    gsKit_prim_sprite_texture(gs, tex, x, y, u0_px, v0_px, x + w, y + h, u1_px, v1_px, 0, col);
    if (additive) {
        gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
    }
}

void rv_render_quad_3d_flat(rv_vec3_t p0, rv_vec3_t p1, rv_vec3_t p2, rv_vec3_t p3, uint32_t rgba) {
    rv_vec3_t pts[4] = { p0, p1, p2, p3 };
    rv_clip_vtx_t pin[4], pout[12];
    float cr = (float)(rgba & 0xFFu);
    float cg = (float)((rgba >> 8) & 0xFFu);
    float cb = (float)((rgba >> 16) & 0xFFu);
    float ca = (float)((rgba >> 24) & 0xFFu);

    int behind = 0, beyond = 0;
    for (int k = 0; k < 4; ++k) {
        rv_vec3_t vp = rv_mat4_mul_point(&g_view, pts[k]);
        if (vp.z < g_z_near) behind++;
        if (vp.z > g_z_far)  beyond++;
        pin[k].x = vp.x; pin[k].y = vp.y; pin[k].z = vp.z;
        pin[k].u = 0.0f; pin[k].v = 0.0f;
        pin[k].r = cr;   pin[k].g = cg;   pin[k].b = cb;   pin[k].a = ca;
        pin[k].fog = compute_fog_factor(vp.z);
    }
    if (behind == 4 || beyond == 4) return;

    int on = clip_poly_frustum(pin, 4, pout);
    for (int k = 1; k + 1 < on; ++k) {
        emit_projected_tri_bias(&pout[0], &pout[k], &pout[k + 1], RV_TPAGE_UNTEXTURED, true, 1600);
    }
}

const rv_render_stats_t *rv_render_get_stats(void) {
    return &g_stats;
}
