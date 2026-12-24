#include "common/rv_types.h"
#include "common/rv_math.h"
#include "common/rv_arena.h"
#include "formats/rv_formats.h"
#include "render/rv_vram.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define CHECK(cond, msg) do { \
    g_tests_run++; \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_tests_failed++; \
    } \
} while (0)

static void wr_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_f32(uint8_t *p, float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    wr_u32(p, u);
}

static void test_synthetic_prm(rv_arena_t *arena) {
    uint8_t buf[4 + 60 + 3 * 24];
    memset(buf, 0, sizeof(buf));
    wr_u16(buf + 0, 1); /* 1 poly */
    wr_u16(buf + 2, 3); /* 3 verts */

    uint8_t *pp = buf + 4;
    wr_u16(pp + 0, RV_POLY_DOUBLE_SIDED);
    wr_u16(pp + 2, 2); /* tpage 2 */
    wr_u16(pp + 4, 0); wr_u16(pp + 6, 1); wr_u16(pp + 8, 2);
    wr_u32(pp + 12, 0xFF112233u); /* BGRA -> R=0x11, G=0x22, B=0x33, A=0xFF */
    wr_f32(pp + 28, 0.25f); wr_f32(pp + 32, 0.75f);

    uint8_t *vp = buf + 64;
    wr_f32(vp + 0,  -10.0f); wr_f32(vp + 4,  0.0f); wr_f32(vp + 8,  0.0f);
    wr_f32(vp + 24,  10.0f); wr_f32(vp + 28, 0.0f); wr_f32(vp + 32, 0.0f);
    wr_f32(vp + 48,   0.0f); wr_f32(vp + 52, 0.0f); wr_f32(vp + 56, 20.0f);

    rv_prm_t prm;
    CHECK(rv_parse_prm(buf, sizeof(buf), arena, &prm), "parse synthetic PRM");
    CHECK(prm.mesh.poly_count == 1 && prm.mesh.vert_count == 3, "PRM counts");
    CHECK(prm.mesh.polys[0].tpage == 2, "PRM tpage");
    CHECK((prm.mesh.polys[0].color[0] & 0xFFu) == 0x11u, "PRM color R");
    CHECK(((prm.mesh.polys[0].color[0] >> 8) & 0xFFu) == 0x22u, "PRM color G");
    CHECK(((prm.mesh.polys[0].color[0] >> 16) & 0xFFu) == 0x33u, "PRM color B");
    CHECK(fabsf(prm.mesh.polys[0].u[0] - 0.25f) < 1e-5f, "PRM U");
    CHECK(fabsf(prm.mesh.bbox[0] - (-10.0f)) < 1e-4f, "PRM xmin");
    CHECK(fabsf(prm.mesh.bbox[5] - 20.0f) < 1e-4f, "PRM zmax");
    CHECK(prm.mesh.bound_radius > 10.0f, "PRM bound_radius");

    /* Truncated input must fail cleanly */
    CHECK(!rv_parse_prm(buf, 20, arena, &prm), "truncated PRM rejected");
}

static void test_synthetic_world(rv_arena_t *arena) {
    /* 1 mesh (44 + 60 + 3*24 = 176) + 4 mesh_count + 4 bigcube_count + 24 bigcube = 208 */
    uint8_t buf[208];
    memset(buf, 0, sizeof(buf));
    size_t off = 0;
    wr_u32(buf + off, 1); off += 4;
    wr_f32(buf + off + 0, 100.0f);
    wr_f32(buf + off + 12, 50.0f);
    wr_u16(buf + off + 40, 1);
    wr_u16(buf + off + 42, 3);
    off += 44;
    wr_u16(buf + off + 0, 0);
    wr_u16(buf + off + 2, 0);
    wr_u16(buf + off + 4, 0); wr_u16(buf + off + 6, 1); wr_u16(buf + off + 8, 2);
    off += 60;
    wr_f32(buf + off + 0, 100.0f);
    off += 3 * 24;
    wr_u32(buf + off, 1); off += 4; /* 1 bigcube */
    wr_f32(buf + off + 0, 100.0f);
    wr_f32(buf + off + 12, 60.0f);
    wr_u32(buf + off + 16, 1);
    wr_u32(buf + off + 20, 0);

    rv_world_t world;
    CHECK(rv_parse_world(buf, sizeof(buf), arena, &world), "parse synthetic world");
    CHECK(world.mesh_count == 1 && world.total_polys == 1 && world.total_verts == 3, "world totals");
    CHECK(world.bigcube_count == 1 && world.bigcubes[0].cube_count == 1, "world bigcube");
    CHECK(fabsf(world.meshes[0].bound_center.x - 100.0f) < 1e-4f, "world sphere center");
    CHECK(!rv_parse_world(buf, 10, arena, &world), "truncated world rejected");
}

