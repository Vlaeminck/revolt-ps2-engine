#include "game/rv_game.h"
#include "game/rv_ai.h"
#include "game/rv_weapons.h"
#include "common/rv_types.h"
#include "common/rv_math.h"
#include "common/rv_arena.h"
#include "common/rv_profiler.h"
#include "platform/platform.h"
#include "platform/ps2/ps2_audio.h"
#include "formats/rv_formats.h"
#include "render/rv_vram.h"
#include "render/rv_render.h"
#include "physics/rv_physics.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define RV_MAX_TRACKS       32
#define RV_MAX_CARS         48
#define RV_MAX_INST_MODELS  64
#define RV_SUBMODEL_SLOTS   12 /* MODEL 5..16 -> index [model_num - 5] */
#define RV_MAX_SKIDS        128
#define RV_LEVEL_ARENA_SIZE (12u * 1024u * 1024u) /* 12 MB arena (leaves ~18 MB free in 32 MB EE RAM) */
#define RV_PERM_ARENA_SIZE  (256u * 1024u)

typedef struct {
    char id[24];
    char display_name[48];
    char category[12]; /* RACE, STUNT, BATTLE */
} rv_track_entry_t;

typedef struct {
    char  id[24];
    char  display_name[48];
    float top_speed;
    float acc;
    float mass;
    char  drive[8];     /* 4WD, FWD, RWD */
    char  fuel_cls[8];  /* ELEC, GLOW, SPEC */
    int   rating;       /* 0..4 */
} rv_car_entry_t;

typedef struct {
    rv_prm_t body;
    rv_prm_t wheels[4];
    bool     has_wheels[4];
    rv_prm_t sub_models[RV_SUBMODEL_SLOTS];
    bool     has_sub[RV_SUBMODEL_SLOTS];
    int      vram_slot;
} rv_racer_visual_t;

typedef struct {
    rv_vec3_t p[4];
    rv_vec3_t center;
    uint32_t  rgba;
    bool      active;
} rv_skid_seg_t;

typedef enum {
    STATE_MENU = 0,
    STATE_RACE = 1
} rv_game_state_t;

static uint8_t g_perm_mem[RV_PERM_ARENA_SIZE] RV_ALIGN(64);
static uint8_t g_level_mem[RV_LEVEL_ARENA_SIZE] RV_ALIGN(64);

static rv_arena_t g_perm_arena;
static rv_arena_t g_level_arena;

static rv_track_entry_t g_tracks[RV_MAX_TRACKS];
static int              g_track_count = 0;
static rv_car_entry_t   g_cars[RV_MAX_CARS];
static int              g_car_count   = 0;

static int  g_sel_track = 0;
static int  g_sel_car   = 0;
static rv_handling_mode_t g_handling_mode = RV_HANDLING_ARCADE;
static int  g_ai_preset  = 2;    /* 0=SOLO, 1=2 AI, 2=5 AI (6 cars, default), 3=7 AI (FULL 8) */
static int  g_menu_row   = 0;    /* 0=Track, 1=Car, 2=Mode, 3=Opponents, 4=Start */
static int  g_hud_mode   = 2;    /* 0=OFF, 1=COMPACT, 2=HW PROFILER (Select cycles!) */
static int  g_cam_mode   = 0;
static bool g_prev_look_back = false;
static float g_cam_toast_timer = 0.0f;
static rv_hw_prof_t g_prof;
static float        g_fps_min_window = 60.0f;
static float        g_fps_min_timer  = 0.0f;

/* Active race assets */
static rv_track_inf_t  g_inf;
static rv_world_t      g_world;
static rv_ncp_t        g_ncp;
static rv_fin_t        g_fin;
static rv_taz_t        g_taz;
static rv_fan_t        g_fan;
static rv_fob_t        g_fob;
static rv_prm_t        g_inst_models[RV_MAX_INST_MODELS];
static rv_ncp_t        g_inst_ncps[RV_MAX_INST_MODELS];
static bool            g_inst_has_ncp[RV_MAX_INST_MODELS];
static char            g_inst_names[RV_MAX_INST_MODELS][12];
static int             g_inst_model_count = 0;
static int32_t         g_solid_fin_indices[512];
static int             g_solid_fin_count  = 0;
static int             g_tpages_loaded = 0;
static bool            g_has_skybox    = false;

/* Shared MISC models (whip aerial, pickup bolt, all weapon models) + FX/Env atlases */
static rv_prm_t g_mdl_aerial, g_mdl_aerialt, g_mdl_pickup, g_mdl_firework, g_mdl_wbomb, g_mdl_star;
static rv_prm_t g_mdl_ball, g_mdl_fuse, g_mdl_rings;
static bool     g_has_aerial = false, g_has_aerialt = false, g_has_pickup = false;
static bool     g_has_firework = false, g_has_wbomb = false, g_has_star = false;
static bool     g_has_ball = false, g_has_fuse = false, g_has_rings = false;
static bool     g_has_fx1 = false, g_has_fx2 = false, g_has_env = false;
static int      g_debug_wpn_idx = 0;

/* Racers (0 = Player, 1..2 = 2 AI Opponents) */
static int                g_racer_count = 1;
static rv_car_params_t    g_racer_params[RV_MAX_RACERS];
static rv_car_state_t     g_racer_phys[RV_MAX_RACERS];
static rv_racer_visual_t  g_racer_vis[RV_MAX_RACERS];
static rv_ai_driver_t     g_racer_ai[RV_MAX_RACERS];
static rv_weapons_world_t g_weapons;
static rv_chase_cam_t     g_cam;

/* Dynamic 3D tire skidmarks ring buffer (zero malloc!) */
static rv_skid_seg_t g_skids[RV_MAX_SKIDS];
static int           g_skid_head = 0;
static rv_vec3_t     g_prev_skid_pos[RV_MAX_RACERS][4];
static bool          g_prev_skid_ok[RV_MAX_RACERS][4];

/* Time-trial / lap tracking */
static int   g_lap_num       = 1;
static float g_lap_time      = 0.0f;
static float g_best_lap_time = 0.0f;
static bool  g_left_start    = false;
static int   g_cur_zone      = 0;
static int   g_max_zone_seen = 0;
static int16_t g_player_fan_node = 0;
static char  g_status_msg[160] = "READY";

static void trim_crlf(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ')) {
        s[--n] = '\0';
    }
}

static void load_manifest(void) {
    g_track_count = 0;
    g_car_count   = 0;

    size_t sz = 0;
    uint8_t *raw = plat_vfs_read_file("ASSETS.TXT", &g_perm_arena, &sz);
    if (raw && sz > 0) {
        char *p = (char *)raw;
        while (*p) {
            char line[160];
            size_t len = 0;
            while (*p && *p != '\n' && len + 1 < sizeof(line)) {
                line[len++] = *p++;
            }
            if (*p == '\n') p++;
            line[len] = '\0';
            trim_crlf(line);
            if (line[0] == '\0' || line[0] == '#') continue;

            /* Format:
             *   TRACK|NHOOD1|Toys in the Hood|RACE
             *   CAR|TC3|Pest Control|47.0|11.1|2.0|RWD|GLOW|3 */
            char *fields[10];
            int nf = 0;
            char *cur = line;
            while (nf < 10) {
                fields[nf++] = cur;
                char *bar = strchr(cur, '|');
                if (!bar) break;
                *bar = '\0';
                cur = bar + 1;
            }
            if (nf < 3) continue;

            if (strcmp(fields[0], "TRACK") == 0 && g_track_count < RV_MAX_TRACKS) {
                rv_track_entry_t *te = &g_tracks[g_track_count++];
                snprintf(te->id, sizeof(te->id), "%s", fields[1]);
                snprintf(te->display_name, sizeof(te->display_name), "%s", fields[2]);
                snprintf(te->category, sizeof(te->category), "%s", (nf >= 4 && fields[3][0]) ? fields[3] : "RACE");
            } else if (strcmp(fields[0], "CAR") == 0 && g_car_count < RV_MAX_CARS) {
                rv_car_entry_t *ce = &g_cars[g_car_count++];
                snprintf(ce->id, sizeof(ce->id), "%s", fields[1]);
                snprintf(ce->display_name, sizeof(ce->display_name), "%s", fields[2]);
                ce->top_speed = (nf >= 4) ? strtof(fields[3], NULL) : 33.5f;
                ce->acc       = (nf >= 5) ? strtof(fields[4], NULL) : 6.0f;
                ce->mass      = (nf >= 6) ? strtof(fields[5], NULL) : 1.5f;
                snprintf(ce->drive, sizeof(ce->drive), "%s", (nf >= 7 && fields[6][0]) ? fields[6] : "4WD");
                snprintf(ce->fuel_cls, sizeof(ce->fuel_cls), "%s", (nf >= 8 && fields[7][0]) ? fields[7] : "ELEC");
                ce->rating    = (nf >= 9) ? atoi(fields[8]) : 1;
            }
        }
    }

    if (g_track_count > 0 && g_car_count > 0) {
        snprintf(g_status_msg, sizeof(g_status_msg), "DISC OK (%dT/%dC)", g_track_count, g_car_count);
    }
    if (g_track_count == 0) {
        extern const char *plat_vfs_diag(void);
        snprintf(g_tracks[0].id, sizeof(g_tracks[0].id), "NHOOD1");
        snprintf(g_tracks[0].display_name, sizeof(g_tracks[0].display_name), "Toys in the Hood");
        snprintf(g_tracks[0].category, sizeof(g_tracks[0].category), "RACE");
        g_track_count = 1;
        snprintf(g_status_msg, sizeof(g_status_msg), "%s", plat_vfs_diag());
    }
    if (g_car_count == 0) {
        snprintf(g_cars[0].id, sizeof(g_cars[0].id), "RC");
        snprintf(g_cars[0].display_name, sizeof(g_cars[0].display_name), "RC Bandit");
        g_cars[0].top_speed = 33.5f;
        g_cars[0].acc       = 6.9f;
        g_cars[0].mass      = 1.2f;
        snprintf(g_cars[0].drive, sizeof(g_cars[0].drive), "4WD");
        snprintf(g_cars[0].fuel_cls, sizeof(g_cars[0].fuel_cls), "ELEC");
        g_cars[0].rating    = 0;
        g_car_count = 1;
    }
}

static void draw_loading_screen(const char *msg) {
    plat_begin_frame(rv_rgba(14, 22, 42, 255));
    plat_draw_rect(80.0f, 165.0f, 480.0f, 110.0f, rv_rgba(0, 0, 0, 210));
    plat_draw_text(110.0f, 185.0f, 2.0f, rv_rgba(255, 215, 40, 255), "RE-VOLT PS2 ENGINE");
    plat_draw_text(110.0f, 225.0f, 1.5f, rv_rgba(150, 235, 255, 255), "%s", msg);
    plat_end_frame();
}

static bool load_racer_car(int racer_idx, int car_idx, int vram_slot) {
    const char *cid = g_cars[car_idx].id;
    char path[128];
    size_t sz = 0;

    rv_car_params_t   *cp = &g_racer_params[racer_idx];
    rv_racer_visual_t *rv = &g_racer_vis[racer_idx];
    memset(cp, 0, sizeof(*cp));
    memset(rv, 0, sizeof(*rv));
    rv->vram_slot = vram_slot;

    snprintf(path, sizeof(path), "CARS/%s/PARAMS.TXT", cid);
    uint8_t *pbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!pbuf || !rv_parse_car_params((const char *)pbuf, sz, cp)) {
        return false;
    }

    snprintf(path, sizeof(path), "CARS/%s/BODY.PRM", cid);
    uint8_t *bbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!bbuf || !rv_parse_prm(bbuf, sz, &g_level_arena, &rv->body)) {
        return false;
    }

    static const char *WHEEL_FILES[4] = { "WFL.PRM", "WFR.PRM", "WBL.PRM", "WBR.PRM" };
    for (int w = 0; w < 4; ++w) {
        snprintf(path, sizeof(path), "CARS/%s/%s", cid, WHEEL_FILES[w]);
        uint8_t *whbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
        if (whbuf && rv_parse_prm(whbuf, sz, &g_level_arena, &rv->wheels[w])) {
            rv->has_wheels[w] = true;
        }
    }

    /* Load optional per-car sub-models (MODEL 5..16: spring, axle, pin, spinner!) */
    for (int m = 5; m <= 16; ++m) {
        if (cp->models[m][0] == '\0' || strcmp(cp->models[m], "NONE") == 0) continue;
        snprintf(path, sizeof(path), "CARS/%s/M%d.PRM", cid, m);
        uint8_t *sbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
        if (sbuf && rv_parse_prm(sbuf, sz, &g_level_arena, &rv->sub_models[m - 5])) {
            rv->has_sub[m - 5] = true;
        }
    }

    snprintf(path, sizeof(path), "CARS/%s/CAR.R2T", cid);
    uint8_t *cbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (cbuf && sz > 0) {
        rv_tex_t ctex;
        if (rv_parse_r2t(cbuf, sz, &g_level_arena, &ctex)) {
            if (rv_vram_register_tex(vram_slot, &ctex)) {
                g_tpages_loaded++;
            }
        }
    }
    return true;
}

