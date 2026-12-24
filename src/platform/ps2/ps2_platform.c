#include "platform/platform.h"
#include "platform/font8x8.h"
#include "platform/ps2/ps2_platform.h"

#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <libpad.h>
#include <libcdvd.h>
#include <timer.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

static GSGLOBAL *g_gs = NULL;
static char g_pad_buf[256] RV_ALIGN(64);
static bool g_pad_opened = false;
static bool g_pad_analog_req = false;
static uint32_t g_prev_buttons = 0;

static uint64_t g_last_frame_us  = 0;
static float    g_dt_sec         = 1.0f / 60.0f;
static float    g_fps_smooth     = 60.0f;
static uint64_t g_fps_window_us  = 0;
static int      g_fps_frames     = 0;
static uint32_t g_last_gif_used  = 0;
static uint32_t g_last_gif_total = 2u * 1024u * 1024u;
static float    g_last_exec_ms   = 0.0f;
static float    g_last_vsync_ms  = 0.0f;

GSGLOBAL *ps2_get_gs_global(void) {
    return g_gs;
}

uint64_t plat_get_time_us(void) {
    /* GetTimerSystemTime() returns ticks at kBUSCLK (147,456,000 Hz) */
    uint64_t ticks = GetTimerSystemTime();
    return (ticks * 1000000ULL) / (uint64_t)kBUSCLK;
}

float plat_get_fps(void) {
    return g_fps_smooth;
}

float plat_get_dt(void) {
    return g_dt_sec;
}

void plat_get_gif_queue_usage(uint32_t *out_used, uint32_t *out_total) {
    if (out_used)  *out_used  = g_last_gif_used;
    if (out_total) *out_total = g_last_gif_total;
}

void plat_get_gs_timings_ms(float *out_exec_ms, float *out_vsync_ms) {
    if (out_exec_ms)  *out_exec_ms  = g_last_exec_ms;
    if (out_vsync_ms) *out_vsync_ms = g_last_vsync_ms;
}

int plat_screen_width(void) {
    return g_gs ? g_gs->Width : 640;
}

int plat_screen_height(void) {
    return g_gs ? g_gs->Height : 448;
}

bool plat_init(void) {
    /* Preserve IOP state (critical for OPL SMB/USB/HDD CDVD hooks) */
    SifInitRpc(0);
    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();

    /* Initialize CD/DVD subsystem (compatible with OPL SMB, PCSX2 & Play!) */
    sceCdInit(SCECdINIT);

    /* Load ROM pad modules (present on all retail PS2 models & PCSX2) */
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);

    padInit(0);
    memset(g_pad_buf, 0, sizeof(g_pad_buf));
    if (padPortOpen(0, 0, g_pad_buf) != 0) {
        g_pad_opened = true;
    }

    /* Initialize DMA & Graphics Synthesizer (640x448, PSMCT16S + PSMZ24) */
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    /* 2 MB oneshot queue handles dense 3D track frames cleanly */
    g_gs = gsKit_init_global_custom(2 * 1024 * 1024, 64 * 1024);
    if (!g_gs) {
        return false;
    }

    g_gs->Mode            = GS_MODE_NTSC;
    g_gs->Interlace       = GS_INTERLACED;
    g_gs->Field           = GS_FIELD;
    g_gs->Width           = 640;
    g_gs->Height          = 448;
    g_gs->PSM             = GS_PSM_CT16S;
    g_gs->PSMZ            = GS_PSMZ_24;
    g_gs->Dithering       = GS_SETTING_ON;
    g_gs->DoubleBuffering = GS_SETTING_ON;
    g_gs->ZBuffering      = GS_SETTING_ON;
    g_gs->PrimAlphaEnable = GS_SETTING_ON;

    gsKit_init_screen(g_gs);
    gsKit_mode_switch(g_gs, GS_ONESHOT);
    gsKit_set_clamp(g_gs, GS_CMODE_REPEAT);
    /* Enable GS Alpha Test (GREATER than 8/128, AFAIL=KEEP) so Re-Volt #000000
     * color-key transparent pixels do NOT punch holes in the 24-bit Z-buffer! */
    g_gs->Test->ATE   = 1;
    g_gs->Test->ATST  = 6; /* GS_ATEST GREATER */
    g_gs->Test->AREF  = 0x08;
    g_gs->Test->AFAIL = 0; /* KEEP (discard both FB & Z write) */
    gsKit_set_test(g_gs, GS_ZTEST_ON);
    gsKit_set_primalpha(g_gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);

    g_last_frame_us = plat_get_time_us();
    g_fps_window_us = g_last_frame_us;
    g_fps_frames    = 0;
    return true;
}

