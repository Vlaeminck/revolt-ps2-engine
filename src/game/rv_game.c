#include "game/rv_game.h"
#include "common/rv_types.h"
#include "common/rv_math.h"
#include "common/rv_arena.h"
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
#define RV_LEVEL_ARENA_SIZE (12u * 1024u * 1024u) /* 12 MB level+car arena (leaves ~18 MB free in 32 MB EE RAM) */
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
    char  drive[8];    /* 4WD, FWD, RWD */
} rv_car_entry_t;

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
static int  g_menu_row  = 0; /* 0 = Track, 1 = Car, 2 = Mode (Arcade/Sim), 3 = Start */
static bool g_show_debug = true;
static int  g_cam_mode   = 0;
static bool g_prev_look_back = false;
static float g_cam_toast_timer = 0.0f;

/* Active race assets */
static rv_track_inf_t  g_inf;
static rv_world_t      g_world;
static rv_ncp_t        g_ncp;
static rv_fin_t        g_fin;
static rv_taz_t        g_taz;
static rv_prm_t        g_inst_models[RV_MAX_INST_MODELS];
static rv_ncp_t        g_inst_ncps[RV_MAX_INST_MODELS];
static bool            g_inst_has_ncp[RV_MAX_INST_MODELS];
static char            g_inst_names[RV_MAX_INST_MODELS][12];
static int             g_inst_model_count = 0;
static rv_car_params_t g_car_params;
static rv_prm_t        g_car_body;
static rv_prm_t        g_car_wheels[4];
static bool            g_has_wheels[4];
static int             g_tpages_loaded = 0;
static bool            g_has_skybox    = false;

static rv_car_state_t  g_car;
static rv_chase_cam_t  g_cam;

/* Time-trial / lap tracking (powered by .taz Track Zones when available) */
static int   g_lap_num       = 1;
static float g_lap_time      = 0.0f;
static float g_best_lap_time = 0.0f;
static bool  g_left_start    = false;
static int   g_cur_zone      = 0;
static int   g_max_zone_seen = 0;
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
            char line[128];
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
             *   CAR|COUGAR|Cougar|49.0|7.9|2.0|FWD */
            char *fields[8];
            int nf = 0;
            char *cur = line;
            while (nf < 8) {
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
            }
        }
    }

    if (g_track_count > 0 && g_car_count > 0) {
        snprintf(g_status_msg, sizeof(g_status_msg), "DISC OK (%dT/%dC)", g_track_count, g_car_count);
    }
    /* Fallback defaults if ASSETS.TXT was absent */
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