static int pick_ai_car_multi(int player_car, const int *used_cars, int used_count, int seed) {
    if (g_car_count <= 1) return 0;
    int p_rating = g_cars[player_car].rating;
    for (int pass = 0; pass < 3; ++pass) {
        int max_diff = (pass == 0) ? 0 : ((pass == 1) ? 1 : 99);
        for (int i = 0; i < g_car_count; ++i) {
            int idx = (player_car + 1 + seed * 3 + i) % g_car_count;
            bool dup = false;
            for (int u = 0; u < used_count; ++u) {
                if (used_cars[u] == idx) { dup = true; break; }
            }
            if (dup) continue;
            if (abs(g_cars[idx].rating - p_rating) <= max_diff) {
                return idx;
            }
        }
    }
    return (player_car + 1 + seed) % g_car_count;
}

static int ai_count_for_preset(int preset) {
    static const int COUNTS[4] = { 0, 2, 5, 7 };
    return COUNTS[RV_CLAMP(preset, 0, 3)];
}

static bool load_misc_prm(const char *rel_path, rv_prm_t *out) {
    size_t sz = 0;
    uint8_t *buf = plat_vfs_read_file(rel_path, &g_level_arena, &sz);
    return (buf && rv_parse_prm(buf, sz, &g_level_arena, out));
}

static bool load_race_assets(int track_idx, int car_idx) {
    rv_arena_reset(&g_level_arena);
    rv_vram_reset();

    memset(&g_inf, 0, sizeof(g_inf));
    memset(&g_world, 0, sizeof(g_world));
    memset(&g_ncp, 0, sizeof(g_ncp));
    memset(&g_fin, 0, sizeof(g_fin));
    memset(&g_taz, 0, sizeof(g_taz));
    memset(&g_fan, 0, sizeof(g_fan));
    memset(&g_fob, 0, sizeof(g_fob));
    memset(g_inst_models, 0, sizeof(g_inst_models));
    memset(g_inst_ncps, 0, sizeof(g_inst_ncps));
    memset(g_inst_has_ncp, 0, sizeof(g_inst_has_ncp));
    memset(g_inst_names, 0, sizeof(g_inst_names));
    memset(g_skids, 0, sizeof(g_skids));
    memset(g_prev_skid_ok, 0, sizeof(g_prev_skid_ok));
    g_skid_head        = 0;
    g_inst_model_count = 0;
    g_tpages_loaded    = 0;
    g_has_skybox       = false;

    const char *tid = g_tracks[track_idx].id;
    char path[128];
    size_t sz = 0;

    draw_loading_screen("LOADING TRACK GEOMETRY (.W)...");

    /* 1. Track .inf */
    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.INF", tid);
    uint8_t *inf_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!inf_buf || !rv_parse_track_inf((const char *)inf_buf, sz, &g_inf)) {
        snprintf(g_status_msg, sizeof(g_status_msg), "ERR: MISSING %s", path);
        return false;
    }

    /* 2. Track .w */
    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.W", tid);
    uint8_t *w_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!w_buf || !rv_parse_world(w_buf, sz, &g_level_arena, &g_world)) {
        snprintf(g_status_msg, sizeof(g_status_msg), "ERR: PARSE %s", path);
        return false;
    }

    /* 3. Track .ncp */
    draw_loading_screen("LOADING COLLISION GRID (.NCP)...");
    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.NCP", tid);
    uint8_t *ncp_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!ncp_buf || !rv_parse_ncp(ncp_buf, sz, &g_level_arena, &g_ncp)) {
        snprintf(g_status_msg, sizeof(g_status_msg), "ERR: PARSE %s", path);
        return false;
    }

    /* 4. Register Track PSMT8 textures + optional 6-sided Skybox into Dynamic VRAM LRU Cache */
    draw_loading_screen("REGISTERING TEXTURES & SKYBOX IN VRAM LRU...");
    for (int p = 0; p < 10; ++p) {
        char letter = (char)('A' + p);
        snprintf(path, sizeof(path), "LEVELS/%s/TEX_%c.R2T", tid, letter);
        uint8_t *tbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
        if (tbuf && sz > 0) {
            rv_tex_t tex;
            if (rv_parse_r2t(tbuf, sz, &g_level_arena, &tex)) {
                if (rv_vram_register_tex(p, &tex)) g_tpages_loaded++;
            }
        }
    }

    static const char *SKY_NAMES[6] = { "FT", "BK", "LT", "RT", "TP", "BT" };
    int sky_ok = 0;
    for (int s = 0; s < 6; ++s) {
        snprintf(path, sizeof(path), "LEVELS/%s/SKY_%s.R2T", tid, SKY_NAMES[s]);
        uint8_t *sbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
        if (sbuf && sz > 0) {
            rv_tex_t stex;
            if (rv_parse_r2t(sbuf, sz, &g_level_arena, &stex)) {
                if (rv_vram_register_tex(RV_TPAGE_SKY_FT + s, &stex)) sky_ok++;
            }
        }
    }
    g_has_skybox = (sky_ok == 6);

    /* 4b. Track Instances (.fin), Zones (.taz), AI Nodes (.fan) & Pickups (.fob) */
    draw_loading_screen("LOADING PROPS, AI NODES (.FAN) & PICKUPS (.FOB)...");
    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.FIN", tid);
    uint8_t *fin_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (fin_buf && rv_parse_fin(fin_buf, sz, &g_level_arena, &g_fin)) {
        for (int32_t i = 0; i < g_fin.count; ++i) {
            rv_instance_t *it = &g_fin.items[i];
            if (it->name[0] == '\0') continue;
            int found = -1;
            for (int m = 0; m < g_inst_model_count; ++m) {
                if (strcmp(g_inst_names[m], it->name) == 0) { found = m; break; }
            }
            if (found < 0 && g_inst_model_count < RV_MAX_INST_MODELS) {
                snprintf(path, sizeof(path), "LEVELS/%s/INST/%.8s.PRM", tid, it->name);
                uint8_t *mbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
                if (mbuf && rv_parse_prm(mbuf, sz, &g_level_arena, &g_inst_models[g_inst_model_count])) {
                    snprintf(g_inst_names[g_inst_model_count], sizeof(g_inst_names[0]), "%s", it->name);
                    snprintf(path, sizeof(path), "LEVELS/%s/INST/%.8s.NCP", tid, it->name);
                    uint8_t *nbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
                    if (nbuf && rv_parse_ncp(nbuf, sz, &g_level_arena, &g_inst_ncps[g_inst_model_count])) {
                        g_inst_has_ncp[g_inst_model_count] = true;
                    }
                    found = g_inst_model_count++;
                }
            }
            it->model_idx = found;
            it->ncp_idx   = (found >= 0 && g_inst_has_ncp[found]) ? found : -1;
        }
    }

    /* Pre-filter ONLY solid .fin instances with valid .ncp (cuts Botanical Garden 185 -> ~12!) */
    g_solid_fin_count = 0;
    for (int32_t i = 0; i < g_fin.count && g_solid_fin_count < 512; ++i) {
        int ni = g_fin.items[i].ncp_idx;
        if (ni >= 0 && ni < g_inst_model_count && g_inst_ncps[ni].poly_count > 0) {
            g_solid_fin_indices[g_solid_fin_count++] = i;
        }
    }

    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.TAZ", tid);
    uint8_t *taz_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (taz_buf) rv_parse_taz(taz_buf, sz, &g_level_arena, &g_taz);

    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.FAN", tid);
    uint8_t *fan_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (fan_buf) rv_parse_fan(fan_buf, sz, &g_level_arena, &g_fan);

    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.FOB", tid);
    uint8_t *fob_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (fob_buf) rv_parse_fob(fob_buf, sz, &g_level_arena, &g_fob);

    /* 4c. Shared MISC models (flexible antenna, pickup lightning, all 11 weapons) + Fxpage1/2 + Envroll */
    g_has_aerial   = load_misc_prm("MISC/AERIAL.PRM",   &g_mdl_aerial);
    g_has_aerialt  = load_misc_prm("MISC/AERIALT.PRM",  &g_mdl_aerialt);
    g_has_pickup   = load_misc_prm("MISC/PICKUP.PRM",   &g_mdl_pickup);
    g_has_firework = load_misc_prm("MISC/FIREWORK.PRM", &g_mdl_firework);
    g_has_wbomb    = load_misc_prm("MISC/WBOMB.PRM",    &g_mdl_wbomb);
    g_has_star     = load_misc_prm("MISC/STAR.PRM",     &g_mdl_star);
    g_has_ball     = load_misc_prm("MISC/BALL.PRM",     &g_mdl_ball);
    g_has_fuse     = load_misc_prm("MISC/FUSE.PRM",     &g_mdl_fuse);
    g_has_rings    = load_misc_prm("MISC/RINGS.PRM",    &g_mdl_rings);

    g_has_fx1 = false;
    g_has_fx2 = false;
    g_has_env = false;
    {
        uint8_t *fx1b = plat_vfs_read_file("MISC/FXPAGE1.R2T", &g_level_arena, &sz);
        if (fx1b && sz > 0) {
            rv_tex_t fx1t;
            if (rv_parse_r2t(fx1b, sz, &g_level_arena, &fx1t)) {
                g_has_fx1 = rv_vram_register_tex(RV_TPAGE_FX1, &fx1t);
            }
        }
        uint8_t *fx2b = plat_vfs_read_file("MISC/FXPAGE2.R2T", &g_level_arena, &sz);
        if (fx2b && sz > 0) {
            rv_tex_t fx2t;
            if (rv_parse_r2t(fx2b, sz, &g_level_arena, &fx2t)) {
                g_has_fx2 = rv_vram_register_tex(RV_TPAGE_FX2, &fx2t);
            }
        }
        uint8_t *envb = plat_vfs_read_file("MISC/ENVROLL.R2T", &g_level_arena, &sz);
        if (envb && sz > 0) {
            rv_tex_t envt;
            if (rv_parse_r2t(envb, sz, &g_level_arena, &envt)) {
                g_has_env = rv_vram_register_tex(RV_TPAGE_ENV, &envt);
            }
        }
    }

    /* 5. Load Player Car + up to 7 AI Opponents (all streamed through fixed GS VRAM LRU pool!) */
    int want_ai = ai_count_for_preset(g_ai_preset);
    if (want_ai > RV_MAX_RACERS - 1) want_ai = RV_MAX_RACERS - 1;
    char lmsg[80];
    snprintf(lmsg, sizeof(lmsg), (want_ai > 0) ? "LOADING %d RC CARS INTO EE RAM + VRAM LRU..." : "LOADING RC CAR & SUSPENSION...", want_ai + 1);
    draw_loading_screen(lmsg);

    if (!load_racer_car(0, car_idx, RV_TPAGE_CAR_BASE)) {
        snprintf(g_status_msg, sizeof(g_status_msg), "ERR: LOAD CAR %s", g_cars[car_idx].id);
        return false;
    }
    g_racer_count = 1;

    int used_cars[RV_MAX_RACERS];
    used_cars[0] = car_idx;
    if (want_ai > 0 && g_car_count > 1) {
        for (int a = 0; a < want_ai && g_racer_count < RV_MAX_RACERS; ++a) {
            int ai_car = pick_ai_car_multi(car_idx, used_cars, g_racer_count, a);
            if (load_racer_car(g_racer_count, ai_car, RV_TPAGE_CAR_BASE + g_racer_count)) {
                used_cars[g_racer_count] = ai_car;
                g_racer_count++;
            }
        }
    }

    /* Staggered 2x4 Re-Volt starting grid (AI rivals ahead left/right so action starts immediately!) */
    float yaw = g_inf.start_rot * RV_TWO_PI;
    rv_vec3_t fwd   = rv_v3(sinf(yaw), 0.0f, cosf(yaw));
    rv_vec3_t right = rv_v3(cosf(yaw), 0.0f, -sinf(yaw));

    static const float GRID_FWD[8]   = {   0.0f,  95.0f, 155.0f, 220.0f, 280.0f, 345.0f, 405.0f, 470.0f };
    static const float GRID_RIGHT[8] = {   0.0f, -54.0f,  54.0f, -54.0f,  54.0f, -54.0f,  54.0f,   0.0f };
    static const float AI_BIAS[8]    = {   0.0f, -0.18f,  0.18f, -0.10f,  0.10f, -0.22f,  0.22f,  0.00f };
    static const float AI_SKILL[8]   = {   1.0f,  0.90f,  0.95f,  0.92f,  0.98f,  0.88f,  0.96f,  1.01f };

    for (int c = 0; c < g_racer_count; ++c) {
        rv_vec3_t sp = rv_v3_add(g_inf.start_pos,
                                 rv_v3_add(rv_v3_scale(fwd, GRID_FWD[c]),
                                           rv_v3_scale(right, GRID_RIGHT[c])));
        g_racer_phys[c].handling_mode = g_handling_mode;
        g_racer_phys[c].is_ai_lod     = (c > 0);
        rv_car_reset(&g_racer_phys[c], sp, g_inf.start_rot);
        if (c > 0) {
            rv_ai_init(&g_racer_ai[c], &g_fan, sp, AI_BIAS[c], AI_SKILL[c]);
        }
    }

    memset(&g_prof, 0, sizeof(g_prof));
    g_prof.fps_min   = 60.0f;
    g_fps_min_window = 60.0f;
    g_fps_min_timer  = 0.0f;

    rv_weapons_init(&g_weapons, &g_fob);

    rv_inst_colliders_t inst_cols = {
        &g_fin, g_inst_ncps, g_inst_model_count,
        g_solid_fin_indices, g_solid_fin_count
    };
    memset(&g_cam, 0, sizeof(g_cam));
    g_prev_look_back  = false;
    g_cam_toast_timer = 0.0f;
    rv_chase_cam_update(&g_cam, &g_racer_phys[0], &g_ncp, &inst_cols, g_cam_mode, false, 1.0f / 60.0f);

    g_lap_num         = 1;
    g_lap_time        = 0.0f;
    g_best_lap_time   = 0.0f;
    g_left_start      = false;
    g_cur_zone        = 0;
    g_max_zone_seen   = 0;
    g_player_fan_node = (g_fan.count > 0) ? rv_fan_find_nearest(&g_fan, g_racer_phys[0].pos, -1) : 0;

    snprintf(g_status_msg, sizeof(g_status_msg), "OK: %d TPAGES, %d AI, %d PKP",
             g_tpages_loaded, g_racer_count - 1, g_weapons.pickup_count);
    ps2_audio_play_beep(880.0f, 0.12f);
    return true;
}