void plat_shutdown(void) {
    if (g_pad_opened) {
        padPortClose(0, 0);
        g_pad_opened = false;
    }
    if (g_gs) {
        gsKit_deinit_global(g_gs);
        g_gs = NULL;
    }
}

static bool g_ztest_state = true;

void plat_begin_frame(uint32_t clear_rgba) {
    if (!g_gs) return;
    gsKit_clear(g_gs, ps2_rgba_to_gs(clear_rgba));
    gsKit_set_test(g_gs, GS_ZTEST_ON);
    g_ztest_state = true;
}

void plat_end_frame(void) {
    if (!g_gs) return;

    /* Snapshot exact GIF DMA Os_Queue usage right before gsKit_queue_exec resets it! */
    if (g_gs->Os_Queue) {
        int db = g_gs->Os_Queue->dbuf & 1;
        uintptr_t base = (uintptr_t)g_gs->Os_Queue->pool[db];
        uintptr_t cur  = (uintptr_t)g_gs->Os_Queue->pool_cur;
        uintptr_t maxp = (uintptr_t)g_gs->Os_Queue->pool_max[db];
        g_last_gif_used  = (cur >= base)  ? (uint32_t)(cur - base)  : 0u;
        g_last_gif_total = (maxp >= base) ? (uint32_t)(maxp - base) : (2u * 1024u * 1024u);
    }

    uint64_t t0 = plat_get_time_us();
    gsKit_queue_exec(g_gs);
    uint64_t t1 = plat_get_time_us();
    gsKit_sync_flip(g_gs);
    uint64_t t2 = plat_get_time_us();

    g_last_exec_ms  = (t1 >= t0) ? ((float)(t1 - t0) * 0.001f) : 0.0f;
    g_last_vsync_ms = (t2 >= t1) ? ((float)(t2 - t1) * 0.001f) : 0.0f;

    uint64_t now = t2;
    uint64_t diff = (now >= g_last_frame_us) ? (now - g_last_frame_us) : 16667ULL;
    g_last_frame_us = now;

    float dt = (float)diff * 1e-6f;
    g_dt_sec = RV_CLAMP(dt, 0.001f, 0.1f);

    g_fps_frames++;
    uint64_t win = now - g_fps_window_us;
    if (win >= 250000ULL) {
        g_fps_smooth    = ((float)g_fps_frames * 1000000.0f) / (float)win;
        g_fps_window_us = now;
        g_fps_frames    = 0;
    }
}

static float normalize_stick(unsigned char raw) {
    float v = ((float)raw - 127.5f) / 127.5f;
    if (fabsf(v) < 0.12f) {
        return 0.0f;
    }
    return RV_CLAMP(v, -1.0f, 1.0f);
}

void plat_pad_poll(rv_pad_state_t *out) {
    memset(out, 0, sizeof(*out));
    if (!g_pad_opened) {
        return;
    }

    int state = padGetState(0, 0);
    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
        return;
    }

    out->connected = true;
    if (!g_pad_analog_req) {
        int modes = padInfoMode(0, 0, PAD_MODETABLE, -1);
        for (int i = 0; i < modes; ++i) {
            if (padInfoMode(0, 0, PAD_MODETABLE, i) == PAD_TYPE_DUALSHOCK) {
                padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_UNLOCK);
                break;
            }
        }
        g_pad_analog_req = true;
    }

    struct padButtonStatus btn;
    if (padRead(0, 0, &btn) == 0) {
        return;
    }

    u32 raw = 0xFFFFu ^ (u32)btn.btns;
    uint32_t mask = 0;
    if (raw & PAD_UP)       mask |= RV_BTN_UP;
    if (raw & PAD_DOWN)     mask |= RV_BTN_DOWN;
    if (raw & PAD_LEFT)     mask |= RV_BTN_LEFT;
    if (raw & PAD_RIGHT)    mask |= RV_BTN_RIGHT;
    if (raw & PAD_CROSS)    mask |= RV_BTN_CROSS;
    if (raw & PAD_CIRCLE)   mask |= RV_BTN_CIRCLE;
    if (raw & PAD_SQUARE)   mask |= RV_BTN_SQUARE;
    if (raw & PAD_TRIANGLE) mask |= RV_BTN_TRIANGLE;
    if (raw & PAD_L1)       mask |= RV_BTN_L1;
    if (raw & PAD_R1)       mask |= RV_BTN_R1;
    if (raw & PAD_L2)       mask |= RV_BTN_L2;
    if (raw & PAD_R2)       mask |= RV_BTN_R2;
    if (raw & PAD_START)    mask |= RV_BTN_START;
    if (raw & PAD_SELECT)   mask |= RV_BTN_SELECT;

    out->buttons = mask;
    out->pressed = mask & ~g_prev_buttons;
    g_prev_buttons = mask;

    /* DualShock mode 0x7x has valid analog stick bytes */
    if ((btn.mode >> 4) == 0x07) {
        out->analog = true;
        out->lx = normalize_stick(btn.ljoy_h);
        out->ly = normalize_stick(btn.ljoy_v);
        out->rx = normalize_stick(btn.rjoy_h);
        out->ry = normalize_stick(btn.rjoy_v);
    }
}