static void test_synthetic_ncp(rv_arena_t *arena) {
    /* 2 + 112 (1 poly) + 20 (grid hdr) + 4*(4 + 4) = 166 bytes */
    uint8_t buf[2 + 112 + 20 + 2 * 2 * 8];
    memset(buf, 0, sizeof(buf));
    wr_u16(buf + 0, 1);
    wr_u32(buf + 2, RV_NCP_QUAD);
    wr_u32(buf + 6, RV_MAT_ICE1);
    /* Face plane y = 0 pointing up (-Y in Re-Volt) */
    wr_f32(buf + 10 + 4, -1.0f);
    size_t off = 2 + 112;
    wr_f32(buf + off + 0, -100.0f); /* x_start */
    wr_f32(buf + off + 4, -100.0f); /* z_start */
    wr_f32(buf + off + 8, 2.0f);    /* nx */
    wr_f32(buf + off + 12, 2.0f);   /* nz */
    wr_f32(buf + off + 16, 100.0f); /* cell size */
    off += 20;
    for (int c = 0; c < 4; ++c) {
        wr_u32(buf + off, 1); off += 4;
        wr_u32(buf + off, 0); off += 4;
    }

    rv_ncp_t ncp;
    CHECK(rv_parse_ncp(buf, sizeof(buf), arena, &ncp), "parse synthetic NCP");
    CHECK(ncp.poly_count == 1 && ncp.polys[0].material == RV_MAT_ICE1, "NCP material");
    CHECK(ncp.has_grid && ncp.grid_x_size == 2 && ncp.grid_z_size == 2, "NCP grid");
    const rv_ncp_cell_t *cell = rv_ncp_get_cell(&ncp, 10.0f, 10.0f);
    CHECK(cell != NULL && cell->count == 1 && cell->indices[0] == 0, "NCP cell lookup");
    CHECK(rv_ncp_get_cell(&ncp, -500.0f, 0.0f) == NULL, "NCP out-of-bounds lookup NULL");
}