static void format_time(float sec, char *out, size_t out_sz) {
    if (sec <= 0.001f) {
        snprintf(out, out_sz, "--:--.--");
        return;
    }
    int total_cs = (int)(sec * 100.0f);
    int mins = total_cs / 6000;
    int secs = (total_cs / 100) % 60;
    int cs   = total_cs % 100;
    snprintf(out, out_sz, "%02d:%02d.%02d", mins, secs, cs);
}

static void draw_stat_bar(float x, float y, float w, const char *label, float norm, uint32_t fill_col, const char *val_txt) {
    plat_draw_text(x, y, 1.0f, rv_rgba(180, 210, 240, 255), "%s", label);
    float bx = x + 38.0f;
    float bw = w - 42.0f;
    float fw = RV_CLAMP(norm, 0.05f, 1.0f) * bw;
    plat_draw_rect(bx, y + 1.0f, bw, 8.0f, rv_rgba(32, 42, 62, 230));
    plat_draw_rect(bx, y + 1.0f, fw, 8.0f, fill_col);
    if (val_txt && val_txt[0]) {
        plat_draw_text(bx + bw + 5.0f, y, 0.95f, rv_rgba(235, 240, 250, 255), "%s", val_txt);
    }
}

static uint32_t skid_color_for_material(uint32_t mat, float slip) {
    uint8_t a = (uint8_t)RV_CLAMP((int)(slip * 185.0f), 26, 190);
    switch (mat) {
        case RV_MAT_DIRT1:
        case RV_MAT_DIRT2:
        case RV_MAT_DIRT3:
        case RV_MAT_SAND:
        case RV_MAT_GRAVEL:
        case RV_MAT_PEBBLES:
            return rv_rgba(88, 60, 32, a);
        case RV_MAT_GRASS:
            return rv_rgba(36, 72, 26, a);
        case RV_MAT_ICE1:
        case RV_MAT_ICE2:
        case RV_MAT_ICE3:
            return rv_rgba(205, 228, 245, (uint8_t)(a * 3 / 4));
        default:
            return rv_rgba(18, 18, 22, a);
    }
}

static void record_car_skidmarks(int racer_idx) {
    const rv_car_state_t  *car = &g_racer_phys[racer_idx];
    const rv_car_params_t *par = &g_racer_params[racer_idx];

    for (int w = 0; w < 4; ++w) {
        if (!car->wheel_grounded[w] || car->wheel_slip[w] < 0.14f) {
            g_prev_skid_ok[racer_idx][w] = false;
            continue;
        }
        rv_vec3_t cur = rv_v3_mad(car->wheel_hit_pos[w], car->wheel_hit_norm[w], 1.8f);
        if (!g_prev_skid_ok[racer_idx][w]) {
            g_prev_skid_pos[racer_idx][w] = cur;
            g_prev_skid_ok[racer_idx][w]  = true;
            continue;
        }

        rv_vec3_t prev = g_prev_skid_pos[racer_idx][w];
        rv_vec3_t seg  = rv_v3_sub(cur, prev);
        float len = rv_v3_len(seg);
        if (len < 10.0f) continue;
        if (len > 110.0f) {
            g_prev_skid_pos[racer_idx][w] = cur;
            continue;
        }

        rv_vec3_t dir = rv_v3_scale(seg, 1.0f / len);
        rv_vec3_t side = rv_v3_cross(dir, car->wheel_hit_norm[w]);
        if (rv_v3_len_sq(side) < 1e-4f) side = car->right;
        side = rv_v3_norm(side);

        float half_w = RV_CLAMP(par->wheels[w].skid_width * 0.42f, 3.0f, 8.5f);
        rv_skid_seg_t *sk = &g_skids[g_skid_head];
        sk->p[0]   = rv_v3_mad(prev, side, -half_w);
        sk->p[1]   = rv_v3_mad(prev, side,  half_w);
        sk->p[2]   = rv_v3_mad(cur,  side,  half_w);
        sk->p[3]   = rv_v3_mad(cur,  side, -half_w);
        sk->center = rv_v3_scale(rv_v3_add(prev, cur), 0.5f);
        sk->rgba   = skid_color_for_material(car->wheel_mat[w], car->wheel_slip[w]);
        sk->active = true;

        g_skid_head = (g_skid_head + 1) % RV_MAX_SKIDS;
        g_prev_skid_pos[racer_idx][w] = cur;
    }
}

static bool render_racer_complete(int idx, bool hide_body, float max_dist) {
    const rv_car_state_t    *car = &g_racer_phys[idx];
    const rv_car_params_t   *par = &g_racer_params[idx];
    const rv_racer_visual_t *vis = &g_racer_vis[idx];

    float cam_dist = 0.0f;
    if (idx > 0 && !rv_render_sphere_visible_dist(car->pos, 110.0f, max_dist, &cam_dist)) {
        return false;
    }

    /* 3-Tier Car Distance LOD (keeps 60 FPS even with 8 cars!):
     *   < 900u  : full assembly (body + 4 wheels + axles + springs + pins + whip aerial)
     *   900..1900u : body + 4 wheels only
     *   > 1900u : body only! */
    bool high_detail = (idx == 0) || (cam_dist <= 900.0f);
    bool show_wheels = (idx == 0) || (cam_dist <= 1900.0f);

    if (!hide_body) {
        rv_mat4_t body_mtx;
        rv_car_build_body_matrix(car, &body_mtx);

        /* Bomb Hot-Potato: car turns charred black while fuse burns down! */
        if (car->bomb_timer > 0.0f) {
            rv_render_mesh_tinted(&vis->body.mesh, &body_mtx, vis->vram_slot, 0.16f, 0.16f, 0.18f);
        } else {
            rv_render_mesh_transformed(&vis->body.mesh, &body_mtx, vis->vram_slot);
        }

        if (show_wheels) {
            for (int w = 0; w < 4; ++w) {
                if (vis->has_wheels[w]) {
                    rv_mat4_t wm;
                    rv_car_build_wheel_matrix(car, par, w, &wm);
                    rv_render_mesh_transformed(&vis->wheels[w].mesh, &wm, vis->vram_slot);
                }
                if (!high_detail) continue;

                /* Suspension Arms / Axles (e.g. RC Bandit axle.prm) */
                int am = par->axle_model[w];
                if (am >= 5 && am <= 16 && vis->has_sub[am - 5]) {
                    rv_mat4_t axm;
                    if (rv_car_build_axle_matrix(car, par, w, &axm)) {
                        rv_render_mesh_transformed(&vis->sub_models[am - 5].mesh, &axm, vis->vram_slot);
                    }
                }
                /* Compressing Coil Springs (e.g. RC Bandit spring.prm) */
                int sm = par->spring_model[w];
                if (sm >= 5 && sm <= 16 && vis->has_sub[sm - 5]) {
                    rv_mat4_t spm;
                    if (rv_car_build_spring_matrix(car, par, w, &spm)) {
                        rv_render_mesh_transformed(&vis->sub_models[sm - 5].mesh, &spm, vis->vram_slot);
                    }
                }
                /* Shock Pins (e.g. RC Bandit pin.prm) */
                int pm = par->pin_model[w];
                if (pm >= 5 && pm <= 16 && vis->has_sub[pm - 5]) {
                    rv_mat4_t pnm;
                    if (rv_car_build_pin_matrix(car, par, w, &pnm)) {
                        rv_render_mesh_transformed(&vis->sub_models[pm - 5].mesh, &pnm, vis->vram_slot);
                    }
                }
            }
        }

        /* Animated Spinner (Sarge radar, Panga head, Clockwork wind-up key) */
        if (high_detail && par->spinner_model >= 5 && par->spinner_model <= 16 &&
            vis->has_sub[par->spinner_model - 5]) {
            rv_mat4_t spn;
            if (rv_car_build_spinner_matrix(car, par, &spn)) {
                rv_render_mesh_transformed(&vis->sub_models[par->spinner_model - 5].mesh, &spn, vis->vram_slot);
            }
        }

        /* Flexible 3-Segment RC Whip Antenna (burns down like a fuse when carrying Bomb!) */
        if (high_detail && par->has_aerial && g_has_aerial) {
            rv_mat4_t segs[3], tip;
            if (rv_car_build_aerial_matrices(car, par, segs, &tip)) {
                int draw_segs = 3;
                if (car->bomb_timer > 0.0f) {
                    draw_segs = (car->bomb_timer > 6.6f) ? 3 : ((car->bomb_timer > 3.3f) ? 2 : 1);
                }
                for (int s = 0; s < draw_segs; ++s) {
                    rv_render_mesh_transformed(&g_mdl_aerial.mesh, &segs[s], RV_TPAGE_UNTEXTURED);
                }
                if (car->bomb_timer > 0.0f) {
                    /* Sizzling orange-red fuse ember at the burning antenna tip */
                    float frac = RV_CLAMP(car->bomb_timer * 0.1f, 0.05f, 1.0f);
                    rv_vec3_t fpos = rv_v3_add(car->pos, rv_v3_scale(car->down, -(14.0f + 36.0f * frac)));
                    if (g_has_fuse) {
                        rv_mat4_t fm;
                        rv_mat4_translate(&fm, fpos.x, fpos.y, fpos.z);
                        fm.m[0][0] = 5.5f; fm.m[1][1] = 5.5f; fm.m[2][2] = 5.5f;
                        rv_render_mesh_tinted(&g_mdl_fuse.mesh, &fm, RV_TPAGE_UNTEXTURED, 2.0f, 0.9f, 0.2f);
                    }
                    float s_sz = 14.0f + 6.0f * sinf(g_weapons.anim_time * 32.0f);
                    rv_render_billboard_fx(fpos, s_sz, g_has_fx1 ? RV_TPAGE_FX1 : -1,
                                           0.75f, 0.125f, 0.8125f, 0.1875f,
                                           rv_rgba(255, 165, 35, 235), true);
                } else if (g_has_aerialt) {
                    rv_render_mesh_transformed(&g_mdl_aerialt.mesh, &tip, RV_TPAGE_UNTEXTURED);
                }
            }
        }

        /* ---- Skin-Tight Glossy Re-Volt Energy Auras Fused onto Car Paint (1-batch STQ!) ---- */
        if (car->turbo_timer > 0.0f) {
            /* BATTERY TURBO: Skin-tight shimmering burnt-orange / golden-amber metallic glaze! */
            rv_render_mesh_aura(&vis->body.mesh, &body_mtx, 0.70f,
                                rv_rgba(255, 85, 8, 125), rv_rgba(255, 200, 42, 220),
                                g_weapons.anim_time * 9.0f);
        }
        if (car->electro_timer > 0.0f) {
            /* ELECTRO PULSE: Skin-tight crackling electric-blue / cyan metallic glaze! */
            rv_render_mesh_aura(&vis->body.mesh, &body_mtx, 0.75f,
                                rv_rgba(20, 120, 255, 130), rv_rgba(145, 240, 255, 230),
                                g_weapons.anim_time * 16.0f);
        }
        if (car->bomb_timer > 0.0f && car->bomb_timer < 3.5f) {
            /* BOMB CRITICAL (<3.5s): Rapid flashing red-orange danger pulse! */
            float flash = 0.5f + 0.5f * sinf(g_weapons.anim_time * 28.0f);
            if (flash > 0.35f) {
                rv_render_mesh_aura(&vis->body.mesh, &body_mtx, 0.50f,
                                    rv_rgba(255, 35, 10, 125), rv_rgba(255, 130, 20, 225),
                                    g_weapons.anim_time * 22.0f);
            }
        }
        if (car->star_flash_timer > 0.0f) {
            /* GLOBAL STAR: Skin-tight radiant golden sheen + spinning golden star overhead! */
            rv_render_mesh_aura(&vis->body.mesh, &body_mtx, 0.60f,
                                rv_rgba(255, 205, 30, 145), rv_rgba(255, 250, 145, 240),
                                g_weapons.anim_time * 12.0f);
            if (g_has_star) {
                rv_mat4_t sm, rm, sc, tmp;
                rv_mat4_translate(&sm, car->pos.x, car->pos.y - 46.0f, car->pos.z);
                rv_mat4_rot_y(&rm, g_weapons.anim_time * 7.0f);
                rv_mat4_identity(&sc);
                sc.m[0][0] = 0.55f; sc.m[1][1] = 0.55f; sc.m[2][2] = 0.55f;
                rv_mat4_mul(&tmp, &rm, &sc);
                rv_mat4_mul(&sm, &sm, &tmp);
                rv_render_mesh_transformed(&g_mdl_star.mesh, &sm, RV_TPAGE_UNTEXTURED);
            }
        }
        if (car->zapped_timer > 0.0f) {
            /* Short-circuited victim: crackling electric cyan skin shimmer! */
            rv_render_mesh_aura(&vis->body.mesh, &body_mtx, 0.40f,
                                rv_rgba(65, 110, 255, 95), rv_rgba(170, 225, 255, 200),
                                g_weapons.anim_time * 28.0f);
        }
    }
    return true;
}