static void format_iso_relpath(char *dst, size_t dst_sz, const char *prefix, const char *rel_path, bool upper, bool add_ver) {
    const char *p = rel_path;
    while (*p == '/' || *p == '\\') ++p;

    size_t n = (size_t)snprintf(dst, dst_sz, "%s", prefix);
    while (*p && n + 4 < dst_sz) {
        char c = *p++;
        if (c == '/') c = '\\';
        if (upper) c = (char)toupper((unsigned char)c);
        dst[n++] = c;
    }
    if (add_ver && n + 2 < dst_sz) {
        dst[n++] = ';';
        dst[n++] = '1';
    }
    dst[n] = '\0';
}

/*
 * Tier 1: Direct ISO-9660 directory walker over raw sceCdRead(lba, sectors).
 * Immune to cdvdfsv SearchFile RPC struct-size quirks across retail PS2, OPL SMB,
 * PCSX2, and Play! HLE BIOS!
 */
static uint8_t g_iso_sec[2048 * 4] RV_ALIGN(64);
static bool    g_iso_pvd_ok  = false;
static u32     g_iso_root_lba = 0;
static u32     g_iso_root_len = 0;

static u32 iso_rd_u32(const uint8_t *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static SifRpcClientData_t g_raw_ncmd RV_ALIGN(64);
static u32 g_raw_args[6] RV_ALIGN(64);
static u32 g_raw_intr[64] RV_ALIGN(64);
static u32 g_raw_pos RV_ALIGN(64);

static bool cdvd_read_sectors_raw_rpc(u32 lba, u32 count, void *dst) {
    if (!g_raw_ncmd.server) {
        for (int tries = 0; tries < 200; ++tries) {
            if (SifBindRpc(&g_raw_ncmd, 0x80000595, 0) >= 0 && g_raw_ncmd.server) {
                break;
            }
            nopdelay();
        }
        if (!g_raw_ncmd.server) return false;
    }

    g_raw_args[0] = lba;
    g_raw_args[1] = count;
    g_raw_args[2] = (u32)dst;
    g_raw_args[3] = (u32)(0u | ((u32)SCECdSpinNom << 8) | ((u32)SCECdSecS2048 << 16));
    g_raw_args[4] = (u32)g_raw_intr;
    g_raw_args[5] = (u32)&g_raw_pos;

    FlushCache(0);
    if (SifCallRpc(&g_raw_ncmd, 0x01, 0, g_raw_args, 24, NULL, 0, NULL, NULL) < 0) {
        return false;
    }
    FlushCache(0);
    return true;
}

static bool cdvd_read_sectors(u32 lba, u32 count, void *dst) {
    sceCdRMode mode;
    mode.trycount    = 0;
    mode.spindlctrl  = SCECdSpinNom;
    mode.datapattern = SCECdSecS2048;
    mode.pad         = 0;

    FlushCache(0);
    if (sceCdRead(lba, count, dst, &mode) != 0) {
        sceCdSync(0);
        FlushCache(0);
        return true;
    }
    /* Fallback for HLE BIOS (Play!) where ps2sdk v2.0.0 CDDAREAD probe fails */
    return cdvd_read_sectors_raw_rpc(lba, count, dst);
}

static char g_vfs_diag[64] = "";

const char *plat_vfs_diag(void) {
    return g_vfs_diag;
}

static bool iso_init_pvd(void) {
    if (g_iso_pvd_ok) return true;
    if (!cdvd_read_sectors(16u, 1u, g_iso_sec)) {
        snprintf(g_vfs_diag, sizeof(g_vfs_diag), "CDVD READ FAIL");
        return false;
    }
    if (g_iso_sec[0] != 1u || memcmp(g_iso_sec + 1, "CD001", 5) != 0) {
        snprintf(g_vfs_diag, sizeof(g_vfs_diag), "BAD PVD %02X%02X", g_iso_sec[0], g_iso_sec[1]);
        return false;
    }
    g_iso_root_lba = iso_rd_u32(g_iso_sec + 156u + 2u);
    g_iso_root_len = iso_rd_u32(g_iso_sec + 156u + 10u);
    g_iso_pvd_ok   = (g_iso_root_lba > 0 && g_iso_root_len > 0);
    return g_iso_pvd_ok;
}

static bool iso_name_match(const uint8_t *rec_name, uint8_t rec_len, const char *seg, size_t seg_len) {
    /* Strip trailing ";1" from ISO-9660 record name for comparison */
    size_t clean_len = rec_len;
    for (size_t i = 0; i < rec_len; ++i) {
        if (rec_name[i] == ';') { clean_len = i; break; }
    }
    if (clean_len != seg_len) return false;
    for (size_t i = 0; i < seg_len; ++i) {
        if (toupper((unsigned char)rec_name[i]) != toupper((unsigned char)seg[i])) {
            return false;
        }
    }
    return true;
}

static bool iso_find_in_dir(u32 dir_lba, u32 dir_len, const char *seg, size_t seg_len,
                            u32 *out_lba, u32 *out_size, bool *out_is_dir) {
    u32 total_secs = (dir_len + 2047u) / 2048u;
    for (u32 s = 0; s < total_secs; ++s) {
        if (!cdvd_read_sectors(dir_lba + s, 1u, g_iso_sec)) return false;
        u32 off = 0;
        while (off < 2048u) {
            uint8_t rlen = g_iso_sec[off];
            if (rlen == 0) break;
            if (off + rlen > 2048u) break;
            uint8_t nlen = g_iso_sec[off + 32u];
            if (nlen > 0 && !(nlen == 1 && (g_iso_sec[off + 33u] == 0 || g_iso_sec[off + 33u] == 1))) {
                if (iso_name_match(g_iso_sec + off + 33u, nlen, seg, seg_len)) {
                    *out_lba    = iso_rd_u32(g_iso_sec + off + 2u);
                    *out_size   = iso_rd_u32(g_iso_sec + off + 10u);
                    *out_is_dir = (g_iso_sec[off + 25u] & 2u) != 0;
                    return true;
                }
            }
            off += rlen;
        }
    }
    return false;
}

static bool iso_locate_file(const char *rel_path, u32 *out_lba, u32 *out_size) {
    if (!iso_init_pvd()) return false;

    u32 cur_lba = g_iso_root_lba;
    u32 cur_len = g_iso_root_len;
    const char *p = rel_path;
    while (*p == '/' || *p == '\\') ++p;

    while (*p) {
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t seg_len = (size_t)(p - start);
        while (*p == '/' || *p == '\\') ++p;
        bool is_last = (*p == '\0');

        u32 next_lba = 0, next_len = 0;
        bool is_dir = false;
        if (!iso_find_in_dir(cur_lba, cur_len, start, seg_len, &next_lba, &next_len, &is_dir)) {
            return false;
        }
        if (is_last) {
            if (is_dir) return false;
            *out_lba  = next_lba;
            *out_size = next_len;
            return true;
        }
        if (!is_dir) return false;
        cur_lba = next_lba;
        cur_len = next_len;
    }
    return false;
}

static uint8_t *vfs_read_cdvd(const char *rel_path, rv_arena_t *arena, size_t *out_size) {
    u32 lba = 0, fsize = 0;
    if (!iso_locate_file(rel_path, &lba, &fsize)) {
        /* If our raw ISO-9660 walker already parsed the PVD, a miss means the file truly
         * doesn't exist — avoid calling sceCdSearchFile on missing optional .ncp/.r2t files! */
        if (g_iso_pvd_ok) {
            return NULL;
        }
        /* Fallback to BIOS sceCdSearchFile only if PVD init itself failed */
        char iso_path[256];
        sceCdlFILE fp RV_ALIGN(64);
        memset(&fp, 0, sizeof(fp));
        format_iso_relpath(iso_path, sizeof(iso_path), "\\", rel_path, true, true);
        if (sceCdSearchFile(&fp, iso_path) == 0 || fp.size == 0) {
            return NULL;
        }
        lba   = fp.lsn;
        fsize = fp.size;
    }

    if (fsize == 0) return NULL;
    u32 sectors = (fsize + 2047u) / 2048u;
    size_t alloc_sz = (size_t)sectors * 2048u + 16u;
    uint8_t *buf = (uint8_t *)rv_arena_alloc_aligned(arena, alloc_sz, 64);
    if (!buf) return NULL;

    if (!cdvd_read_sectors(lba, sectors, buf)) {
        return NULL;
    }

    buf[fsize] = '\0';
    if (out_size) *out_size = (size_t)fsize;
    return buf;
}

/* Tier 2: POSIX fopen("cdrom0:/...") + host: fallback */
static uint8_t *vfs_read_posix(const char *rel_path, rv_arena_t *arena, size_t *out_size) {
    char path[256];
    FILE *f = NULL;

    format_iso_relpath(path, sizeof(path), "cdrom0:\\", rel_path, true, true);
    f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof(path), "cdrom0:/%s;1", rel_path);
        f = fopen(path, "rb");
    }
    if (!f) {
        snprintf(path, sizeof(path), "host:%s", rel_path);
        f = fopen(path, "rb");
    }
    if (!f) return NULL;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return NULL;
    }

    uint8_t *buf = (uint8_t *)rv_arena_alloc_aligned(arena, (size_t)sz + 1u, 64);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (rd == 0) return NULL;

    buf[rd] = '\0';
    if (out_size) *out_size = rd;
    return buf;
}