static void test_synthetic_text_and_textures(rv_arena_t *arena) {
    const char *inf =
        "; comment\n"
        "NAME 'Test Track'\n"
        "STARTPOS -100. 25. 300.\n"
        "STARTROT 0.25\n"
        "FARCLIP 18000\n"
        "FOGCOLOR 10 20 30\n";
    rv_track_inf_t ti;
    CHECK(rv_parse_track_inf(inf, strlen(inf), &ti), "parse synthetic .inf");
    CHECK(strcmp(ti.name, "Test Track") == 0, "inf NAME");
    CHECK(fabsf(ti.start_pos.x - (-100.0f)) < 1e-3f && fabsf(ti.start_rot - 0.25f) < 1e-5f, "inf start");
    CHECK(ti.fog_color[0] == 10 && ti.fog_color[1] == 20 && ti.fog_color[2] == 30, "inf fog");

    const char *prm_txt =
        "{\nName \"Demo RC\"\nMODEL 0 \"cars\\rc\\body.prm\"\n"
        "TopSpeed 35.5\nSteerRate 3.2\n"
        "BODY { Mass 1.5 Grip 0.02 }\n"
        "WHEEL 0 { ModelNum 1 Offset1 -18.0 7.0 42.0 IsPresent TRUE IsPowered TRUE IsTurnable TRUE Radius 10.0 }\n"
        "}\n";
    rv_car_params_t cp;
    CHECK(rv_parse_car_params(prm_txt, strlen(prm_txt), &cp), "parse synthetic parameters.txt");
    CHECK(strcmp(cp.name, "Demo RC") == 0, "car name");
    CHECK(fabsf(cp.mass - 1.5f) < 1e-4f && fabsf(cp.top_speed - 35.5f) < 1e-4f, "car mass/speed");
    CHECK(cp.wheels[0].is_present && cp.wheels[0].is_turnable && fabsf(cp.wheels[0].radius - 10.0f) < 1e-4f, "wheel 0");

    /* Synthetic 2x2 24-bit BMP (stride=8 bytes per row -> 16 bytes pixels) */
    uint8_t bmp[54 + 16];
    memset(bmp, 0, sizeof(bmp));
    bmp[0] = 'B'; bmp[1] = 'M';
    wr_u32(bmp + 10, 54);
    wr_u32(bmp + 14, 40);
    wr_u32(bmp + 18, 2);
    wr_u32(bmp + 22, 2);
    wr_u16(bmp + 26, 1);
    wr_u16(bmp + 28, 24);
    /* Bottom row (y=1): pixel(0,1)=black color-key, pixel(1,1)=red (BGR: 0,0,255) */
    bmp[54 + 3] = 0; bmp[54 + 4] = 0; bmp[54 + 5] = 255;
    rv_tex_t tex;
    CHECK(rv_parse_bmp24_to_rgba(bmp, sizeof(bmp), arena, &tex), "parse synthetic BMP");
    CHECK(tex.width == 2 && tex.height == 2 && tex.has_colorkey == 1, "BMP dims & colorkey");
    CHECK(tex.pixels[4 * 2 + 3] == 0, "BMP pixel(0,1) transparent");
    CHECK(tex.pixels[4 * 3 + 0] == 255 && tex.pixels[4 * 3 + 3] == 255, "BMP pixel(1,1) opaque red");

    /* Synthetic 4x4 .r2t */
    uint8_t r2t[16 + 1024 + 16];
    memset(r2t, 0, sizeof(r2t));
    wr_u32(r2t + 0, RV_R2T_MAGIC);
    wr_u16(r2t + 4, 4);
    wr_u16(r2t + 6, 4);
    r2t[8] = 3;
    rv_tex_t rtex;
    CHECK(rv_parse_r2t(r2t, sizeof(r2t), arena, &rtex), "parse synthetic R2T");
    CHECK(rtex.is_indexed == 1 && rtex.width == 4 && rtex.height == 4, "R2T metadata");
}

static uint8_t *load_host_file(const char *path, size_t *out_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    *out_sz = rd;
    return buf;
}