static void render_pickups_and_weapons(void) {
    /* 1. Rotating floating .fob Pickups (golden lightning bolts) */
    if (g_has_pickup) {
        for (int i = 0; i < g_weapons.pickup_count; ++i) {
            const rv_pickup_node_t *pk = &g_weapons.pickups[i];
            if (pk->respawn_timer > 0.0f) continue;
            if (!rv_render_sphere_visible(pk->pos, 60.0f)) continue;
            float bob = sinf(pk->spin_phase * 1.4f) * 6.0f;
            rv_mat4_t tm, rm, mtx;
            rv_mat4_translate(&tm, pk->pos.x, pk->pos.y - 18.0f + bob, pk->pos.z);
            rv_mat4_rot_y(&rm, pk->spin_phase);
            rv_mat4_mul(&mtx, &tm, &rm);
            rv_render_mesh_transformed(&g_mdl_pickup.mesh, &mtx, RV_TPAGE_UNTEXTURED);
        }

        /* 1b. Clone Pick Ups (decoy traps — subtly pulsing reddish-gold for owner!) */
        for (int i = 0; i < RV_MAX_CLONES; ++i) {
            const rv_clone_node_t *cl = &g_weapons.clones[i];
            if (!cl->active) continue;
            if (!rv_render_sphere_visible(cl->pos, 60.0f)) continue;
            float bob = sinf(cl->spin_phase * 1.4f) * 6.0f;
            rv_mat4_t tm, rm, mtx;
            rv_mat4_translate(&tm, cl->pos.x, cl->pos.y - 18.0f + bob, cl->pos.z);
            rv_mat4_rot_y(&rm, cl->spin_phase);
            rv_mat4_mul(&mtx, &tm, &rm);
            if (cl->owner == 0) {
                rv_render_mesh_tinted(&g_mdl_pickup.mesh, &mtx, RV_TPAGE_UNTEXTURED, 1.35f, 0.65f, 0.55f);
            } else {
                rv_render_mesh_transformed(&g_mdl_pickup.mesh, &mtx, RV_TPAGE_UNTEXTURED);
            }
        }
    }

    /* 2. Active Projectiles (Firework Rocket & Water Balloon) */
    for (int i = 0; i < RV_MAX_PROJECTILES; ++i) {
        const rv_projectile_t *pr = &g_weapons.projectiles[i];
        if (!pr->active) continue;
        if (!rv_render_sphere_visible(pr->pos, 90.0f)) continue;

        if (pr->kind == RV_PWR_FIREWORK && g_has_firework) {
            /* Right-handed (det=+1) rocket orientation: firework.m axis -Y -> nose along +vel */
            rv_vec3_t dir = rv_v3_norm(pr->vel);
            rv_vec3_t ax_y = rv_v3_scale(dir, -1.0f);
            rv_vec3_t ax_x = rv_v3_cross(ax_y, rv_v3(0.0f, 1.0f, 0.0f));
            if (rv_v3_len_sq(ax_x) < 1e-4f) ax_x = rv_v3(1.0f, 0.0f, 0.0f);
            ax_x = rv_v3_norm(ax_x);
            rv_vec3_t ax_z = rv_v3_norm(rv_v3_cross(ax_x, ax_y));
            rv_mat4_t mtx;
            rv_mat4_identity(&mtx);
            float sc = 0.85f;
            mtx.m[0][0] = ax_x.x * sc; mtx.m[0][1] = ax_y.x * sc; mtx.m[0][2] = ax_z.x * sc; mtx.m[0][3] = pr->pos.x;
            mtx.m[1][0] = ax_x.y * sc; mtx.m[1][1] = ax_y.y * sc; mtx.m[1][2] = ax_z.y * sc; mtx.m[1][3] = pr->pos.y;
            mtx.m[2][0] = ax_x.z * sc; mtx.m[2][1] = ax_y.z * sc; mtx.m[2][2] = ax_z.z * sc; mtx.m[2][3] = pr->pos.z;
            rv_render_mesh_tinted(&g_mdl_firework.mesh, &mtx, RV_TPAGE_UNTEXTURED, 1.85f, 1.10f, 0.65f);
        } else if (pr->kind == RV_PWR_WBALLOON && g_has_wbomb) {
            rv_mat4_t tm, rm, sc, tmp, mtx;
            rv_mat4_translate(&tm, pr->pos.x, pr->pos.y, pr->pos.z);
            rv_mat4_rot_y(&rm, g_weapons.anim_time * 6.0f);
            rv_mat4_identity(&sc);
            sc.m[0][0] = 0.55f; sc.m[1][1] = 0.55f; sc.m[2][2] = 0.55f;
            rv_mat4_mul(&tmp, &rm, &sc);
            rv_mat4_mul(&mtx, &tm, &tmp);
            rv_render_mesh_tinted(&g_mdl_wbomb.mesh, &mtx, RV_TPAGE_UNTEXTURED, 0.55f, 1.40f, 2.20f);
        }
    }

    /* 2b. Heavy Rolling Steel Ball Bearings (models/ball.m, r=26u) */
    if (g_has_ball) {
        for (int i = 0; i < RV_MAX_BALLS; ++i) {
            const rv_ball_bearing_t *b = &g_weapons.balls[i];
            if (!b->active) continue;
            if (!rv_render_sphere_visible(b->pos, 48.0f)) continue;
            rv_mat4_t tm, rx, ry, sc, tmp1, tmp2, mtx;
            rv_mat4_translate(&tm, b->pos.x, b->pos.y, b->pos.z);
            rv_mat4_rot_x(&rx, b->roll_angle);
            rv_mat4_rot_y(&ry, b->roll_angle * 0.5f);
            rv_mat4_identity(&sc);
            sc.m[0][0] = 0.27f; sc.m[1][1] = 0.27f; sc.m[2][2] = 0.27f;
            rv_mat4_mul(&tmp1, &ry, &rx);
            rv_mat4_mul(&tmp2, &tmp1, &sc);
            rv_mat4_mul(&mtx, &tm, &tmp2);
            rv_render_mesh_tinted(&g_mdl_ball.mesh, &mtx, RV_TPAGE_UNTEXTURED, 1.15f, 1.25f, 1.35f);
        }
    }

    /* 3. Organic 12-Lobe Glossy Iridescent Oil Slicks (no square edges!) */
    for (int i = 0; i < RV_MAX_OILS; ++i) {
        const rv_oil_slick_t *oil = &g_weapons.oils[i];
        if (!oil->active) continue;
        rv_render_oil_puddle(oil->pos, oil->normal, 54.0f, (uint32_t)(i * 37 + 11));
    }

    /* 4. Traveling Electric Blue Shockwave Rings */
    for (int i = 0; i < RV_MAX_SHOCKWAVES; ++i) {
        const rv_shockwave_t *sw = &g_weapons.shockwaves[i];
        if (!sw->active) continue;
        if (!rv_render_sphere_visible(sw->pos, 180.0f)) continue;
        float r_out = 96.0f + 22.0f * sinf(g_weapons.anim_time * 18.0f);
        float r_in  = r_out - 20.0f;
        float y     = sw->pos.y + 8.0f;
        uint32_t col = rv_rgba(70, 210, 255, 190);
        for (int s = 0; s < 10; ++s) {
            float a0 = ((float)s       / 10.0f) * RV_TWO_PI;
            float a1 = ((float)(s + 1) / 10.0f) * RV_TWO_PI;
            float c0 = cosf(a0), s0 = sinf(a0);
            float c1 = cosf(a1), s1 = sinf(a1);
            rv_render_quad_3d_flat(
                rv_v3(sw->pos.x + c0 * r_in,  y, sw->pos.z + s0 * r_in),
                rv_v3(sw->pos.x + c0 * r_out, y, sw->pos.z + s0 * r_out),
                rv_v3(sw->pos.x + c1 * r_out, y, sw->pos.z + s1 * r_out),
                rv_v3(sw->pos.x + c1 * r_in,  y, sw->pos.z + s1 * r_in),
                col
            );
        }
    }

    /* 5. Active 3D Electro Pulse Lightning Bolts connecting cars! */
    for (int i = 0; i < g_weapons.arc_count; ++i) {
        const rv_electro_arc_t *arc = &g_weapons.arcs[i];
        if (!arc->active) continue;
        rv_render_bolt_3d(arc->from, arc->to, 4.5f, rv_rgba(120, 230, 255, 235), arc->seed);
    }

    /* 6. SINGLE-BATCH Additive FX Pass (ALL thrusters, shockwave orbs & 48 particles in 1 draw call!) */
    {
        int fx_id = g_has_fx1 ? RV_TPAGE_FX1 : -1;
        rv_render_fx_begin(true);

        for (int i = 0; i < RV_MAX_PROJECTILES; ++i) {
            const rv_projectile_t *pr = &g_weapons.projectiles[i];
            if (!pr->active || pr->kind != RV_PWR_FIREWORK) continue;
            rv_vec3_t dir  = rv_v3_norm(pr->vel);
            rv_vec3_t tail = rv_v3_mad(pr->pos, dir, -28.0f);
            rv_render_fx_quad(tail, 22.0f, fx_id, 0.25f, 0.0f, 0.50f, 0.25f, rv_rgba(255, 185, 50, 230));
        }
        for (int i = 0; i < RV_MAX_SHOCKWAVES; ++i) {
            const rv_shockwave_t *sw = &g_weapons.shockwaves[i];
            if (!sw->active) continue;
            float pulse = 52.0f + 16.0f * sinf(g_weapons.anim_time * 22.0f);
            rv_render_fx_quad(sw->pos, pulse, fx_id, 0.0f, 0.25f, 0.25f, 0.50f, rv_rgba(95, 225, 255, 240));
        }
        for (int i = 0; i < RV_MAX_FX_PARTICLES; ++i) {
            const rv_fx_particle_t *p = &g_weapons.particles[i];
            if (!p->active) continue;
            float t = RV_CLAMP(p->age / RV_MAX(p->max_age, 0.05f), 0.0f, 1.0f);
            uint8_t a = (uint8_t)RV_CLAMP((int)((1.0f - t) * 240.0f), 0, 240);
            float sz  = p->size * (0.75f + 0.65f * t);
            if (p->kind == RV_FX_EXPLOSION) {
                rv_render_fx_quad(p->pos, sz, fx_id, 0.25f, 0.0f, 0.50f, 0.25f, rv_rgba(255, 195, 70, a));
            } else if (p->kind == RV_FX_WATER_SPLASH) {
                rv_render_fx_quad(p->pos, sz, fx_id, 0.50f, 0.25f, 0.75f, 0.50f, rv_rgba(110, 205, 255, a));
            } else if (p->kind == RV_FX_ELECTRIC) {
                rv_render_fx_quad(p->pos, sz, fx_id, 0.0f, 0.25f, 0.25f, 0.50f, rv_rgba(125, 230, 255, a));
            } else {
                rv_render_fx_quad(p->pos, sz * 0.7f, fx_id, 0.75f, 0.125f, 0.8125f, 0.1875f, rv_rgba(255, 165, 45, a));
            }
        }
        rv_render_fx_end();
    }
}