bool plat_vfs_exists(const char *rel_path) {
    char iso_path[256];
    sceCdlFILE fp;
    format_iso_relpath(iso_path, sizeof(iso_path), "\\", rel_path, true, true);
    if (sceCdSearchFile(&fp, iso_path) != 0) return true;
    format_iso_relpath(iso_path, sizeof(iso_path), "cdrom0:\\", rel_path, true, true);
    FILE *f = fopen(iso_path, "rb");
    if (f) { fclose(f); return true; }
    return false;
}

uint8_t *plat_vfs_read_file(const char *rel_path, rv_arena_t *arena, size_t *out_size) {
    if (out_size) *out_size = 0;

    uint8_t *buf = vfs_read_cdvd(rel_path, arena, out_size);
    if (buf) return buf;

    return vfs_read_posix(rel_path, arena, out_size);
}

void plat_set_ztest(bool enable) {
    if (!g_gs || g_ztest_state == enable) return;
    g_ztest_state = enable;
    gsKit_set_test(g_gs, enable ? GS_ZTEST_ON : GS_ZTEST_OFF);
}

void plat_draw_rect(float x, float y, float w, float h, uint32_t rgba) {
    if (!g_gs) return;
    plat_set_ztest(false);
    gsKit_prim_sprite(g_gs, x, y, x + w, y + h, 0, ps2_rgba_to_gs(rgba));
}