static void test_real_assets(const char *assets_root) {
    static uint8_t big_mem[12 * 1024 * 1024];
    rv_arena_t arena;
    rv_arena_init(&arena, big_mem, sizeof(big_mem));

    char path[512];
    size_t sz = 0;

    /* 1. Toys in the Hood (.inf, .w, .ncp, .bmp) */
    snprintf(path, sizeof(path), "%s/levels/nhood1/Nhood1.inf", assets_root);
    uint8_t *inf_raw = load_host_file(path, &sz);
    CHECK(inf_raw != NULL, "read real Nhood1.inf");
    rv_track_inf_t inf;
    if (inf_raw) {
        CHECK(rv_parse_track_inf((const char *)inf_raw, sz, &inf), "parse real Nhood1.inf");
        CHECK(strstr(inf.name, "Toys in the Hood") != NULL, "real Nhood1 name");
        free(inf_raw);
    }

    snprintf(path, sizeof(path), "%s/levels/nhood1/Nhood1.w", assets_root);
    uint8_t *w_raw = load_host_file(path, &sz);
    CHECK(w_raw != NULL, "read real Nhood1.w");
    rv_world_t world;
    if (w_raw) {
        CHECK(rv_parse_world(w_raw, sz, &arena, &world), "parse real Nhood1.w");
        CHECK(world.mesh_count == 2453 && world.total_polys == 5860, "real Nhood1 counts");
        CHECK(world.bigcube_count == 268, "real Nhood1 bigcubes");
        bool all_vi_valid = true;
        for (int m = 0; m < world.mesh_count; ++m) {
            const rv_mesh_t *mesh = &world.meshes[m];
            for (int p = 0; p < mesh->poly_count; ++p) {
                int vc = (mesh->polys[p].type & RV_POLY_QUAD) ? 4 : 3;
                for (int k = 0; k < vc; ++k) {
                    if (mesh->polys[p].vi[k] >= (uint16_t)mesh->vert_count) {
                        all_vi_valid = false;
                    }
                }
            }
        }
        CHECK(all_vi_valid, "all Nhood1.w vertex indices valid");
        printf("[INFO] Real Nhood1.w: %d meshes, %u polys, %u verts, %d bigcubes (arena used: %.1f KB)\n",
               world.mesh_count, world.total_polys, world.total_verts, world.bigcube_count,
               (double)arena.used / 1024.0);
        free(w_raw);
    }

    snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.ncp", assets_root);
    uint8_t *ncp_raw = load_host_file(path, &sz);
    CHECK(ncp_raw != NULL, "read real nhood1.ncp");
    rv_ncp_t ncp;
    if (ncp_raw) {
        CHECK(rv_parse_ncp(ncp_raw, sz, &arena, &ncp), "parse real nhood1.ncp");
        CHECK(ncp.poly_count == 1383 && ncp.has_grid, "real nhood1.ncp grid");
        const rv_ncp_cell_t *start_cell = rv_ncp_get_cell(&ncp, inf.start_pos.x, inf.start_pos.z);
        CHECK(start_cell != NULL && start_cell->count > 0, "Nhood1 STARTPOS sits inside NCP grid cell");
        printf("[INFO] Real nhood1.ncp: %u polys, grid %dx%d (cell=%.0f), start cell polys=%u\n",
               ncp.poly_count, ncp.grid_x_size, ncp.grid_z_size, (double)ncp.grid_cell_size,
               start_cell ? start_cell->count : 0u);
        free(ncp_raw);
    }

    /* 2. RC Bandit (Parameters.txt, body.prm, wheelfl.prm, Car.BMP) */
    snprintf(path, sizeof(path), "%s/cars/rc/Parameters.txt", assets_root);
    uint8_t *par_raw = load_host_file(path, &sz);
    CHECK(par_raw != NULL, "read real RC Parameters.txt");
    if (par_raw) {
        rv_car_params_t cp;
        CHECK(rv_parse_car_params((const char *)par_raw, sz, &cp), "parse real RC Parameters.txt");
        CHECK(strcmp(cp.name, "RC Bandit") == 0, "real RC Bandit name");
        CHECK(cp.wheels[0].is_present && cp.wheels[3].is_present, "real RC Bandit 4 wheels");
        printf("[INFO] Real car: '%s', top_speed=%.1f, mass=%.2f, w0_r=%.1f\n",
               cp.name, (double)cp.top_speed, (double)cp.mass, (double)cp.wheels[0].radius);
        free(par_raw);
    }

    snprintf(path, sizeof(path), "%s/cars/rc/body.prm", assets_root);
    uint8_t *body_raw = load_host_file(path, &sz);
    CHECK(body_raw != NULL, "read real RC body.prm");
    if (body_raw) {
        rv_prm_t body;
        CHECK(rv_parse_prm(body_raw, sz, &arena, &body), "parse real RC body.prm");
        CHECK(body.mesh.poly_count == 137 && body.mesh.vert_count == 100, "real RC body counts");
        free(body_raw);
    }

    snprintf(path, sizeof(path), "%s/cars/rc/wheelfl.prm", assets_root);
    uint8_t *whl_raw = load_host_file(path, &sz);
    CHECK(whl_raw != NULL, "read real RC wheelfl.prm");
    if (whl_raw) {
        rv_prm_t whl;
        CHECK(rv_parse_prm(whl_raw, sz, &arena, &whl), "parse real RC wheelfl.prm (LOD0)");
        CHECK(whl.mesh.poly_count == 44 && whl.mesh.vert_count == 38, "real RC wheel LOD0 counts");
        free(whl_raw);
    }

    snprintf(path, sizeof(path), "%s/cars/rc/Car.BMP", assets_root);
    uint8_t *bmp_raw = load_host_file(path, &sz);
    CHECK(bmp_raw != NULL, "read real RC Car.BMP");
    if (bmp_raw) {
        rv_tex_t tex;
        CHECK(rv_parse_bmp24_to_rgba(bmp_raw, sz, &arena, &tex), "parse real RC Car.BMP");
        CHECK(tex.width == 256 && tex.height == 256, "real Car.BMP 256x256");
        free(bmp_raw);
    }

    /* 3. v0.5 Real Assets: .fan AI nodes, .fob pickups, Aerial/Pickup PRMs, RC sub-models & Pest Control */
    snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.fan", assets_root);
    uint8_t *fan_raw = load_host_file(path, &sz);
    CHECK(fan_raw != NULL, "read real nhood1.fan");
    if (fan_raw) {
        rv_fan_t fan;
        CHECK(rv_parse_fan(fan_raw, sz, &arena, &fan), "parse real nhood1.fan");
        CHECK(fan.count == 214 && fan.start_node == 10, "real nhood1.fan 214 nodes, start=10");
        CHECK(fan.nodes[10].next_link[0] >= 0 && fan.nodes[10].next_link[0] < fan.count, "real nhood1.fan valid link");
        /* Verify exact v0.7 +4/+8 offset fix: node 0 racing_line ~0.50, node 145 start_dist > 140000! */
        CHECK(fan.nodes[0].racing_line > 0.45f && fan.nodes[0].racing_line < 0.55f, "nhood1.fan node 0 racing_line == 0.50");
        CHECK(fan.nodes[145].racing_line > 0.30f && fan.nodes[145].racing_line < 0.45f && fan.nodes[145].start_dist > 140000.0f,
              "nhood1.fan +4 racing_line and +8 start_dist exact offsets");
        printf("[INFO] Real nhood1.fan: %d nodes, start=%d, dist=%.0f, n0_rline=%.2f\n",
               fan.count, fan.start_node, (double)fan.total_dist, (double)fan.nodes[0].racing_line);
        free(fan_raw);
    }

    snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.fob", assets_root);
    uint8_t *fob_raw = load_host_file(path, &sz);
    CHECK(fob_raw != NULL, "read real nhood1.fob");
    if (fob_raw) {
        rv_fob_t fob;
        CHECK(rv_parse_fob(fob_raw, sz, &arena, &fob), "parse real nhood1.fob");
        CHECK(fob.count == 62 && fob.pickup_count == 27, "real nhood1.fob 62 objects, 27 pickups");
        printf("[INFO] Real nhood1.fob: %d objects, %d pickups (oid=30)\n", fob.count, fob.pickup_count);
        free(fob_raw);
    }

    snprintf(path, sizeof(path), "%s/cars/misc/Aerial.m", assets_root);
    uint8_t *aer_raw = load_host_file(path, &sz);
    CHECK(aer_raw != NULL, "read real Aerial.m");
    if (aer_raw) {
        rv_prm_t aer;
        CHECK(rv_parse_prm(aer_raw, sz, &arena, &aer) && aer.mesh.poly_count == 3, "parse real Aerial.m");
        free(aer_raw);
    }

    snprintf(path, sizeof(path), "%s/models/pickup.m", assets_root);
    uint8_t *pk_raw = load_host_file(path, &sz);
    CHECK(pk_raw != NULL, "read real models/pickup.m");
    if (pk_raw) {
        rv_prm_t pk;
        CHECK(rv_parse_prm(pk_raw, sz, &arena, &pk) && pk.mesh.poly_count == 45, "parse real pickup.m");
        free(pk_raw);
    }

    snprintf(path, sizeof(path), "%s/cars/rc/Parameters.txt", assets_root);
    uint8_t *rc2_raw = load_host_file(path, &sz);
    if (rc2_raw) {
        rv_car_params_t rc;
        CHECK(rv_parse_car_params((const char *)rc2_raw, sz, &rc), "parse RC Bandit v0.5 blocks");
        CHECK(rc.car_class == 0 && rc.has_aerial && rc.axle_model[0] == 9 && rc.spring_model[0] == 5 && rc.pin_model[0] == 13,
              "RC Bandit Electric + Aerial + Axle + Spring + Pin parsed");
        free(rc2_raw);
    }

    snprintf(path, sizeof(path), "%s/cars/tc3/parameters.txt", assets_root);
    uint8_t *pc_raw = load_host_file(path, &sz);
    CHECK(pc_raw != NULL, "read real Pest Control (tc3) parameters.txt");
    if (pc_raw) {
        rv_car_params_t pc;
        CHECK(rv_parse_car_params((const char *)pc_raw, sz, &pc), "parse Pest Control parameters.txt");
        CHECK(pc.car_class == 1 && pc.trans == 2 && pc.under_max > 0.90f && pc.under_rear < 900.0f,
              "Pest Control Glow + RWD + high UnderMax=0.95 + low UnderRear=734 parsed");
        free(pc_raw);
    }

    /* 4. v0.8 Unit Test: Dynamic GS VRAM LRU Cache (10 track + 8 cars + 2 FX pages = 20 <= 22 fixed slots!) */
    {
        static uint8_t  dummy_pix[64];
        static uint32_t dummy_clut[256];
        rv_vram_init();
        rv_vram_reset();

        rv_tex_t t256 = { 256, 256, 1, 1, dummy_pix, dummy_clut };
        rv_tex_t t128 = { 128, 128, 1, 0, dummy_pix, dummy_clut };
        for (int i = 0; i < 10; ++i) CHECK(rv_vram_register_tex(i, &t256), "LRU register track page");
        for (int i = 0; i < 6;  ++i) CHECK(rv_vram_register_tex(RV_TPAGE_SKY_FT + i, &t128), "LRU register sky face");
        for (int i = 0; i < 8;  ++i) CHECK(rv_vram_register_tex(RV_TPAGE_CAR_BASE + i, &t256), "LRU register 8 cars");
        CHECK(rv_vram_register_tex(RV_TPAGE_FX1, &t256), "LRU register FXPAGE1");
        CHECK(rv_vram_register_tex(RV_TPAGE_FX2, &t256), "LRU register FXPAGE2");
        CHECK(rv_vram_register_tex(RV_TPAGE_ENV, &t256), "LRU register ENVROLL");
        /* Plus 4 extra overflow slots (25 > 22 pool slots -> tests eviction!) */
        for (int i = 27; i < 31; ++i) CHECK(rv_vram_register_tex(i, &t256), "LRU register overflow textures");

        /* Frame 1: 10 track + 8 cars + 2 FX + 1 ENV = 21 textures <= 22 slots -> ZERO evictions! */
        rv_vram_begin_frame();
        for (int i = 0; i < 10; ++i) CHECK(rv_vram_acquire_slot(i) >= 0, "LRU acquire track page");
        for (int i = 0; i < 8;  ++i) CHECK(rv_vram_acquire_slot(RV_TPAGE_CAR_BASE + i) >= 0, "LRU acquire 8 cars");
        CHECK(rv_vram_acquire_slot(RV_TPAGE_FX1) >= 0, "LRU acquire FX1");
        CHECK(rv_vram_acquire_slot(RV_TPAGE_FX2) >= 0, "LRU acquire FX2");
        CHECK(rv_vram_acquire_slot(RV_TPAGE_ENV) >= 0, "LRU acquire ENVROLL");
        for (int i = 0; i < 3;  ++i) CHECK(rv_vram_acquire_slot(RV_TPAGE_SKY_FT + i) >= 0, "LRU acquire 3 visible sky faces");
        const rv_vram_stats_t *vs = rv_vram_get_stats();
        CHECK(vs->frame_misses == 24 && vs->frame_evictions == 0, "10 track + 8 cars + 2 FX + ENV fit with ZERO evictions in 22 slots");
        CHECK(rv_vram_used_bytes() / 1024u == 3738u, "GS VRAM strictly fixed at 3738/4096 KB (358 KB free!)");

        /* Frame 2: steady-state 10 track + 8 cars + 2 FX + ENV -> 100% CACHE HITS, 0 KB DMA! */
        rv_vram_begin_frame();
        for (int i = 0; i < 10; ++i) CHECK(rv_vram_acquire_slot(i) >= 0, "LRU hot track hit");
        for (int i = 0; i < 8;  ++i) CHECK(rv_vram_acquire_slot(RV_TPAGE_CAR_BASE + i) >= 0, "LRU hot 8-car hit");
        CHECK(rv_vram_acquire_slot(RV_TPAGE_FX1) >= 0 && rv_vram_acquire_slot(RV_TPAGE_FX2) >= 0 && rv_vram_acquire_slot(RV_TPAGE_ENV) >= 0,
              "LRU hot FX+ENV hit");
        vs = rv_vram_get_stats();
        CHECK(vs->frame_hits == 21 && vs->frame_misses == 0 && vs->frame_dma_bytes == 0,
              "8-car + FX + ENV steady-state achieves 100% hits and 0 KB DMA!");

        /* Frame 3: touch 4 overflow textures (25 > 22) -> clean LRU eviction of 3 oldest slots! */
        rv_vram_begin_frame();
        for (int i = 27; i < 31; ++i) CHECK(rv_vram_acquire_slot(i) >= 0, "LRU overflow evict");
        vs = rv_vram_get_stats();
        printf("[VRAM LRU] fixed=%u/4096KB | 8-car+FX+ENV steady=0KB DMA | overflow evictions=%u\n",
               rv_vram_used_bytes() / 1024u, vs->frame_evictions);
        CHECK(vs->frame_evictions == 3, "LRU cleanly evicted 3 oldest unseen slots on overflow");
    }

    /* 5. v0.8 Extra weapon models (ball.m, fuse.m, rings.m) */
    {
        static const char *EXTRA_MDLS[3] = { "models/ball.m", "models/fuse.m", "models/rings.m" };
        for (int i = 0; i < 3; ++i) {
            snprintf(path, sizeof(path), "%s/%s", assets_root, EXTRA_MDLS[i]);
            uint8_t *mraw = load_host_file(path, &sz);
            CHECK(mraw != NULL, "read real v0.8 weapon model");
            if (mraw) {
                rv_prm_t m;
                CHECK(rv_parse_prm(mraw, sz, &arena, &m) && m.mesh.poly_count > 0, "parse real v0.8 weapon model");
                free(mraw);
            }
        }
    }
}

int main(int argc, char **argv) {
    static uint8_t mem[512 * 1024];
    rv_arena_t arena;
    rv_arena_init(&arena, mem, sizeof(mem));

    test_synthetic_prm(&arena);
    test_synthetic_world(&arena);
    test_synthetic_ncp(&arena);
    test_synthetic_text_and_textures(&arena);

    if (argc >= 3 && strcmp(argv[1], "--assets") == 0) {
        test_real_assets(argv[2]);
    }

    printf("=== FORMAT TESTS: %d/%d PASSED ===\n", g_tests_run - g_tests_failed, g_tests_run);
    return g_tests_failed ? 1 : 0;
}
