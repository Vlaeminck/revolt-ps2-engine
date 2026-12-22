#include "common/rv_types.h"
#include "common/rv_math.h"
#include "common/rv_arena.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

/* Phase 2: Bootable PS2 ISO verification ("Hello PS2 ISO")
 * - 640x448 gsKit + 24-bit Z-buffer at 60 FPS
 * - Rotating 3D colored cube controlled by DualShock 2
 * - Real file read from cdrom0:\TEST.TXT;1
 */

static uint8_t g_boot_mem[256 * 1024] RV_ALIGN(64);

typedef struct {
    rv_vec3_t pos;
    uint32_t  col;
} cube_vtx_t;

static const cube_vtx_t CUBE_VERTS[8] = {
    { {-1.0f, -1.0f, -1.0f}, 0xFF3333FFu }, /* red    */
    { { 1.0f, -1.0f, -1.0f}, 0xFF33FF33u }, /* green  */
    { { 1.0f,  1.0f, -1.0f}, 0xFFFF6633u }, /* blue   */
    { {-1.0f,  1.0f, -1.0f}, 0xFF33FFFFu }, /* yellow */
    { {-1.0f, -1.0f,  1.0f}, 0xFFFF33FFu }, /* mag    */
    { { 1.0f, -1.0f,  1.0f}, 0xFFFFFF33u }, /* cyan   */
    { { 1.0f,  1.0f,  1.0f}, 0xFFFFFFFFu }, /* white  */
    { {-1.0f,  1.0f,  1.0f}, 0xFF44AAFFu }  /* orange */
};

static const uint8_t CUBE_TRIS[12][3] = {
    /* Front (-Z) */ {0, 1, 2}, {0, 2, 3},
    /* Back  (+Z) */ {5, 4, 7}, {5, 7, 6},
    /* Left  (-X) */ {4, 0, 3}, {4, 3, 7},
    /* Right (+X) */ {1, 5, 6}, {1, 6, 2},
    /* Top   (-Y) */ {4, 5, 1}, {4, 1, 0},
    /* Bot   (+Y) */ {3, 2, 6}, {3, 6, 7}
};