static bool load_race_assets(int track_idx, int car_idx) {
    rv_arena_reset(&g_level_arena);
    rv_vram_reset();

    memset(&g_inf, 0, sizeof(g_inf));
    memset(&g_world, 0, sizeof(g_world));
    memset(&g_ncp, 0, sizeof(g_ncp));
    memset(&g_fin, 0, sizeof(g_fin));
    memset(&g_taz, 0, sizeof(g_taz));
    memset(g_inst_models, 0, sizeof(g_inst_models));
    memset(g_inst_ncps, 0, sizeof(g_inst_ncps));
    memset(g_inst_has_ncp, 0, sizeof(g_inst_has_ncp));
    memset(g_inst_names, 0, sizeof(g_inst_names));
    g_inst_model_count = 0;
    memset(&g_car_params, 0, sizeof(g_car_params));
    memset(&g_car_body, 0, sizeof(g_car_body));
    memset(g_car_wheels, 0, sizeof(g_car_wheels));
    memset(g_has_wheels, 0, sizeof(g_has_wheels));
    g_tpages_loaded = 0;
    g_has_skybox    = false;

    const char *tid = g_tracks[track_idx].id;
    const char *cid = g_cars[car_idx].id;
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

    /* 4. Track PSMT8 textures (TEX_A.R2T .. TEX_J.R2T) + optional 6-sided Skybox -> GS VRAM */
    draw_loading_screen("UPLOADING PSMT8 TEXTURES & SKYBOX TO VRAM...");
    for (int p = 0; p < 10; ++p) {
        char letter = (char)('A' + p);
        snprintf(path, sizeof(path), "LEVELS/%s/TEX_%c.R2T", tid, letter);
        uint8_t *tbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
        if (tbuf && sz > 0) {
            rv_tex_t tex;
            if (rv_parse_r2t(tbuf, sz, &g_level_arena, &tex)) {
                if (rv_vram_upload_slot(p, &tex)) {
                    g_tpages_loaded++;
                }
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
                if (rv_vram_upload_slot(RV_TPAGE_SKY_FT + s, &stex)) {
                    sky_ok++;
                }
            }
        }
    }
    g_has_skybox = (sky_ok == 6);

    /* 4b. Track Instances (.fin + deduplicated .prm props) & Track Zones (.taz) */
    draw_loading_screen("LOADING TRACK PROPS (.FIN) & ZONES (.TAZ)...");
    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.FIN", tid);
    uint8_t *fin_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (fin_buf && rv_parse_fin(fin_buf, sz, &g_level_arena, &g_fin)) {
        for (int32_t i = 0; i < g_fin.count; ++i) {
            rv_instance_t *it = &g_fin.items[i];
            if (it->name[0] == '\0') continue;
            int found = -1;
            for (int m = 0; m < g_inst_model_count; ++m) {
                if (strcmp(g_inst_names[m], it->name) == 0) {
                    found = m;
                    break;
                }
            }
            if (found < 0 && g_inst_model_count < RV_MAX_INST_MODELS) {
                snprintf(path, sizeof(path), "LEVELS/%s/INST/%.8s.PRM", tid, it->name);
                uint8_t *mbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
                if (mbuf && rv_parse_prm(mbuf, sz, &g_level_arena, &g_inst_models[g_inst_model_count])) {
                    snprintf(g_inst_names[g_inst_model_count], sizeof(g_inst_names[0]), "%s", it->name);
                    /* Load companion solid collision .ncp for ramps, parked cars, barriers, etc. */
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

    snprintf(path, sizeof(path), "LEVELS/%s/WORLD.TAZ", tid);
    uint8_t *taz_buf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (taz_buf) {
        rv_parse_taz(taz_buf, sz, &g_level_arena, &g_taz);
    }

    /* 5. Car params, body, 4 wheels & texture */
    draw_loading_screen("LOADING RC CAR & WHEELS...");
    snprintf(path, sizeof(path), "CARS/%s/PARAMS.TXT", cid);
    uint8_t *pbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!pbuf || !rv_parse_car_params((const char *)pbuf, sz, &g_car_params)) {
        snprintf(g_status_msg, sizeof(g_status_msg), "ERR: PARSE %s", path);
        return false;
    }

    snprintf(path, sizeof(path), "CARS/%s/BODY.PRM", cid);
    uint8_t *bbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (!bbuf || !rv_parse_prm(bbuf, sz, &g_level_arena, &g_car_body)) {
        snprintf(g_status_msg, sizeof(g_status_msg), "ERR: PARSE %s", path);
        return false;
    }

    static const char *WHEEL_FILES[4] = { "WFL.PRM", "WFR.PRM", "WBL.PRM", "WBR.PRM" };
    for (int w = 0; w < 4; ++w) {
        snprintf(path, sizeof(path), "CARS/%s/%s", cid, WHEEL_FILES[w]);
        uint8_t *whbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
        if (whbuf && rv_parse_prm(whbuf, sz, &g_level_arena, &g_car_wheels[w])) {
            g_has_wheels[w] = true;
        }
    }

    snprintf(path, sizeof(path), "CARS/%s/CAR.R2T", cid);
    uint8_t *cbuf = plat_vfs_read_file(path, &g_level_arena, &sz);
    if (cbuf && sz > 0) {
        rv_tex_t ctex;
        if (rv_parse_r2t(cbuf, sz, &g_level_arena, &ctex)) {
            if (rv_vram_upload_slot(RV_TPAGE_CAR, &ctex)) {
                g_tpages_loaded++;
            }
        }
    }

    /* Initialize car physics & chase camera */
    rv_inst_colliders_t inst_cols = { &g_fin, g_inst_ncps, g_inst_model_count };
    g_car.handling_mode = g_handling_mode;
    rv_car_reset(&g_car, g_inf.start_pos, g_inf.start_rot);
    memset(&g_cam, 0, sizeof(g_cam));
    g_prev_look_back  = false;
    g_cam_toast_timer = 0.0f;
    rv_chase_cam_update(&g_cam, &g_car, &g_ncp, &inst_cols, g_cam_mode, false, 1.0f / 60.0f);

    g_lap_num       = 1;
    g_lap_time      = 0.0f;
    g_best_lap_time = 0.0f;
    g_left_start    = false;
    g_cur_zone      = 0;
    g_max_zone_seen = 0;

    snprintf(g_status_msg, sizeof(g_status_msg), "OK: %d TPAGES IN VRAM", g_tpages_loaded);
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

static void run_menu_frame(const rv_pad_state_t *pad, rv_game_state_t *state) {
    if (pad->pressed & RV_BTN_UP) {
        g_menu_row = (g_menu_row + 3) % 4;
        ps2_audio_play_beep(520.0f, 0.04f);
    }
    if (pad->pressed & RV_BTN_DOWN) {
        g_menu_row = (g_menu_row + 1) % 4;
        ps2_audio_play_beep(520.0f, 0.04f);
    }
    /* Fast paging (+5/-5) with R1/L1 across full 18-track / 34-car roster! */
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
        }
    }
    if ((pad->pressed & (RV_BTN_CROSS | RV_BTN_START)) != 0) {
        if (load_race_assets(g_sel_track, g_sel_car)) {
            *state = STATE_RACE;
            return;
        }
    }

    ps2_audio_update(0.0f, false);

    plat_begin_frame(rv_rgba(12, 20, 42, 255));

    /* Header banner */
    plat_draw_rect(32.0f, 18.0f, 576.0f, 58.0f, rv_rgba(22, 38, 76, 230));
    plat_draw_rect(32.0f, 72.0f, 576.0f, 4.0f,  rv_rgba(255, 195, 30, 255));
    plat_draw_text(48.0f, 26.0f, 2.2f, rv_rgba(255, 215, 40, 255), "RE-VOLT PS2 ENGINE");
    plat_draw_text(48.0f, 52.0f, 1.0f, rv_rgba(165, 220, 255, 255),
                   "NATIVE PS2 6-DOF ENGINE - FULL ROSTER (L1/R1: PAGE +/-5)");

    /* Selection box (4 rows: Track, Car + Live Stat Bars, Handling Mode, Start) */
    plat_draw_rect(40.0f, 84.0f, 560.0f, 224.0f, rv_rgba(0, 0, 0, 180));

    uint32_t c_hi  = rv_rgba(255, 235, 70, 255);
    uint32_t c_dim = rv_rgba(205, 215, 230, 255);

    if (g_menu_row == 0) plat_draw_rect(50.0f,  92.0f, 540.0f, 36.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 1) plat_draw_rect(50.0f, 132.0f, 540.0f, 72.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 2) plat_draw_rect(50.0f, 208.0f, 540.0f, 48.0f, rv_rgba(40, 80, 145, 215));
    if (g_menu_row == 3) plat_draw_rect(50.0f, 262.0f, 540.0f, 38.0f, rv_rgba(45, 130, 65, 225));

    const rv_track_entry_t *te = &g_tracks[g_sel_track];
    const rv_car_entry_t   *ce = &g_cars[g_sel_car];

    plat_draw_text(60.0f, 102.0f, 1.35f, (g_menu_row == 0) ? c_hi : c_dim,
                   "TRACK %02d/%02d: < %.18s >", g_sel_track + 1, g_track_count, te->display_name);
    plat_draw_text(520.0f, 104.0f, 1.0f, rv_rgba(120, 240, 175, 255), "[%.6s]", te->category);

    plat_draw_text(60.0f, 140.0f, 1.35f, (g_menu_row == 1) ? c_hi : c_dim,
                   "CAR   %02d/%02d: < %.18s >", g_sel_car + 1, g_car_count, ce->display_name);
    plat_draw_text(526.0f, 142.0f, 1.1f, rv_rgba(255, 210, 95, 255), "[%.3s]", ce->drive);

    /* Live 3-bar Car Stats Panel (Speed / Accel / Weight) */
    char s_spd[16], s_acc[16], s_wgt[16];
    snprintf(s_spd, sizeof(s_spd), "%.0fMPH", ce->top_speed);
    float acc_disp = RV_CLAMP(ce->acc, 2.0f, 12.5f);
    snprintf(s_acc, sizeof(s_acc), "%.1f", acc_disp);
    snprintf(s_wgt, sizeof(s_wgt), "%.1fKG", ce->mass);

    draw_stat_bar(62.0f,  166.0f, 138.0f, "SPD", (ce->top_speed - 24.0f) / 26.0f, rv_rgba(65, 235, 120, 255), s_spd);
    draw_stat_bar(248.0f, 166.0f, 132.0f, "ACC", (acc_disp - 3.0f) / 9.5f,        rv_rgba(255, 200, 55, 255), s_acc);
    draw_stat_bar(416.0f, 166.0f, 118.0f, "WGT", (ce->mass - 0.6f) / 2.6f,        rv_rgba(110, 195, 255, 255), s_wgt);
    plat_draw_text(62.0f, 184.0f, 0.95f, rv_rgba(180, 215, 245, 255),
                   "DRIVE: %s  |  D-PAD L/R: NEXT  |  L1/R1: JUMP +/-5", ce->drive);

    const char *mode_lbl = (g_handling_mode == RV_HANDLING_ARCADE) ? "ARCADE" : "SIMULATION";
    const char *mode_desc = (g_handling_mode == RV_HANDLING_ARCADE)
        ? "HIGH GRIP, STABLE JUMPS & SNAPPY RC HANDLING"
        : "RAW 6-DOF WEIGHT, REAL DRIFT, FULL ROLL & MANUAL FLIP";
    plat_draw_text(60.0f, 216.0f, 1.4f, (g_menu_row == 2) ? c_hi : c_dim,
                   "MODE  : < %s >", mode_lbl);
    plat_draw_text(60.0f, 238.0f, 0.95f, rv_rgba(160, 225, 255, 255), "%s", mode_desc);

    plat_draw_text(196.0f, 271.0f, 1.85f, (g_menu_row == 3) ? c_hi : rv_rgba(140, 255, 160, 255),
                   "START RACE [X]");

    /* Controls & status */
    plat_draw_rect(40.0f, 316.0f, 560.0f, 108.0f, rv_rgba(0, 0, 0, 160));
    plat_draw_text(56.0f, 326.0f, 1.2f, rv_rgba(255, 200, 90, 255), "DUALSHOCK 2 CONTROLS:");
    plat_draw_text(56.0f, 346.0f, 1.02f, rv_rgba(220, 225, 235, 255),
                   "X/R2:GAS  SQ/L2:BRAKE/REV  O:DRIFT  STICK/DPAD:STEER");
    plat_draw_text(56.0f, 366.0f, 1.02f, rv_rgba(220, 225, 235, 255),
                   "TRI:FLIP  R1:CAMERA  L1:REAR VIEW  SEL:DEBUG  START:MENU");
    plat_draw_text(56.0f, 392.0f, 1.12f, rv_rgba(130, 255, 170, 255),
                   "PAD:%s AUDIO:%s FPS:%.1f | %.22s",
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
        g_show_debug = !g_show_debug;
    }
    if (pad->pressed & RV_BTN_R1) {
        g_cam_mode = (g_cam_mode + 1) % 3;
        g_cam_toast_timer = 1.6f;
        ps2_audio_play_beep(700.0f, 0.04f);
    }

    bool look_back = (pad->buttons & RV_BTN_L1) != 0;
    if (g_prev_look_back && !look_back) {
        /* Snap cleanly back forward on L1 release instead of sweeping through car */
        g_cam.initialized = false;
    }
    g_prev_look_back = look_back;

    float dt = plat_get_dt();
    if (g_cam_toast_timer > 0.0f) {
        g_cam_toast_timer -= dt;
        if (g_cam_toast_timer < 0.0f) g_cam_toast_timer = 0.0f;
    }

    /* Map DualShock 2 -> RC car input */
    rv_car_input_t in;
    memset(&in, 0, sizeof(in));
    if (pad->buttons & (RV_BTN_CROSS | RV_BTN_R2))  in.throttle = 1.0f;
    if (pad->buttons & (RV_BTN_SQUARE | RV_BTN_L2)) in.brake    = 1.0f;
    if (pad->buttons & RV_BTN_CIRCLE)               in.handbrake = true;
    if (pad->pressed & RV_BTN_TRIANGLE) {
        in.flip_car = true;
        ps2_audio_play_beep(620.0f, 0.06f);
    }

    float steer = pad->lx;
    if (pad->buttons & RV_BTN_LEFT)  steer = -1.0f;
    if (pad->buttons & RV_BTN_RIGHT) steer =  1.0f;
    in.steer = RV_CLAMP(steer, -1.0f, 1.0f);

    /* Step fixed-dt 6-DOF RC physics (world + instance .ncp colliders) & chase/rear-view camera */
    rv_inst_colliders_t inst_cols = { &g_fin, g_inst_ncps, g_inst_model_count };
    rv_car_step(&g_car, &g_car_params, &g_ncp, &inst_cols, &in, dt);
    rv_chase_cam_update(&g_cam, &g_car, &g_ncp, &inst_cols, g_cam_mode, look_back, dt);

    /* Audio engine & crash trigger */
    if (g_car.collision_impulse > 160.0f) {
        ps2_audio_play_crash(RV_CLAMP(g_car.collision_impulse / 900.0f, 0.2f, 1.0f));
    }
    ps2_audio_update(g_car.engine_rpm_norm, true);

    /* Time Trial lap detection (.taz track zones if present, else start-line distance) */
    g_lap_time += dt;
    if (g_taz.count > 0 && g_taz.max_id >= 4) {
        int32_t zid = rv_taz_find_zone(&g_taz, g_car.pos);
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
        float dx = g_car.pos.x - g_inf.start_pos.x;
        float dz = g_car.pos.z - g_inf.start_pos.z;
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

    /* ---- 3D Render Pass (GS 640x448 PSMCT16S + PSMZ24) ---- */
    uint32_t sky_col = rv_rgba(g_inf.fog_color[0], g_inf.fog_color[1], g_inf.fog_color[2], 255);
    plat_begin_frame(sky_col);
    plat_set_ztest(true);

    rv_camera_t rcam;
    rcam.eye       = g_cam.eye;
    rcam.target    = g_cam.target;
    rcam.down_hint = g_cam.up_down_hint;
    rcam.fov_y_deg = 62.0f;
    rcam.z_near    = 14.0f;
    rcam.z_far     = RV_CLAMP(g_inf.far_clip, 6000.0f, 24000.0f);

    rv_render_begin(&rcam);
    if (g_has_skybox) {
        rv_render_skybox(&rcam);
    }
    rv_render_world(&g_world);

    /* Render visible .fin track instances (start arch, parked cars, trees, ramps, props) */
    for (int32_t i = 0; i < g_fin.count; ++i) {
        const rv_instance_t *it = &g_fin.items[i];
        if (it->model_idx < 0 || it->model_idx >= g_inst_model_count) continue;
        const rv_mesh_t *im = &g_inst_models[it->model_idx].mesh;
        rv_mat4_t mtx;
        rv_mat4_identity(&mtx);
        mtx.m[0][0] = it->rot[0]; mtx.m[0][1] = it->rot[3]; mtx.m[0][2] = it->rot[6]; mtx.m[0][3] = it->pos.x;
        mtx.m[1][0] = it->rot[1]; mtx.m[1][1] = it->rot[4]; mtx.m[1][2] = it->rot[7]; mtx.m[1][3] = it->pos.y;
        mtx.m[2][0] = it->rot[2]; mtx.m[2][1] = it->rot[5]; mtx.m[2][2] = it->rot[8]; mtx.m[2][3] = it->pos.z;
        /* Transform mesh bounding center to world space (trees/houses/BMWs are offset from origin!) */
        rv_vec3_t world_center = rv_mat4_mul_point(&mtx, im->bound_center);
        if (!rv_render_sphere_visible(world_center, im->bound_radius + 120.0f)) continue;
        rv_render_mesh_transformed(im, &mtx, -1);
    }

    /* Render car body & 4 animated wheels */
    if (g_cam_mode != 1) {
        rv_mat4_t body_mtx;
        rv_car_build_body_matrix(&g_car, &body_mtx);
        rv_render_mesh_transformed(&g_car_body.mesh, &body_mtx, RV_TPAGE_CAR);

        for (int w = 0; w < 4; ++w) {
            if (!g_has_wheels[w]) continue;
            rv_mat4_t wm;
            rv_car_build_wheel_matrix(&g_car, &g_car_params, w, &wm);
            rv_render_mesh_transformed(&g_car_wheels[w].mesh, &wm, RV_TPAGE_CAR);
        }
    }
    rv_render_flush();

    /* ---- 2D HUD Pass ---- */
    char cur_t[24], best_t[24];
    format_time(g_lap_time, cur_t, sizeof(cur_t));
    format_time(g_best_lap_time, best_t, sizeof(best_t));

    /* Top-left race timing (PS2 TV safe-area inset: x>=28, y>=20) */
    plat_draw_rect(28.0f, 20.0f, 274.0f, 64.0f, rv_rgba(0, 0, 0, 160));
    plat_draw_text(36.0f, 26.0f, 1.4f, rv_rgba(255, 220, 45, 255),
                   "LAP %d  TIME %s", g_lap_num, cur_t);
    plat_draw_text(36.0f, 44.0f, 1.3f, rv_rgba(140, 255, 175, 255),
                   "BEST %s ZN %02d/%02d", best_t, g_cur_zone, g_taz.max_id);
    plat_draw_text(36.0f, 62.0f, 1.1f, rv_rgba(190, 215, 255, 255),
                   "%.14s-%.10s [%s]", g_inf.name, g_car_params.name,
                   (g_handling_mode == RV_HANDLING_ARCADE) ? "ARC" : "SIM");

    /* Rear-view indicator (L1 held), camera switch toast (R1), and manual flip prompt (Triangle) */
    if (look_back) {
        plat_draw_rect(248.0f, 100.0f, 144.0f, 24.0f, rv_rgba(0, 0, 0, 185));
        plat_draw_text(262.0f, 106.0f, 1.3f, rv_rgba(255, 210, 60, 255), "REAR VIEW");
    } else if (g_cam_toast_timer > 0.0f) {
        static const char *CAM_NAMES[3] = { "CAM: CHASE", "CAM: HOOD", "CAM: HIGH" };
        plat_draw_rect(244.0f, 100.0f, 152.0f, 24.0f, rv_rgba(0, 0, 0, 185));
        plat_draw_text(258.0f, 106.0f, 1.3f, rv_rgba(140, 235, 255, 255), "%s", CAM_NAMES[g_cam_mode]);
    }
    if (g_car.down.y < -0.25f) {
        plat_draw_rect(144.0f, 178.0f, 352.0f, 36.0f, rv_rgba(120, 20, 20, 210));
        plat_draw_text(160.0f, 189.0f, 1.45f, rv_rgba(255, 240, 90, 255),
                       "FLIPPED! PRESS [TRIANGLE]");
    }

    /* Bottom-right digital speedometer & bar (PS2 TV safe-area inset) */
    plat_draw_rect(422.0f, 354.0f, 190.0f, 68.0f, rv_rgba(0, 0, 0, 170));
    plat_draw_text(434.0f, 362.0f, 2.4f, rv_rgba(255, 240, 80, 255),
                   "%02d MPH", (int)(g_car.speed_mph + 0.5f));
    plat_draw_text(434.0f, 388.0f, 1.15f, rv_rgba(170, 220, 255, 255),
                   "%s  W:%d/4", rv_material_name(g_car.surface_material), g_car.grounded_count);
    float bar_w = RV_CLAMP(g_car.engine_rpm_norm * 166.0f, 0.0f, 166.0f);
    plat_draw_rect(434.0f, 406.0f, 166.0f, 8.0f, rv_rgba(40, 40, 50, 220));
    plat_draw_rect(434.0f, 406.0f, bar_w,  8.0f, rv_rgba(50, 240, 100, 255));

    /* Top-right toggleable hardware debug overlay (L1, PS2 TV safe-area inset) */
    if (g_show_debug) {
        const rv_render_stats_t *st = rv_render_get_stats();
        plat_draw_rect(342.0f, 20.0f, 270.0f, 78.0f, rv_rgba(0, 0, 0, 165));
        plat_draw_text(350.0f, 26.0f, 1.25f, rv_rgba(120, 255, 160, 255),
                       "FPS: %.1f  TRIS: %u", plat_get_fps(), st->tris_submitted);
        plat_draw_text(350.0f, 42.0f, 1.15f, rv_rgba(210, 230, 255, 255),
                       "MESH:%u/%u I:%d", st->meshes_visible, st->meshes_tested, g_inst_model_count);
        plat_draw_text(350.0f, 58.0f, 1.15f, rv_rgba(255, 210, 120, 255),
                       "EE:%.1fM  GS:%u/4096K",
                       (float)g_level_arena.used / (1024.0f * 1024.0f),
                       rv_vram_used_bytes() / 1024u);
        plat_draw_text(350.0f, 74.0f, 1.15f, rv_rgba(190, 200, 215, 255),
                       "POS:%.0f,%.0f,%.0f", g_car.pos.x, g_car.pos.y, g_car.pos.z);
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