static void compute_all_ranks(int ranks_out[RV_MAX_RACERS]) {
    float td = (g_fan.total_dist > 100.0f) ? g_fan.total_dist : 150000.0f;
    float scores[RV_MAX_RACERS];
    scores[0] = (float)g_lap_num * td + rv_fan_node_progress(&g_fan, g_player_fan_node);
    for (int c = 1; c < g_racer_count; ++c) {
        scores[c] = (float)g_racer_ai[c].lap_num * td + rv_fan_node_progress(&g_fan, g_racer_ai[c].cur_node);
    }
    for (int a = 0; a < g_racer_count; ++a) {
        int rank = 1;
        for (int b = 0; b < g_racer_count; ++b) {
            if (b != a && scores[b] > scores[a]) rank++;
        }
        ranks_out[a] = rank;
    }
}

static int compute_player_position(void) {
    if (g_racer_count <= 1 || g_fan.count <= 0) return 1;
    int ranks[RV_MAX_RACERS];
    compute_all_ranks(ranks);
    return ranks[0];
}

static const char *car_rating_label(int rating) {
    switch (rating) {
        case 0:  return "ROOKIE";
        case 1:  return "AMATEUR";
        case 2:  return "ADVANCED";
        case 3:  return "SEMI-PRO";
        case 4:  return "PRO";
        default: return "SPECIAL";
    }
}

/* Official 32x32 icon UV coordinates (in pixels on 256x256 gfx/Fxpage2.BMP) for all 11 pickups! */
static void powerup_fx2_uv(rv_powerup_t p, float *u0, float *v0, float *u1, float *v1) {
    float x = 160.0f, y = 224.0f;
    switch (p) {
        case RV_PWR_BATTERY:       x =  32.0f; y = 192.0f; break;
        case RV_PWR_FIREWORK:      x =  64.0f; y = 224.0f; break;
        case RV_PWR_FIREWORK_PACK: x =  96.0f; y = 224.0f; break;
        case RV_PWR_WBALLOON:      x = 128.0f; y = 224.0f; break;
        case RV_PWR_SHOCKWAVE:     x =   0.0f; y = 224.0f; break;
        case RV_PWR_OIL:           x = 192.0f; y = 224.0f; break;
        case RV_PWR_ELECTRO:       x = 224.0f; y = 224.0f; break;
        case RV_PWR_BALL:          x =   0.0f; y = 192.0f; break;
        case RV_PWR_CLONE:         x = 160.0f; y = 224.0f; break;
        case RV_PWR_BOMB:          x =  32.0f; y = 224.0f; break;
        case RV_PWR_GLOBAL_STAR:   x =  96.0f; y = 192.0f; break;
        default: break;
    }
    *u0 = x; *v0 = y; *u1 = x + 32.0f; *v1 = y + 32.0f;
}

static void run_menu_frame(const rv_pad_state_t *pad, rv_game_state_t *state) {
    if (pad->pressed & RV_BTN_UP) {
        g_menu_row = (g_menu_row + 4) % 5;
        ps2_audio_play_beep(520.0f, 0.04f);
    }
    if (pad->pressed & RV_BTN_DOWN) {
        g_menu_row = (g_menu_row + 1) % 5;
        ps2_audio_play_beep(520.0f, 0.04f);
    }
    int delta = 0;
    if (pad->pressed & RV_BTN_LEFT)  delta = -1;
    if (pad->pressed & RV_BTN_RIGHT) delta =  1;
    if (pad->pressed & RV_BTN_L1)    delta = -5;
    if (pad->pressed & RV_BTN_R1)    delta =  5;

    if (delta != 0) {
        if (g_menu_row == 0 && g_track_count > 1) {
            g_sel_track = (g_sel_track + delta % g_track_count + g_track_count) % g_track_count;
            ps2_audio_play_beep(660.0f, 0.04f);
        } else if (g_menu_row == 1 && g_car_count > 1) {
            g_sel_car = (g_sel_car + delta % g_car_count + g_car_count) % g_car_count;
            ps2_audio_play_beep(660.0f, 0.04f);
        } else if (g_menu_row == 2) {
            g_handling_mode = (g_handling_mode == RV_HANDLING_ARCADE)
                ? RV_HANDLING_SIMULATION : RV_HANDLING_ARCADE;
            ps2_audio_play_beep(740.0f, 0.04f);
        } else if (g_menu_row == 3) {
            int step = (delta > 0) ? 1 : -1;
            g_ai_preset = (g_ai_preset + step + 4) % 4;
            ps2_audio_play_beep(780.0f, 0.04f);
        }
    }
    if ((pad->pressed & (RV_BTN_CROSS | RV_BTN_START)) != 0) {
        if (load_race_assets(g_sel_track, g_sel_car)) {
            *state = STATE_RACE;
            return;
        }
    }

    ps2_audio_update(0.0f, false, 0, false);

    plat_begin_frame(rv_rgba(12, 20, 42, 255));

    /* Header banner */
    plat_draw_rect(32.0f, 16.0f, 576.0f, 54.0f, rv_rgba(22, 38, 76, 230));
    plat_draw_rect(32.0f, 66.0f, 576.0f, 4.0f,  rv_rgba(255, 195, 30, 255));
    plat_draw_text(48.0f, 22.0f, 2.1f, rv_rgba(255, 215, 40, 255), "RE-VOLT PS2 ENGINE v0.8");
    plat_draw_text(48.0f, 48.0f, 0.98f, rv_rgba(165, 220, 255, 255),
                   "ALL 11 POWER-UPS + 3D BODY AURAS + GS FOG + VU0 60FPS");

    /* Selection box (5 rows: Track, Car + Stats, Mode, Opponents, Start) */
    plat_draw_rect(40.0f, 76.0f, 560.0f, 238.0f, rv_rgba(0, 0, 0, 180));

    uint32_t c_hi  = rv_rgba(255, 235, 70, 255);
    uint32_t c_dim = rv_rgba(205, 215, 230, 255);

    if (g_menu_row == 0) plat_draw_rect(50.0f,  82.0f, 540.0f, 32.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 1) plat_draw_rect(50.0f, 118.0f, 540.0f, 66.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 2) plat_draw_rect(50.0f, 188.0f, 540.0f, 42.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 3) plat_draw_rect(50.0f, 234.0f, 540.0f, 34.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 4) plat_draw_rect(50.0f, 272.0f, 540.0f, 36.0f, rv_rgba(45, 130, 65, 225));

    const rv_track_entry_t *te = &g_tracks[g_sel_track];
    const rv_car_entry_t   *ce = &g_cars[g_sel_car];

    plat_draw_text(60.0f, 91.0f, 1.3f, (g_menu_row == 0) ? c_hi : c_dim,
                   "TRACK %02d/%02d: < %.18s >", g_sel_track + 1, g_track_count, te->display_name);
    plat_draw_text(520.0f, 93.0f, 1.0f, rv_rgba(120, 240, 175, 255), "[%.6s]", te->category);

    plat_draw_text(60.0f, 125.0f, 1.3f, (g_menu_row == 1) ? c_hi : c_dim,
                   "CAR   %02d/%02d: < %.16s >", g_sel_car + 1, g_car_count, ce->display_name);
    plat_draw_text(494.0f, 127.0f, 1.0f, rv_rgba(255, 210, 95, 255), "[%.3s/%.4s]", ce->drive, ce->fuel_cls);

    char s_spd[16], s_acc[16], s_wgt[16];
    snprintf(s_spd, sizeof(s_spd), "%.0fMPH", ce->top_speed);
    float acc_disp = RV_CLAMP(ce->acc, 2.0f, 12.5f);
    snprintf(s_acc, sizeof(s_acc), "%.1f", acc_disp);
    snprintf(s_wgt, sizeof(s_wgt), "%.1fKG", ce->mass);

    draw_stat_bar(62.0f,  150.0f, 138.0f, "SPD", (ce->top_speed - 24.0f) / 26.0f, rv_rgba(65, 235, 120, 255), s_spd);
    draw_stat_bar(248.0f, 150.0f, 132.0f, "ACC", (acc_disp - 3.0f) / 9.5f,        rv_rgba(255, 200, 55, 255), s_acc);
    draw_stat_bar(416.0f, 150.0f, 118.0f, "WGT", (ce->mass - 0.6f) / 2.6f,        rv_rgba(110, 195, 255, 255), s_wgt);
    plat_draw_text(62.0f, 168.0f, 0.92f, rv_rgba(180, 215, 245, 255),
                   "RATING: %-8s  ENGINE: %s  DRIVE: %s  L1/R1:+/-5",
                   car_rating_label(ce->rating), ce->fuel_cls, ce->drive);

    const char *mode_lbl = (g_handling_mode == RV_HANDLING_ARCADE) ? "ARCADE" : "SIMULATION";
    const char *mode_desc = (g_handling_mode == RV_HANDLING_ARCADE)
        ? "HIGH GRIP, STABLE JUMPS & SNAPPY RC HANDLING"
        : "RAW 6-DOF WEIGHT, REAL DRIFT, FULL ROLL & MANUAL FLIP";
    plat_draw_text(60.0f, 195.0f, 1.3f, (g_menu_row == 2) ? c_hi : c_dim,
                   "MODE      : < %s >", mode_lbl);
    plat_draw_text(60.0f, 214.0f, 0.92f, rv_rgba(160, 225, 255, 255), "%s", mode_desc);

    static const char *AI_LABELS[4] = {
        "SOLO PRACTICE",
        "2 AI RIVALS (3 CARS)",
        "5 AI RIVALS (6 CARS)",
        "7 AI FULL GRID (8 CARS)"
    };
    plat_draw_text(60.0f, 243.0f, 1.25f, (g_menu_row == 3) ? c_hi : c_dim,
                   "OPPONENTS : < %s >", AI_LABELS[RV_CLAMP(g_ai_preset, 0, 3)]);

    plat_draw_text(196.0f, 280.0f, 1.8f, (g_menu_row == 4) ? c_hi : rv_rgba(140, 255, 160, 255),
                   "START RACE [X]");

    /* Controls & status */
    plat_draw_rect(40.0f, 320.0f, 560.0f, 104.0f, rv_rgba(0, 0, 0, 160));
    plat_draw_text(56.0f, 328.0f, 1.15f, rv_rgba(255, 200, 90, 255), "DUALSHOCK 2 CONTROLS:");
    plat_draw_text(56.0f, 346.0f, 1.0f, rv_rgba(220, 225, 235, 255),
                   "X/R2:GAS  SQ:BRAKE/REV  O:DRIFT  L2:USE POWER-UP");
    plat_draw_text(56.0f, 364.0f, 1.0f, rv_rgba(220, 225, 235, 255),
                   "TRI:FLIP  R1:CAMERA  L1:REAR VIEW  SEL:DEBUG  START:MENU");
    plat_draw_text(56.0f, 388.0f, 1.1f, rv_rgba(130, 255, 170, 255),
                   "PAD:%s AUDIO:%s FPS:%.1f | %.24s",
                   pad->connected ? (pad->analog ? "DS2" : "DIG") : "NONE",
                   ps2_audio_is_ready() ? "SPU2" : "OFF",
                   plat_get_fps(),
                   g_status_msg);

    plat_end_frame();
}