int main(void) {
    if (!plat_init()) {
        return 1;
    }

    rv_arena_t arena;
    rv_arena_init(&arena, g_boot_mem, sizeof(g_boot_mem));

    /* Read verification file from cdrom0:\TEST.TXT;1 */
    size_t txt_len = 0;
    uint8_t *txt = plat_vfs_read_file("TEST.TXT", &arena, &txt_len);
    char cd_msg[96];
    if (txt && txt_len > 0) {
        size_t copy_n = RV_MIN(txt_len, sizeof(cd_msg) - 1u);
        memcpy(cd_msg, txt, copy_n);
        cd_msg[copy_n] = '\0';
        for (size_t i = 0; i < copy_n; ++i) {
            if (cd_msg[i] == '\r' || cd_msg[i] == '\n') cd_msg[i] = ' ';
        }
    } else {
        snprintf(cd_msg, sizeof(cd_msg), "FAILED TO READ CDROM0:\\TEST.TXT");
    }

    float rot_x = 0.4f;
    float rot_y = 0.6f;
    float cam_z = 4.2f;
    bool  auto_spin = true;

    const float cx = (float)plat_screen_width() * 0.5f;
    const float cy = (float)plat_screen_height() * 0.5f;
    const float fov_scale = 360.0f;

    while (1) {
        rv_pad_state_t pad;
        plat_pad_poll(&pad);
        float dt = plat_get_dt();

        if (pad.pressed & RV_BTN_CROSS)  auto_spin = !auto_spin;
        if (pad.pressed & RV_BTN_CIRCLE) { rot_x = 0.4f; rot_y = 0.6f; cam_z = 4.2f; }

        if (auto_spin) {
            rot_y += 1.1f * dt;
            rot_x += 0.65f * dt;
        }

        /* Analog & D-Pad cube rotation */
        float ix = pad.lx;
        float iy = pad.ly;
        if (pad.buttons & RV_BTN_LEFT)  ix = -1.0f;
        if (pad.buttons & RV_BTN_RIGHT) ix =  1.0f;
        if (pad.buttons & RV_BTN_UP)    iy = -1.0f;
        if (pad.buttons & RV_BTN_DOWN)  iy =  1.0f;
        rot_y += ix * 2.4f * dt;
        rot_x += iy * 2.4f * dt;

        if (pad.buttons & RV_BTN_L1) cam_z += 2.5f * dt;
        if (pad.buttons & RV_BTN_R1) cam_z -= 2.5f * dt;
        cam_z = RV_CLAMP(cam_z, 2.2f, 10.0f);

        rv_mat4_t rx, ry, rot;
        rv_mat4_rot_x(&rx, rot_x);
        rv_mat4_rot_y(&ry, rot_y);
        rv_mat4_mul(&rot, &ry, &rx);

        plat_begin_frame(rv_rgba(16, 24, 44, 255));
        plat_set_ztest(true);

        /* Transform & project cube vertices */
        float sx[8], sy[8];
        int   sz[8];
        for (int i = 0; i < 8; ++i) {
            rv_vec3_t p = rv_mat4_mul_point(&rot, CUBE_VERTS[i].pos);
            p.z += cam_z;
            float inv_z = 1.0f / RV_MAX(p.z, 0.25f);
            sx[i] = cx + p.x * fov_scale * inv_z;
            sy[i] = cy + p.y * fov_scale * inv_z;
            /* 24-bit GS Z: larger = closer to camera */
            float znorm = RV_CLAMP(inv_z * 1.2f, 0.001f, 0.999f);
            sz[i] = (int)(znorm * 16777215.0f);
        }

        for (int t = 0; t < 12; ++t) {
            int i0 = CUBE_TRIS[t][0];
            int i1 = CUBE_TRIS[t][1];
            int i2 = CUBE_TRIS[t][2];
            /* Backface cull in screen space */
            float cross = (sx[i1] - sx[i0]) * (sy[i2] - sy[i0]) -
                          (sy[i1] - sy[i0]) * (sx[i2] - sx[i0]);
            if (cross <= 0.0f) continue;

            plat_draw_tri_gouraud_3d(
                sx[i0], sy[i0], sz[i0], CUBE_VERTS[i0].col,
                sx[i1], sy[i1], sz[i1], CUBE_VERTS[i1].col,
                sx[i2], sy[i2], sz[i2], CUBE_VERTS[i2].col
            );
        }

        /* HUD overlay */
        plat_draw_rect(16.0f, 14.0f, 608.0f, 76.0f, rv_rgba(0, 0, 0, 160));
        plat_draw_text(26.0f, 22.0f, 2.0f, rv_rgba(255, 220, 40, 255),
                       "RE-VOLT PS2 ENGINE - PHASE 2");
        plat_draw_text(26.0f, 44.0f, 1.5f, rv_rgba(120, 255, 160, 255),
                       "FPS: %.1f   PAD: %s %s   ZOOM: %.1f",
                       plat_get_fps(),
                       pad.connected ? "OK" : "NONE",
                       pad.analog ? "DS2" : "DIG",
                       cam_z);
        plat_draw_text(26.0f, 64.0f, 1.5f, rv_rgba(180, 225, 255, 255),
                       "CDROM0: %s", cd_msg);

        plat_draw_rect(16.0f, 396.0f, 608.0f, 34.0f, rv_rgba(0, 0, 0, 150));
        plat_draw_text(26.0f, 406.0f, 1.5f, rv_rgba(230, 230, 230, 255),
                       "STICK/DPAD: ROTATE  L1/R1: ZOOM  X: SPIN  O: RESET");

        plat_end_frame();
    }

    plat_shutdown();
    return 0;
}