void plat_draw_text(float x, float y, float scale, uint32_t rgba, const char *fmt, ...) {
    if (!g_gs) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    plat_set_ztest(false);
    u64 col = ps2_rgba_to_gs(rgba);
    float cx = x;
    float cy = y;
    float px = scale;

    for (const char *p = buf; *p; ++p) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '\n') {
            cx = x;
            cy += 9.0f * px;
            continue;
        }
        if (ch >= 'a' && ch <= 'z') {
            ch = (unsigned char)(ch - 'a' + 'A');
        }
        if (ch >= 32 && ch <= 95) {
            const uint8_t *glyph = RV_FONT8X8[ch - 32];
            for (int row = 0; row < 8; ++row) {
                uint8_t bits = glyph[row];
                if (!bits) continue;
                int col_i = 0;
                while (col_i < 8) {
                    if (bits & (0x80u >> col_i)) {
                        int run = 1;
                        while (col_i + run < 8 && (bits & (0x80u >> (col_i + run)))) {
                            run++;
                        }
                        float rx = cx + (float)col_i * px;
                        float ry = cy + (float)row * px;
                        gsKit_prim_sprite(g_gs, rx, ry, rx + (float)run * px, ry + px, 0, col);
                        col_i += run;
                    } else {
                        col_i++;
                    }
                }
            }
        }
        cx += 8.0f * px;
    }
}

void plat_draw_tri_gouraud_3d(float x1, float y1, int iz1, uint32_t c1,
                              float x2, float y2, int iz2, uint32_t c2,
                              float x3, float y3, int iz3, uint32_t c3) {
    if (!g_gs) return;
    gsKit_prim_triangle_gouraud_3d(
        g_gs,
        x1, y1, iz1,
        x2, y2, iz2,
        x3, y3, iz3,
        ps2_rgba_to_gs(c1),
        ps2_rgba_to_gs(c2),
        ps2_rgba_to_gs(c3)
    );
}