static void run_race_frame(const rv_pad_state_t *pad, rv_game_state_t *state) {
    if (pad->pressed & RV_BTN_START) {
        ps2_audio_play_beep(440.0f, 0.06f);
        *state = STATE_MENU;
        return;
    }
    if (pad->pressed & RV_BTN_SELECT) {
        g_hud_mode = (g_hud_mode + 1) % 3; /* 0=OFF, 1=COMPACT, 2=HW PROFILER */
        ps2_audio_play_beep(600.0f + 120.0f * (float)g_hud_mode, 0.04f);
    }
    if (pad->pressed & RV_BTN_R1) {
        g_cam_mode = (g_cam_mode + 1) % 3;
        g_cam_toast_timer = 1.6f;
        ps2_audio_play_beep(700.0f, 0.04f);
    }

    bool look_back = (pad->buttons & RV_BTN_L1) != 0;
    if (g_prev_look_back && !look_back) {
        g_cam.initialized = false;
    }
    g_prev_look_back = look_back;

    float dt = plat_get_dt();
    if (g_cam_toast_timer > 0.0f) {
        g_cam_toast_timer -= dt;
        if (g_cam_toast_timer < 0.0f) g_cam_toast_timer = 0.0f;
    }

    /* Map DualShock 2 -> Player RC car input */
    rv_car_input_t p_in;
    memset(&p_in, 0, sizeof(p_in));
    if (pad->buttons & (RV_BTN_CROSS | RV_BTN_R2)) p_in.throttle  = 1.0f;
    if (pad->buttons & RV_BTN_SQUARE)              p_in.brake     = 1.0f;
    if (pad->buttons & RV_BTN_CIRCLE)              p_in.handbrake = true;
    if (pad->pressed & RV_BTN_TRIANGLE) {
        p_in.flip_car = true;
        ps2_audio_play_sweep(340.0f, 760.0f, 0.16f);
    }

    float steer = pad->lx;
    if (pad->buttons & RV_BTN_LEFT)  steer = -1.0f;
    if (pad->buttons & RV_BTN_RIGHT) steer =  1.0f;
    p_in.steer = RV_CLAMP(steer, -1.0f, 1.0f);

    /* Fire Power-Up with L2! (Hold L1 rear-view + L2 to toss Water Balloon / Ball backward!) */
    uint32_t wpn_sfx = 0;
    if (g_hud_mode == 2 && (pad->pressed & RV_BTN_UP)) {
        /* Debug quick-test weapon cycler when HW PROFILER is visible! */
        g_debug_wpn_idx = (g_debug_wpn_idx % RV_PWR_COUNT) + 1;
        rv_weapons_give_powerup(&g_weapons, 0, (rv_powerup_t)g_debug_wpn_idx, g_racer_phys);
        wpn_sfx |= RV_WPN_SFX_PICKUP;
    }
    if (pad->pressed & RV_BTN_L2) {
        wpn_sfx |= rv_weapons_fire(&g_weapons, 0, g_racer_phys, g_racer_params, g_racer_count, look_back);
    }

    /* Step Player + up to 7 AI cars through the EXACT SAME 6-DOF physics engine! */
    uint64_t t_phys0 = plat_get_time_us();
    rv_inst_colliders_t inst_cols = {
        &g_fin, g_inst_ncps, g_inst_model_count,
        g_solid_fin_indices, g_solid_fin_count
    };
    rv_car_step(&g_racer_phys[0], &g_racer_params[0], &g_ncp, &inst_cols, &p_in, dt);
    record_car_skidmarks(0);

    for (int c = 1; c < g_racer_count; ++c) {
        rv_car_input_t ai_in;
        rv_ai_update(&g_racer_ai[c], &g_racer_phys[c], &g_fan, dt, &ai_in);
        rv_car_step(&g_racer_phys[c], &g_racer_params[c], &g_ncp, &inst_cols, &ai_in, dt);
        record_car_skidmarks(c);
        if (rv_weapons_ai_should_fire(&g_weapons, c, g_racer_phys, g_racer_count)) {
            wpn_sfx |= rv_weapons_fire(&g_weapons, c, g_racer_phys, g_racer_params, g_racer_count, false);
        }
    }

    /* Resolve elastic 6-DOF car-vs-car collisions & Hot-Potato Bomb passing! */
    for (int a = 0; a < g_racer_count; ++a) {
        for (int b = a + 1; b < g_racer_count; ++b) {
            if (rv_cars_resolve_collision(&g_racer_phys[a], &g_racer_params[a],
                                          &g_racer_phys[b], &g_racer_params[b])) {
                wpn_sfx |= rv_weapons_on_car_bump(&g_weapons, a, b, g_racer_phys);
            }
        }
    }

    /* Compute real-time race ranks (1..8) for authentic position-weighted pickup odds! */
    int racer_ranks[RV_MAX_RACERS];
    compute_all_ranks(racer_ranks);

    /* Step all 11 pickups, roulette, projectiles, balls, clones, shockwaves, bombs & FX particles */
    wpn_sfx |= rv_weapons_update(&g_weapons, g_racer_phys, g_racer_params, racer_ranks, g_racer_count, &g_ncp, dt);

    rv_car_state_t  *pcar = &g_racer_phys[0];
    rv_car_params_t *ppar = &g_racer_params[0];

    rv_chase_cam_update(&g_cam, pcar, &g_ncp, &inst_cols, g_cam_mode, look_back, dt);
    uint64_t t_phys1 = plat_get_time_us();

    /* Audio engine (Electric vs Glow timbre) + collision & power-up SFX */
    if (pcar->collision_impulse > 160.0f) {
        ps2_audio_play_crash(RV_CLAMP(pcar->collision_impulse / 900.0f, 0.2f, 1.0f));
    }
    if (wpn_sfx & RV_WPN_SFX_BOMB_BOOM) {
        ps2_audio_play_crash(1.0f);
    } else if (wpn_sfx & RV_WPN_SFX_HIT) {
        ps2_audio_play_crash(0.92f);
    } else if (wpn_sfx & RV_WPN_SFX_ELECTRO) {
        ps2_audio_play_sweep(1320.0f, 440.0f, 0.24f);
    } else if (wpn_sfx & RV_WPN_SFX_SHOCKWAVE) {
        ps2_audio_play_sweep(780.0f, 160.0f, 0.28f);
    } else if (wpn_sfx & RV_WPN_SFX_TURBO) {
        ps2_audio_play_sweep(420.0f, 1340.0f, 0.24f);
    } else if (wpn_sfx & RV_WPN_SFX_FIRE) {
        ps2_audio_play_sweep(980.0f, 320.0f, 0.14f);
    } else if (wpn_sfx & RV_WPN_SFX_PICKUP) {
        ps2_audio_play_sweep(560.0f, 1180.0f, 0.14f);
    } else if (wpn_sfx & RV_WPN_SFX_BOMB_TICK) {
        ps2_audio_play_beep(920.0f, 0.05f);
    } else if (wpn_sfx & RV_WPN_SFX_OIL) {
        ps2_audio_play_sweep(300.0f, 180.0f, 0.12f);
    }
    ps2_audio_update(pcar->engine_rpm_norm, true, ppar->car_class, pcar->turbo_timer > 0.0f);
    uint64_t t_aud1 = plat_get_time_us();

    /* Track progress & lap timing */
    g_lap_time += dt;
    if (g_fan.count > 0) {
        g_player_fan_node = rv_fan_find_nearest(&g_fan, pcar->pos, g_player_fan_node);
    }
    if (g_taz.count > 0 && g_taz.max_id >= 4) {
        int32_t zid = rv_taz_find_zone(&g_taz, pcar->pos);
        if (zid >= 0) {
            g_cur_zone = (int)zid;
            if (zid > g_max_zone_seen && zid <= g_max_zone_seen + 4) {
                g_max_zone_seen = (int)zid;
            }
            if (zid == 0 && g_max_zone_seen >= (g_taz.max_id * 3) / 4 && g_lap_time > 5.0f) {
                if (g_best_lap_time <= 0.0f || g_lap_time < g_best_lap_time) {
                    g_best_lap_time = g_lap_time;
                }
                g_lap_num++;
                g_lap_time      = 0.0f;
                g_max_zone_seen = 0;
                ps2_audio_play_beep(1046.0f, 0.18f);
            }
        }
    } else {
        float dx = pcar->pos.x - g_inf.start_pos.x;
        float dz = pcar->pos.z - g_inf.start_pos.z;
        float dist_start = sqrtf(dx * dx + dz * dz);
        if (!g_left_start && dist_start > 1100.0f) {
            g_left_start = true;
        } else if (g_left_start && dist_start < 260.0f && g_lap_time > 5.0f) {
            if (g_best_lap_time <= 0.0f || g_lap_time < g_best_lap_time) {
                g_best_lap_time = g_lap_time;
            }
            g_lap_num++;
            g_lap_time   = 0.0f;
            g_left_start = false;
            ps2_audio_play_beep(1046.0f, 0.18f);
        }
    }

    /* ---- 3D Render Pass (GS 640x448 PSMCT16S + PSMZ24 + Dynamic VRAM LRU!) ---- */
    uint64_t t_ren0 = plat_get_time_us();
    uint32_t sky_col = rv_rgba(g_inf.fog_color[0], g_inf.fog_color[1], g_inf.fog_color[2], 255);
    plat_begin_frame(sky_col);
    plat_set_ztest(true);

    rv_camera_t rcam;
    rcam.eye       = g_cam.eye;
    rcam.target    = g_cam.target;
    rcam.down_hint = g_cam.up_down_hint;
    rcam.fov_y_deg = (pcar->turbo_timer > 0.0f) ? 68.0f : 62.0f;
    rcam.z_near    = 14.0f;
    /* Adaptive Far-Clip + PS2 GS Hardware Atmospheric Distance Fog (zero abrupt cutoff!) */
    float max_far  = (g_racer_count >= 5) ? 8400.0f : 10200.0f;
    rcam.z_far     = RV_CLAMP(g_inf.far_clip, 5600.0f, max_far);
    rcam.fog_enable = true;
    rcam.fog_end    = rcam.z_far * 0.90f;
    rcam.fog_start  = RV_CLAMP(rcam.z_far * 0.48f, 2200.0f, rcam.fog_end - 1800.0f);
    if (g_inf.fog_start > 1500.0f && g_inf.fog_start < rcam.fog_start) {
        rcam.fog_start = g_inf.fog_start;
    }
    if (g_has_skybox) {
        int luma = ((int)g_inf.fog_color[0] + (int)g_inf.fog_color[1] + (int)g_inf.fog_color[2]) / 3;
        if (luma > 80) {
            /* Bright outdoor skybox: soft pale atmospheric horizon mist */
            rcam.fog_r = (uint8_t)(((int)g_inf.fog_color[0] + 232) / 2);
            rcam.fog_g = (uint8_t)(((int)g_inf.fog_color[1] + 240) / 2);
            rcam.fog_b = (uint8_t)(((int)g_inf.fog_color[2] + 248) / 2);
        } else {
            /* Night/dark skybox (e.g. Toytanic 2): deep night mist */
            rcam.fog_r = (uint8_t)RV_MAX((int)g_inf.fog_color[0], 14);
            rcam.fog_g = (uint8_t)RV_MAX((int)g_inf.fog_color[1], 18);
            rcam.fog_b = (uint8_t)RV_MAX((int)g_inf.fog_color[2], 28);
        }
    } else {
        rcam.fog_r = g_inf.fog_color[0];
        rcam.fog_g = g_inf.fog_color[1];
        rcam.fog_b = g_inf.fog_color[2];
    }

    rv_render_begin(&rcam);
    if (g_has_skybox) {
        rv_render_skybox(&rcam);
    }
    rv_render_world(&g_world);

    /* Render visible .fin track instances: medium/large props stay visible until 100% inside fog! */
    int props_vis = 0;
    for (int32_t i = 0; i < g_fin.count; ++i) {
        const rv_instance_t *it = &g_fin.items[i];
        if (it->model_idx < 0 || it->model_idx >= g_inst_model_count) continue;
        const rv_mesh_t *im = &g_inst_models[it->model_idx].mesh;
        rv_mat4_t mtx;
        rv_mat4_identity(&mtx);
        mtx.m[0][0] = it->rot[0]; mtx.m[0][1] = it->rot[3]; mtx.m[0][2] = it->rot[6]; mtx.m[0][3] = it->pos.x;
        mtx.m[1][0] = it->rot[1]; mtx.m[1][1] = it->rot[4]; mtx.m[1][2] = it->rot[7]; mtx.m[1][3] = it->pos.y;
        mtx.m[2][0] = it->rot[2]; mtx.m[2][1] = it->rot[5]; mtx.m[2][2] = it->rot[8]; mtx.m[2][3] = it->pos.z;
        rv_vec3_t world_center = rv_mat4_mul_point(&mtx, im->bound_center);
        float prop_max_d = (im->bound_radius < 45.0f) ? 4800.0f : rcam.z_far;
        if (!rv_render_sphere_visible_dist(world_center, im->bound_radius + 80.0f, prop_max_d, NULL)) continue;
        props_vis++;
        rv_render_mesh_transformed(im, &mtx, RV_TPAGE_USE_MESH);
    }

    /* Flush world/prop textured batches before rendering 3D skidmarks & effects */
    rv_render_flush();

    /* Dynamic 3D Tire Skidmarks (frustum + distance culled: skips offscreen/distant marks!) */
    int skids_drawn = 0;
    for (int i = 0; i < RV_MAX_SKIDS; ++i) {
        const rv_skid_seg_t *sk = &g_skids[i];
        if (!sk->active) continue;
        if (!rv_render_sphere_visible_dist(sk->center, 55.0f, 2000.0f, NULL)) continue;
        skids_drawn++;
        rv_render_quad_3d_flat(sk->p[0], sk->p[1], sk->p[2], sk->p[3], sk->rgba);
    }

    /* Pickups, Projectiles, Oil Slicks & Shockwaves */
    render_pickups_and_weapons();

    /* Complete RC Cars (up to 8 racers! Streamed through VRAM LRU + Distance LOD!) */
    int cars_vis = 0;
    for (int c = 0; c < g_racer_count; ++c) {
        if (render_racer_complete(c, (c == 0 && g_cam_mode == 1), rcam.z_far)) {
            cars_vis++;
        }
    }
    rv_render_end();
    uint64_t t_ren1 = plat_get_time_us();

    /* Update real PS2 Hardware Profiler metrics (EMA smoothed for clean TV readability) */
    {
        float cur_phys = (float)(t_phys1 - t_phys0) * 0.001f;
        float cur_aud  = (float)(t_aud1  - t_phys1) * 0.001f;
        float cur_ren  = (float)(t_ren1  - t_ren0)  * 0.001f;
        float gs_exec = 0.0f, vsync_w = 0.0f;
        plat_get_gs_timings_ms(&gs_exec, &vsync_w);
        uint32_t gq_used = 0, gq_tot = 2u * 1024u * 1024u;
        plat_get_gif_queue_usage(&gq_used, &gq_tot);

        float a = 0.14f;
        g_prof.phys_ms       += (cur_phys - g_prof.phys_ms)       * a;
        g_prof.audio_ms      += (cur_aud  - g_prof.audio_ms)      * a;
        g_prof.render_ee_ms  += (cur_ren  - g_prof.render_ee_ms)  * a;
        g_prof.gs_exec_ms    += (gs_exec  - g_prof.gs_exec_ms)    * a;
        g_prof.vsync_wait_ms += (vsync_w  - g_prof.vsync_wait_ms) * a;
        g_prof.frame_ms       = g_prof.phys_ms + g_prof.audio_ms + g_prof.render_ee_ms + g_prof.gs_exec_ms + g_prof.vsync_wait_ms;
        float busy_ms         = g_prof.phys_ms + g_prof.audio_ms + g_prof.render_ee_ms + g_prof.gs_exec_ms;
        g_prof.ee_busy_pct    = RV_CLAMP((busy_ms / 16.667f) * 100.0f, 0.0f, 199.0f);
        g_prof.gif_q_used     = gq_used;
        g_prof.gif_q_total    = gq_tot;
        if (gq_used > g_prof.gif_q_peak) g_prof.gif_q_peak = gq_used;

        float inst_fps = (dt > 0.002f) ? (1.0f / dt) : 60.0f;
        if (inst_fps < g_fps_min_window) g_fps_min_window = inst_fps;
        g_fps_min_timer += dt;
        if (g_fps_min_timer >= 2.0f) {
            g_prof.fps_min   = g_fps_min_window;
            g_fps_min_window = plat_get_fps();
            g_fps_min_timer  = 0.0f;
        }
    }

    /* ---- 2D HUD Pass ---- */
    char cur_t[24], best_t[24];
    format_time(g_lap_time, cur_t, sizeof(cur_t));
    format_time(g_best_lap_time, best_t, sizeof(best_t));

    /* Top-left race timing + live position (POS 1/3) */
    plat_draw_rect(28.0f, 20.0f, 274.0f, 78.0f, rv_rgba(0, 0, 0, 165));
    plat_draw_text(36.0f, 26.0f, 1.35f, rv_rgba(255, 220, 45, 255),
                   "LAP %d  TIME %s", g_lap_num, cur_t);
    plat_draw_text(36.0f, 44.0f, 1.25f, rv_rgba(140, 255, 175, 255),
                   "BEST %s ZN %02d/%02d", best_t, g_cur_zone, g_taz.max_id);
    if (g_racer_count > 1) {
        int rpos = compute_player_position();
        plat_draw_text(36.0f, 62.0f, 1.25f, rv_rgba(255, 185, 70, 255),
                       "POS %d/%d  %.12s [%s]", rpos, g_racer_count, ppar->name,
                       (ppar->car_class == 1) ? "GLOW" : "ELEC");
    } else {
        plat_draw_text(36.0f, 62.0f, 1.1f, rv_rgba(190, 215, 255, 255),
                       "%.14s-%.10s [%s]", g_inf.name, ppar->name,
                       (g_handling_mode == RV_HANDLING_ARCADE) ? "ARC" : "SIM");
    }
    plat_draw_text(36.0f, 80.0f, 0.95f, rv_rgba(165, 205, 240, 255),
                   "%.18s [%s]", g_inf.name, (g_handling_mode == RV_HANDLING_ARCADE) ? "ARC" : "SIM");

    /* Firework Lock-On Target Reticle (Fxpage1.BMP white crosshair over locked rival!) */
    const rv_racer_weapon_t *pslot = &g_weapons.slots[0];
    if (pslot->roulette_timer <= 0.0f &&
        (pslot->held == RV_PWR_FIREWORK || pslot->held == RV_PWR_FIREWORK_PACK)) {
        int tgt = rv_weapons_find_lock_target(g_racer_phys, 0, g_racer_count);
        if (tgt > 0) {
            float sx = 0.0f, sy = 0.0f;
            rv_vec3_t tpos = rv_v3(g_racer_phys[tgt].pos.x, g_racer_phys[tgt].pos.y - 16.0f, g_racer_phys[tgt].pos.z);
            if (rv_render_project_point(tpos, &sx, &sy)) {
                float rsz = 20.0f + 3.0f * sinf(g_weapons.anim_time * 16.0f);
                if (g_has_fx1) {
                    rv_render_hud_sprite(RV_TPAGE_FX1, sx - rsz, sy - rsz, rsz * 2.0f, rsz * 2.0f,
                                         32.0f, 224.0f, 64.0f, 256.0f, rv_rgba(255, 85, 45, 255), true);
                } else {
                    plat_draw_text(sx - 12.0f, sy - 6.0f, 1.3f, rv_rgba(255, 70, 50, 255), "[+]");
                }
            }
        }
    }

    /* Official Re-Volt Power-Up HUD Box (Fxpage2.BMP metallic frame + all 11 icons + live timers!) */
    bool show_pwr_box = (pslot->roulette_timer > 0.0f || pslot->held != RV_PWR_NONE ||
                         pcar->turbo_timer > 0.0f || pcar->electro_timer > 0.0f ||
                         pcar->bomb_timer > 0.0f || pcar->zapped_timer > 0.0f ||
                         pcar->water_slow_timer > 0.0f || pcar->oil_spin_timer > 0.0f ||
                         pcar->star_flash_timer > 0.0f);
    if (show_pwr_box) {
        float bx = 28.0f, by = 354.0f;
        plat_draw_rect(bx, by, 260.0f, 68.0f, rv_rgba(8, 16, 36, 195));

        /* Pick which icon to render inside the official metallic frame */
        rv_powerup_t icon_pwr = RV_PWR_NONE;
        if (pslot->roulette_timer > 0.0f)       icon_pwr = pslot->roulette_show;
        else if (pslot->held != RV_PWR_NONE)    icon_pwr = pslot->held;
        else if (pcar->bomb_timer > 0.0f)       icon_pwr = RV_PWR_BOMB;
        else if (pcar->turbo_timer > 0.0f)      icon_pwr = RV_PWR_BATTERY;
        else if (pcar->electro_timer > 0.0f)    icon_pwr = RV_PWR_ELECTRO;
        else if (pcar->star_flash_timer > 0.0f) icon_pwr = RV_PWR_GLOBAL_STAR;
        else if (pcar->oil_spin_timer > 0.0f)   icon_pwr = RV_PWR_OIL;
        else if (pcar->water_slow_timer > 0.0f) icon_pwr = RV_PWR_WBALLOON;

        if (g_has_fx2) {
            /* Official metallic Re-Volt pickup frame (192..256, 152..220 on Fxpage2.BMP) */
            rv_render_hud_sprite(RV_TPAGE_FX2, bx + 6.0f, by + 6.0f, 56.0f, 56.0f,
                                 192.0f, 152.0f, 256.0f, 220.0f, rv_rgba(255, 255, 255, 255), false);
            if (icon_pwr != RV_PWR_NONE) {
                float u0, v0, u1, v1;
                powerup_fx2_uv(icon_pwr, &u0, &v0, &u1, &v1);
                rv_render_hud_sprite(RV_TPAGE_FX2, bx + 12.0f, by + 12.0f, 44.0f, 44.0f,
                                     u0, v0, u1, v1, rv_rgba(255, 255, 255, 255), false);
            }
        }

        float tx = bx + 68.0f;
        if (pslot->roulette_timer > 0.0f) {
            plat_draw_text(tx, by + 12.0f, 1.05f, rv_rgba(255, 230, 80, 255), "PICKUP ROULETTE...");
            plat_draw_text(tx, by + 34.0f, 1.25f, rv_rgba(120, 240, 255, 255), "%s",
                           rv_powerup_name(pslot->roulette_show));
        } else if (pslot->held != RV_PWR_NONE) {
            if (pslot->ammo > 1) {
                plat_draw_text(tx, by + 12.0f, 1.05f, rv_rgba(140, 255, 160, 255),
                               "READY [L2]  AMMO x%d", pslot->ammo);
            } else {
                plat_draw_text(tx, by + 12.0f, 1.05f, rv_rgba(140, 255, 160, 255), "POWER-UP [L2]:");
            }
            plat_draw_text(tx, by + 34.0f, 1.25f, rv_rgba(255, 235, 70, 255), "%s",
                           rv_powerup_name(pslot->held));
        } else if (pcar->bomb_timer > 0.0f) {
            uint32_t bcol = (pcar->bomb_timer < 3.0f) ? rv_rgba(255, 65, 45, 255) : rv_rgba(255, 175, 55, 255);
            plat_draw_text(tx, by + 12.0f, 1.15f, bcol, "BOMB! BUMP A RIVAL!");
            plat_draw_text(tx, by + 34.0f, 1.50f, bcol, "BOOM IN %.1fS", pcar->bomb_timer);
        } else if (pcar->turbo_timer > 0.0f) {
            plat_draw_text(tx, by + 12.0f, 1.05f, rv_rgba(255, 165, 40, 255), "ORANGE AURA ACTIVE");
            plat_draw_text(tx, by + 34.0f, 1.40f, rv_rgba(255, 185, 50, 255), "BATTERY %.1fS", pcar->turbo_timer);
        } else if (pcar->electro_timer > 0.0f) {
            plat_draw_text(tx, by + 12.0f, 1.05f, rv_rgba(90, 215, 255, 255), "BLUE AURA ACTIVE");
            plat_draw_text(tx, by + 34.0f, 1.40f, rv_rgba(120, 235, 255, 255), "ELECTRO %.1fS", pcar->electro_timer);
        } else if (pcar->zapped_timer > 0.0f) {
            plat_draw_text(tx, by + 22.0f, 1.35f, rv_rgba(145, 195, 255, 255), "ZAPPED! %.1fS", pcar->zapped_timer);
        } else if (pcar->water_slow_timer > 0.0f) {
            plat_draw_text(tx, by + 22.0f, 1.35f, rv_rgba(105, 205, 255, 255), "DRENCHED! %.1fS", pcar->water_slow_timer);
        } else if (pcar->oil_spin_timer > 0.0f) {
            plat_draw_text(tx, by + 22.0f, 1.35f, rv_rgba(255, 110, 90, 255), "OIL SPINOUT!");
        } else if (pcar->star_flash_timer > 0.0f) {
            plat_draw_text(tx, by + 22.0f, 1.35f, rv_rgba(255, 235, 75, 255), "GLOBAL PULSE!");
        }
    }

    /* Rear-view indicator (L1 held), camera switch toast (R1), and manual flip prompt (Triangle) */
    if (look_back) {
        plat_draw_rect(248.0f, 102.0f, 144.0f, 24.0f, rv_rgba(0, 0, 0, 185));
        plat_draw_text(262.0f, 108.0f, 1.3f, rv_rgba(255, 210, 60, 255), "REAR VIEW");
    } else if (g_cam_toast_timer > 0.0f) {
        static const char *CAM_NAMES[3] = { "CAM: CHASE", "CAM: HOOD", "CAM: HIGH" };
        plat_draw_rect(244.0f, 102.0f, 152.0f, 24.0f, rv_rgba(0, 0, 0, 185));
        plat_draw_text(258.0f, 108.0f, 1.3f, rv_rgba(140, 235, 255, 255), "%s", CAM_NAMES[g_cam_mode]);
    }
    if (pcar->down.y < -0.25f && pcar->flip_anim_timer <= 0.0f) {
        plat_draw_rect(144.0f, 178.0f, 352.0f, 36.0f, rv_rgba(120, 20, 20, 210));
        plat_draw_text(160.0f, 189.0f, 1.45f, rv_rgba(255, 240, 90, 255),
                       "FLIPPED! PRESS [TRIANGLE]");
    }

    /* Bottom-right digital speedometer & bar */
    plat_draw_rect(422.0f, 354.0f, 190.0f, 68.0f, rv_rgba(0, 0, 0, 170));
    plat_draw_text(434.0f, 362.0f, 2.4f,
                   (pcar->turbo_timer > 0.0f) ? rv_rgba(110, 255, 160, 255) : rv_rgba(255, 240, 80, 255),
                   "%02d MPH", (int)(pcar->speed_mph + 0.5f));
    plat_draw_text(434.0f, 388.0f, 1.15f, rv_rgba(170, 220, 255, 255),
                   "%s  W:%d/4", rv_material_name(pcar->surface_material), pcar->grounded_count);
    float bar_w = RV_CLAMP(pcar->engine_rpm_norm * 166.0f, 0.0f, 166.0f);
    plat_draw_rect(434.0f, 406.0f, 166.0f, 8.0f, rv_rgba(40, 40, 50, 220));
    plat_draw_rect(434.0f, 406.0f, bar_w,  8.0f,
                   (pcar->turbo_timer > 0.0f) ? rv_rgba(90, 235, 255, 255) : rv_rgba(50, 240, 100, 255));

    /* Top-right toggleable PS2 Hardware Monitor (Select cycles: OFF -> COMPACT -> HW PROFILER) */
    if (g_hud_mode == 1) {
        const rv_render_stats_t *st = rv_render_get_stats();
        const rv_vram_stats_t   *vs = rv_vram_get_stats();
        plat_draw_rect(342.0f, 20.0f, 270.0f, 78.0f, rv_rgba(0, 0, 0, 165));
        plat_draw_text(350.0f, 26.0f, 1.25f, rv_rgba(120, 255, 160, 255),
                       "FPS:%.1f  EE:%2.0f%%  TRIS:%u", plat_get_fps(), g_prof.ee_busy_pct, st->tris_submitted);
        plat_draw_text(350.0f, 42.0f, 1.1f, rv_rgba(210, 230, 255, 255),
                       "MESH:%u/%u CARS:%d/%d", st->meshes_visible, st->meshes_tested, cars_vis, g_racer_count);
        plat_draw_text(350.0f, 58.0f, 1.1f, rv_rgba(255, 210, 120, 255),
                       "EE:%.1fM  GS:%u/4096K",
                       (float)g_level_arena.used / (1024.0f * 1024.0f),
                       rv_vram_used_bytes() / 1024u);
        plat_draw_text(350.0f, 74.0f, 1.1f, rv_rgba(165, 235, 255, 255),
                       "LRU H:%u M:%u DMA:%uK/F",
                       vs->frame_hits, vs->frame_misses, vs->frame_dma_bytes / 1024u);
    } else if (g_hud_mode == 2) {
        const rv_render_stats_t *st = rv_render_get_stats();
        const rv_vram_stats_t   *vs = rv_vram_get_stats();
        float px = 316.0f, py = 18.0f, pw = 296.0f, ph = 148.0f;
        plat_draw_rect(px, py, pw, ph, rv_rgba(4, 10, 22, 195));

        /* 1. FPS + Emotion Engine Load % */
        uint32_t fps_col = (plat_get_fps() >= 55.0f) ? rv_rgba(110, 255, 150, 255)
                         : ((plat_get_fps() >= 35.0f) ? rv_rgba(255, 220, 75, 255) : rv_rgba(255, 95, 95, 255));
        plat_draw_text(px + 8.0f, py + 6.0f, 1.12f, fps_col,
                       "FPS:%4.1f MIN:%4.1f EE:%3.0f%%",
                       plat_get_fps(), g_prof.fps_min, g_prof.ee_busy_pct);

        /* 2. Stacked 16.67 ms EE CPU Budget Bar (PHYS green | 3D cyan | GS yellow | AUD magenta | VSYNC idle) */
        float bx = px + 8.0f, by = py + 22.0f, bw = pw - 16.0f, bh = 9.0f;
        plat_draw_rect(bx, by, bw, bh, rv_rgba(32, 38, 52, 230));
        float scale_ms = bw / 16.667f;
        float w_ph  = RV_CLAMP(g_prof.phys_ms      * scale_ms, 0.0f, bw);
        float w_3d  = RV_CLAMP(g_prof.render_ee_ms * scale_ms, 0.0f, bw - w_ph);
        float w_gs  = RV_CLAMP(g_prof.gs_exec_ms   * scale_ms, 0.0f, bw - w_ph - w_3d);
        float w_aud = RV_CLAMP(g_prof.audio_ms     * scale_ms, 0.0f, bw - w_ph - w_3d - w_gs);
        if (w_ph  > 0.5f) plat_draw_rect(bx,                   by, w_ph,  bh, rv_rgba(65, 235, 115, 255));
        if (w_3d  > 0.5f) plat_draw_rect(bx + w_ph,            by, w_3d,  bh, rv_rgba(70, 210, 255, 255));
        if (w_gs  > 0.5f) plat_draw_rect(bx + w_ph + w_3d,     by, w_gs,  bh, rv_rgba(255, 210, 55, 255));
        if (w_aud > 0.5f) plat_draw_rect(bx + w_ph + w_3d + w_gs, by, w_aud, bh, rv_rgba(235, 95, 235, 255));
        /* Red 16.67ms VBlank budget right edge tick */
        plat_draw_rect(bx + bw - 2.0f, by - 1.0f, 2.0f, bh + 2.0f, rv_rgba(255, 70, 70, 255));

        plat_draw_text(px + 8.0f, py + 35.0f, 0.95f, rv_rgba(205, 225, 245, 255),
                       "PH:%.1f 3D:%.1f GS:%.1f VS:%.1fMS",
                       g_prof.phys_ms, g_prof.render_ee_ms, g_prof.gs_exec_ms, g_prof.vsync_wait_ms);

        /* 3. Stacked 4096 KB GS VRAM Live Map (FB+ZB blue | LRU Pool amber | FREE green) */
        uint32_t v_used = rv_vram_used_bytes() / 1024u;
        uint32_t v_tex  = rv_vram_tex_bytes() / 1024u;
        uint32_t v_fb   = (v_used > v_tex) ? (v_used - v_tex) : 2240u;
        uint32_t v_free = (v_used < 4096u) ? (4096u - v_used) : 0u;

        float vy = py + 51.0f;
        plat_draw_rect(bx, vy, bw, 8.0f, rv_rgba(40, 125, 70, 210)); /* FREE green background */
        float w_fb  = RV_CLAMP(((float)v_fb  / 4096.0f) * bw, 0.0f, bw);
        float w_tex = RV_CLAMP(((float)v_tex / 4096.0f) * bw, 0.0f, bw - w_fb);
        plat_draw_rect(bx,        vy, w_fb,  8.0f, rv_rgba(60, 125, 235, 255));
        plat_draw_rect(bx + w_fb, vy, w_tex, 8.0f, rv_rgba(255, 175, 45, 255));

        plat_draw_text(px + 8.0f, py + 63.0f, 0.95f, rv_rgba(255, 215, 115, 255),
                       "GS:%uK FB:%uK LRU:%uK FR:%uK", v_used, v_fb, v_tex, v_free);

        /* 4. Dynamic LRU Streaming Cache & GIF DMA Bandwidth */
        plat_draw_text(px + 8.0f, py + 78.0f, 0.95f, rv_rgba(135, 240, 255, 255),
                       "LRU H:%u M:%u EV:%u DMA:%uK/F",
                       vs->frame_hits, vs->frame_misses, vs->frame_evictions, vs->frame_dma_bytes / 1024u);
        plat_draw_text(px + 8.0f, py + 92.0f, 0.95f, rv_rgba(185, 220, 255, 255),
                       "POOL:%u/%u REG:%u SKY:%u/6",
                       vs->resident_256, vs->pool_slots_256, vs->registered_count, st->sky_faces_drawn);

        /* 5. EE RAM Arena & GIF Packet Queue (Os_Queue / 2048 KB) */
        plat_draw_text(px + 8.0f, py + 107.0f, 0.95f, rv_rgba(220, 200, 255, 255),
                       "EE:%.1f/12M GIFQ:%u/%uK PK:%uK",
                       (float)g_level_arena.used / (1024.0f * 1024.0f),
                       g_prof.gif_q_used / 1024u,
                       g_prof.gif_q_total / 1024u,
                       g_prof.gif_q_peak / 1024u);

        /* 6. Geometry, Draw Calls & Live Slowdown Bottleneck Indicator! */
        const char *bot_tag = "OK60";
        uint32_t    bot_col = rv_rgba(115, 255, 155, 255);
        if (plat_get_fps() < 52.0f || g_prof.ee_busy_pct > 92.0f) {
            bot_col = rv_rgba(255, 95, 95, 255);
            if (g_prof.phys_ms > 4.0f)           bot_tag = "BOT:PH";
            else if (g_prof.render_ee_ms > 11.f) bot_tag = "BOT:3D";
            else if (st->draw_calls > 32u)       bot_tag = "BOT:DC";
            else                                 bot_tag = "DROP30";
        } else if (g_prof.ee_busy_pct > 78.0f || st->draw_calls > 28u) {
            bot_col = rv_rgba(255, 220, 75, 255);
            bot_tag = (st->draw_calls > 28u) ? "HI:DC" : "HI:EE";
        }
        plat_draw_text(px + 8.0f, py + 122.0f, 0.95f, rv_rgba(200, 250, 185, 255),
                       "TRI:%u DC:%u M:%u/%u",
                       st->tris_submitted, st->draw_calls, st->meshes_visible, st->meshes_tested);
        plat_draw_text(px + 8.0f, py + 136.0f, 0.92f, bot_col,
                       "C:%d/%d P:%d/%d %s [UP:WPN]", cars_vis, g_racer_count, props_vis, g_fin.count, bot_tag);
    }

    plat_end_frame();
}

void rv_game_run(void) {
    if (!plat_init()) {
        return;
    }

    rv_arena_init(&g_perm_arena, g_perm_mem, sizeof(g_perm_mem));
    rv_arena_init(&g_level_arena, g_level_mem, sizeof(g_level_mem));

    rv_vram_init();
    ps2_audio_init();
    load_manifest();

    rv_game_state_t state = STATE_MENU;
    rv_pad_state_t pad;

    while (1) {
        plat_pad_poll(&pad);
        if (state == STATE_MENU) {
            run_menu_frame(&pad, &state);
        } else {
            run_race_frame(&pad, &state);
        }
    }

    ps2_audio_shutdown();
    plat_shutdown();
}
