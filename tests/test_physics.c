#include "common/rv_types.h"
#include "common/rv_math.h"
#include "common/rv_arena.h"
#include "formats/rv_formats.h"
#include "physics/rv_physics.h"
#include "game/rv_ai.h"
#include "game/rv_weapons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int g_run = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    g_run++; \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_fail++; \
    } \
} while (0)

static uint8_t *load_file(const char *path, size_t *out_sz) {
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

int main(int argc, char **argv) {
    const char *assets = (argc >= 3 && strcmp(argv[1], "--assets") == 0) ? argv[2] : "..";
    static uint8_t mem[8 * 1024 * 1024];
    rv_arena_t arena;
    rv_arena_init(&arena, mem, sizeof(mem));

    char path[512];
    size_t sz = 0;

    snprintf(path, sizeof(path), "%s/levels/nhood1/Nhood1.inf", assets);
    uint8_t *inf_raw = load_file(path, &sz);
    CHECK(inf_raw != NULL, "load Nhood1.inf");
    rv_track_inf_t inf;
    CHECK(inf_raw && rv_parse_track_inf((const char *)inf_raw, sz, &inf), "parse Nhood1.inf");
    free(inf_raw);

    snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.ncp", assets);
    uint8_t *ncp_raw = load_file(path, &sz);
    CHECK(ncp_raw != NULL, "load nhood1.ncp");
    rv_ncp_t ncp;
    CHECK(ncp_raw && rv_parse_ncp(ncp_raw, sz, &arena, &ncp), "parse nhood1.ncp");
    free(ncp_raw);

    /* Load nhood1.fin + companion prop .ncp colliders (ramp1, bmw, etc.) */
    rv_fin_t fin;
    memset(&fin, 0, sizeof(fin));
    static rv_ncp_t inst_ncps[64];
    static char inst_names[64][12];
    int inst_ncp_count = 0;
    snprintf(path, sizeof(path), "%s/levels/nhood1/Nhood1.fin", assets);
    uint8_t *fin_raw = load_file(path, &sz);
    if (!fin_raw) {
        snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.fin", assets);
        fin_raw = load_file(path, &sz);
    }
    CHECK(fin_raw != NULL, "load Nhood1.fin");
    CHECK(fin_raw && rv_parse_fin(fin_raw, sz, &arena, &fin), "parse Nhood1.fin");
    free(fin_raw);

    int ramp1_inst_idx = -1;
    int ramp3_inst_idx = -1;
    int bmw_inst_idx   = -1;
    for (int32_t i = 0; i < fin.count; ++i) {
        rv_instance_t *it = &fin.items[i];
        int found = -1;
        for (int m = 0; m < inst_ncp_count; ++m) {
            if (strcmp(inst_names[m], it->name) == 0) { found = m; break; }
        }
        if (found < 0 && inst_ncp_count < 64) {
            char lower[16];
            size_t k = 0;
            for (; it->name[k] && k + 1 < sizeof(lower); ++k) {
                char c = it->name[k];
                lower[k] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            lower[k] = '\0';
            snprintf(path, sizeof(path), "%s/levels/nhood1/%s.ncp", assets, lower);
            uint8_t *in_raw = load_file(path, &sz);
            if (in_raw && rv_parse_ncp(in_raw, sz, &arena, &inst_ncps[inst_ncp_count])) {
                snprintf(inst_names[inst_ncp_count], sizeof(inst_names[0]), "%s", it->name);
                found = inst_ncp_count++;
            }
            free(in_raw);
        }
        it->ncp_idx = found;
        if (strcmp(it->name, "RAMP1") == 0 && ramp1_inst_idx < 0) ramp1_inst_idx = (int)i;
        if (strcmp(it->name, "RAMP3") == 0 && ramp3_inst_idx < 0) ramp3_inst_idx = (int)i;
        if (strcmp(it->name, "BMW") == 0 && bmw_inst_idx < 0) bmw_inst_idx = (int)i;
    }
    rv_inst_colliders_t inst_cols = { &fin, inst_ncps, inst_ncp_count, NULL, 0 };
    CHECK(inst_ncp_count >= 5, "loaded nhood1 prop .ncp colliders");
    CHECK(ramp1_inst_idx >= 0 && fin.items[ramp1_inst_idx].ncp_idx >= 0, "RAMP1 has solid .ncp");
    CHECK(ramp3_inst_idx >= 0 && fin.items[ramp3_inst_idx].ncp_idx >= 0, "RAMP3 has solid .ncp");
    CHECK(bmw_inst_idx >= 0 && fin.items[bmw_inst_idx].ncp_idx >= 0, "BMW has solid .ncp");

    snprintf(path, sizeof(path), "%s/cars/rc/Parameters.txt", assets);
    uint8_t *car_raw = load_file(path, &sz);
    CHECK(car_raw != NULL, "load RC Parameters.txt");
    rv_car_params_t params;
    CHECK(car_raw && rv_parse_car_params((const char *)car_raw, sz, &params), "parse RC Parameters.txt");
    free(car_raw);

    snprintf(path, sizeof(path), "%s/cars/cougar/parameters.txt", assets);
    uint8_t *cougar_raw = load_file(path, &sz);
    if (!cougar_raw) { snprintf(path, sizeof(path), "%s/cars/cougar/Parameters.txt", assets); cougar_raw = load_file(path, &sz); }
    rv_car_params_t cougar_params;
    CHECK(cougar_raw && rv_parse_car_params((const char *)cougar_raw, sz, &cougar_params), "parse Cougar parameters.txt");
    free(cougar_raw);

    snprintf(path, sizeof(path), "%s/cars/mouse/parameters.txt", assets);
    uint8_t *mouse_raw = load_file(path, &sz);
    if (!mouse_raw) { snprintf(path, sizeof(path), "%s/cars/mouse/Parameters.txt", assets); mouse_raw = load_file(path, &sz); }
    rv_car_params_t mouse_params;
    CHECK(mouse_raw && rv_parse_car_params((const char *)mouse_raw, sz, &mouse_params), "parse Mouse parameters.txt");
    free(mouse_raw);

    /* 1. Soak test: 600 frames (10 seconds at 60 Hz) driving RC Bandit on Toys in the Hood! */
    rv_car_state_t car;
    rv_car_reset(&car, inf.start_pos, inf.start_rot);
    rv_chase_cam_t cam;
    memset(&cam, 0, sizeof(cam));

    const float dt = 1.0f / 60.0f;
    float max_speed_mph = 0.0f;
    int grounded_frames = 0;
    bool all_finite = true;

    for (int frame = 0; frame < 600; ++frame) {
        rv_car_input_t in;
        memset(&in, 0, sizeof(in));
        if (frame < 30) {
            /* Settle on start line */
        } else if (frame < 240) {
            in.throttle = 1.0f;
        } else if (frame < 360) {
            in.throttle = 0.85f;
            in.steer    = 0.55f;
        } else if (frame < 480) {
            in.throttle = 0.85f;
            in.steer    = -0.55f;
        } else {
            in.brake = 1.0f;
        }

        rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
        rv_chase_cam_update(&cam, &car, &ncp, &inst_cols, 0, false, dt);

        if (car.grounded_count >= 2) grounded_frames++;
        if (car.speed_mph > max_speed_mph) max_speed_mph = car.speed_mph;
        if (!isfinite(car.pos.x) || !isfinite(car.pos.y) || !isfinite(car.pos.z) ||
            !isfinite(car.vel.x) || !isfinite(car.vel.y) || !isfinite(car.vel.z)) {
            all_finite = false;
        }
    }

    float dist_moved = rv_v3_len(rv_v3_sub(car.pos, inf.start_pos));
    printf("[PHYSICS SOAK] grounded=%d/600, max_mph=%.1f, dist=%.1f, final_pos=(%.1f, %.1f, %.1f), mat=%s\n",
           grounded_frames, (double)max_speed_mph, (double)dist_moved,
           (double)car.pos.x, (double)car.pos.y, (double)car.pos.z,
           rv_material_name(car.surface_material));

    CHECK(all_finite, "all physics positions/velocities finite");
    CHECK(grounded_frames > 500, "car stayed grounded on nhood1.ncp floor");
    CHECK(max_speed_mph > 20.0f && max_speed_mph < 60.0f, "car accelerated to realistic RC speed");
    CHECK(dist_moved > 500.0f, "car actually drove across Toys in the Hood");
    CHECK(fabsf(car.pos.y - inf.start_pos.y) < 400.0f, "car did not fall through floor");

    /* 2. Sprint 1 Regression Test (Screenshot 1): Drive straight up RAMP1 at (1604, 109, 4284) */
    if (ramp1_inst_idx >= 0) {
        const rv_instance_t *ri = &fin.items[ramp1_inst_idx];
        const rv_ncp_t *rncp = &inst_ncps[ri->ncp_idx];
        printf("[RAMP1 INFO] pos=(%.1f,%.1f,%.1f) polys=%u bound_r=%.1f\n",
               (double)ri->pos.x, (double)ri->pos.y, (double)ri->pos.z,
               (unsigned)rncp->poly_count, (double)rncp->bound_radius);

        /* Spawn right in front of RAMP1 facing +Z (0.0 turns), drive onto ramp */
        rv_car_reset(&car, rv_v3(1604.0f, 109.0f, 4150.0f), 0.0f);
        float min_y = car.pos.y;
        float max_pitch = -10.0f;
        for (int f = 0; f < 150; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            in.throttle = 1.0f;
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
            if (car.pos.y < min_y) min_y = car.pos.y;
            if (car.pitch > max_pitch) max_pitch = car.pitch;
        }
        printf("[RAMP1 CLIMB] start_y=109.0 -> min_y=%.1f (climbed %.1f units), max_pitch=%.2f rad, end=(%.1f,%.1f,%.1f)\n",
               (double)min_y, (double)(109.0f - min_y), (double)max_pitch,
               (double)car.pos.x, (double)car.pos.y, (double)car.pos.z);
        CHECK(min_y < 40.0f, "car climbed solid RAMP1 instance instead of driving through it");
        CHECK(max_pitch > 0.12f, "car nose pitched UP while climbing RAMP1");
    }

    /* 3. Sprint 1 Regression Test: Drive directly into the solid front tire of a parked BMW prop! */
    if (bmw_inst_idx >= 0) {
        const rv_instance_t *bi = &fin.items[bmw_inst_idx];
        /* BMW front tire sits at local x=+352, z=+650 (real ground clearance exists under center!).
         * Spawn 560 units outside BMW's front-right tire, 25 units above road, aimed straight at it! */
        float lx = bi->rot[0], lz = bi->rot[2];
        float fx = bi->rot[6], fz = bi->rot[8];
        rv_vec3_t tire_ref = rv_v3(bi->pos.x + fx * 650.0f, bi->pos.y, bi->pos.z + fz * 650.0f);
        rv_vec3_t spawn = rv_v3(tire_ref.x + lx * 560.0f, bi->pos.y - 25.0f, tire_ref.z + lz * 560.0f);
        float aim_yaw = atan2f(-lx, -lz);
        rv_car_reset(&car, spawn, aim_yaw / RV_TWO_PI);

        float peak_imp = 0.0f;
        float min_dist = 1e9f;
        for (int f = 0; f < 120; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            if (f >= 10) in.throttle = 1.0f;
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
            if (car.collision_impulse > peak_imp) peak_imp = car.collision_impulse;
            float dx = car.pos.x - tire_ref.x;
            float dz = car.pos.z - tire_ref.z;
            float dist_side = fabsf(dx * lx + dz * lz);
            if (dist_side < min_dist) min_dist = dist_side;
        }
        printf("[BMW TIRE SOLID] bmw=(%.1f,%.1f,%.1f) peak_imp=%.1f min_side_dist=%.1f (tire_face=352)\n",
               (double)bi->pos.x, (double)bi->pos.y, (double)bi->pos.z,
               (double)peak_imp, (double)min_dist);
        CHECK(peak_imp > 100.0f, "car registered solid collision impulse against BMW tire");
        CHECK(min_dist > 330.0f, "car bounced cleanly off solid BMW tire without passing through");
    }

    /* 4. Sprint 1 Regression Test (Screenshot 2): Dirt slope roll at (-16996, 51, 21541) */
    {
        rv_car_reset(&car, rv_v3(-16996.0f, 30.0f, 21541.0f), 0.0f);
        float max_abs_roll = 0.0f;
        bool slope_finite = true;
        for (int f = 0; f < 90; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            if (f > 20) in.throttle = 0.35f;
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
            if (fabsf(car.roll) > max_abs_roll) max_abs_roll = fabsf(car.roll);
            if (!isfinite(car.pos.y) || !isfinite(car.roll)) slope_finite = false;
        }
        printf("[SLOPE ROLL] max_abs_roll=%.3f rad, end=(%.1f,%.1f,%.1f), gnd=%d/4\n",
               (double)max_abs_roll, (double)car.pos.x, (double)car.pos.y, (double)car.pos.z,
               car.grounded_count);
        CHECK(slope_finite, "dirt slope physics finite");
        CHECK(max_abs_roll > 0.05f, "car tilted laterally (roll) on steep dirt mound");
        CHECK(car.pos.y > -80.0f, "car stayed planted on dirt mound without suspension launch");
    }

    /* 5. High-Speed Thin Ramp Test (User Screenshot: Cougar at full speed hitting RAMP3!) */
    if (ramp3_inst_idx >= 0) {
        const rv_instance_t *r3 = &fin.items[ramp3_inst_idx];
        /* RAMP3 top face rises along +local_Z = (rot[6], rot[7], rot[8]) from z=-194 to z=+117!
         * Spawn Cougar 620 units BEFORE the ramp bottom lip along -local_Z so it hits RAMP3 at >30 MPH! */
        float fx = r3->rot[6], fz = r3->rot[8];
        float flen = sqrtf(fx * fx + fz * fz);
        if (flen > 1e-4f) { fx /= flen; fz /= flen; }
        rv_vec3_t spawn = rv_v3(r3->pos.x - fx * 620.0f, r3->pos.y - 20.0f, r3->pos.z - fz * 620.0f);
        float aim_yaw = atan2f(fx, fz);
        rv_car_reset(&car, spawn, aim_yaw / RV_TWO_PI);

        float entry_mph = 0.0f;
        float min_y = car.pos.y;
        float max_pitch = -10.0f;
        float min_vy = 0.0f;
        for (int f = 0; f < 130; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            in.throttle = 1.0f;
            rv_car_step(&car, &cougar_params, &ncp, &inst_cols, &in, dt);
            if (f < 35 && car.speed_mph > entry_mph) entry_mph = car.speed_mph;
            if (car.pos.y < min_y) min_y = car.pos.y;
            if (car.pitch > max_pitch) max_pitch = car.pitch;
            if (car.vel.y < min_vy) min_vy = car.vel.y;
        }
        printf("[RAMP3 HIGH-SPEED COUGAR] entry=%.1fmph -> min_y=%.1f (climbed %.1fu), max_pitch=%.2f rad, launch_vy=%.1f\n",
               (double)entry_mph, (double)min_y, (double)(r3->pos.y - min_y),
               (double)max_pitch, (double)min_vy);
        CHECK(entry_mph > 25.0f, "Cougar hit RAMP3 at genuinely high speed");
        CHECK(min_y < r3->pos.y - 120.0f, "Cougar climbed & launched off thin RAMP3 at high speed (zero tunneling!)");
        CHECK(max_pitch > 0.22f, "Cougar pitched nose UP cleanly along RAMP3");
        CHECK(min_vy < -200.0f, "Cougar gained real upward launch velocity on RAMP3");
    }

    /* 6. Mass-Dependent Uphill Climb Test (Light RC Bandit m=1.2 vs Heavy Mouse m=2.3 climbing RAMP3 under throttle!) */
    if (ramp3_inst_idx >= 0) {
        const rv_instance_t *r3 = &fin.items[ramp3_inst_idx];
        float fx = r3->rot[6], fz = r3->rot[8];
        float flen = sqrtf(fx * fx + fz * fz);
        if (flen > 1e-4f) { fx /= flen; fz /= flen; }
        /* Place BOTH cars at the exact same spot on the lower half of RAMP3 facing uphill */
        rv_vec3_t on_ramp = rv_v3(r3->pos.x - fx * 110.0f, r3->pos.y - 65.0f, r3->pos.z - fz * 110.0f);
        float aim_yaw = atan2f(fx, fz);
        rv_car_state_t rc_c, ms_c;
        rv_car_reset(&rc_c, on_ramp, aim_yaw / RV_TWO_PI);
        rv_car_reset(&ms_c, on_ramp, aim_yaw / RV_TWO_PI);
        /* Climb under identical 65% throttle for 24 frames: power-to-weight F/m - g*sin(theta) favors lighter car! */
        for (int f = 0; f < 32; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            if (f == 8) {
                rc_c.vel = rv_v3(fx * 420.0f, -240.0f, fz * 420.0f);
                ms_c.vel = rv_v3(fx * 420.0f, -240.0f, fz * 420.0f);
            }
            if (f >= 8) in.throttle = 0.65f;
            rv_car_step(&rc_c, &params, &ncp, &inst_cols, &in, dt);
            rv_car_step(&ms_c, &mouse_params, &ncp, &inst_cols, &in, dt);
        }
        printf("[MASS SLOPE] climbing RAMP3 (65%% gas): RC(m=%.1f) v_fwd=%.1f vs Mouse(m=%.1f) v_fwd=%.1f\n",
               (double)params.mass, (double)rc_c.speed_units,
               (double)mouse_params.mass, (double)ms_c.speed_units);
        CHECK(rc_c.speed_units > 100.0f && ms_c.speed_units > 50.0f, "both cars climb RAMP3 under real G=2200");
        CHECK(ms_c.speed_units < rc_c.speed_units - 40.0f, "heavier Mouse climbs slower uphill than lighter RC Bandit");
    }

    /* 7. Per-Car Physics Differentiation: TopSpeed, Launch Accel & Braking (Cougar vs RC vs Mouse) */
    {
        rv_car_state_t c_rc, c_cougar, c_mouse;
        rv_car_reset(&c_rc,     inf.start_pos, inf.start_rot);
        rv_car_reset(&c_cougar, inf.start_pos, inf.start_rot);
        rv_car_reset(&c_mouse,  inf.start_pos, inf.start_rot);

        float rc_1s = 0.0f, cougar_1s = 0.0f, mouse_1s = 0.0f;
        float rc_top = 0.0f, cougar_top = 0.0f, mouse_top = 0.0f;
        for (int f = 0; f < 220; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            if (f >= 10) in.throttle = 1.0f;
            rv_car_step(&c_rc,     &params,        &ncp, &inst_cols, &in, dt);
            rv_car_step(&c_cougar, &cougar_params, &ncp, &inst_cols, &in, dt);
            rv_car_step(&c_mouse,  &mouse_params,  &ncp, &inst_cols, &in, dt);
            if (f == 28) {
                rc_1s     = c_rc.speed_mph;
                cougar_1s = c_cougar.speed_mph;
                mouse_1s  = c_mouse.speed_mph;
            }
            if (c_rc.speed_mph > rc_top)         rc_top     = c_rc.speed_mph;
            if (c_cougar.speed_mph > cougar_top) cougar_top = c_cougar.speed_mph;
            if (c_mouse.speed_mph > mouse_top)   mouse_top  = c_mouse.speed_mph;
        }
        /* Now brake test from equal 28 MPH straight speed */
        rv_car_reset(&c_rc,    inf.start_pos, inf.start_rot);
        rv_car_reset(&c_mouse, inf.start_pos, inf.start_rot);
        for (int f = 0; f < 10; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            rv_car_step(&c_rc, &params, &ncp, &inst_cols, &in, dt);
            rv_car_step(&c_mouse, &mouse_params, &ncp, &inst_cols, &in, dt);
        }
        float sy = sinf(c_rc.yaw), cy = cosf(c_rc.yaw);
        c_rc.vel    = rv_v3(sy * 2500.0f, 0.0f, cy * 2500.0f);
        c_mouse.vel = rv_v3(sy * 2500.0f, 0.0f, cy * 2500.0f);
        c_rc.speed_units    = 2500.0f;
        c_mouse.speed_units = 2500.0f;
        rv_vec3_t rc_bstart = c_rc.pos, ms_bstart = c_mouse.pos;
        for (int f = 0; f < 45; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            in.brake = 1.0f;
            if (c_rc.speed_units > 5.0f)    rv_car_step(&c_rc, &params, &ncp, &inst_cols, &in, dt);
            if (c_mouse.speed_units > 5.0f) rv_car_step(&c_mouse, &mouse_params, &ncp, &inst_cols, &in, dt);
        }
        float rc_stop_d = rv_v3_len(rv_v3_sub(c_rc.pos, rc_bstart));
        float ms_stop_d = rv_v3_len(rv_v3_sub(c_mouse.pos, ms_bstart));

        printf("[PER-CAR] 1s_launch: RC=%.1f Cougar=%.1f Mouse=%.1f | top: RC=%.1f Cougar=%.1f Mouse=%.1f | brake_dist: RC=%.1f Mouse=%.1f\n",
               (double)rc_1s, (double)cougar_1s, (double)mouse_1s,
               (double)rc_top, (double)cougar_top, (double)mouse_top,
               (double)rc_stop_d, (double)ms_stop_d);
        CHECK(cougar_top > rc_top + 6.0f, "Cougar (TopSpeed 49) is clearly faster than RC Bandit (33.5)");
        CHECK(rc_1s > mouse_1s + 1.0f, "lighter/quicker RC Bandit launches faster than heavy Mouse");
        CHECK(rc_stop_d < ms_stop_d - 20.0f, "lighter RC Bandit brakes in shorter distance than heavy Mouse");
    }

    /* 8. User Screenshot Test: Supermarket 2 Ramp p[187] at (3407, -14, -14103) with Cougar! */
    {
        snprintf(path, sizeof(path), "%s/levels/market2/market2.ncp", assets);
        uint8_t *m2_raw = load_file(path, &sz);
        CHECK(m2_raw != NULL, "load market2.ncp");
        rv_ncp_t m2_ncp;
        CHECK(m2_raw && rv_parse_ncp(m2_raw, sz, &arena, &m2_ncp), "parse market2.ncp");
        free(m2_raw);

        /* Ramp p[187] runs from x=3375 (y=0) up to x=3000 (y=-250) along -X (yaw = -PI/2 = 0.75 turns).
         * Spawn Cougar 800 units ahead at x=4200, z=-14125, drive full throttle straight up & jump! */
        rv_car_reset(&car, rv_v3(4200.0f, -14.0f, -14125.0f), 0.75f);
        float peak_entry = 0.0f, min_y = 0.0f, min_vy = 0.0f, max_pitch = -10.0f;
        for (int f = 0; f < 130; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            in.throttle = 1.0f;
            rv_car_step(&car, &cougar_params, &m2_ncp, NULL, &in, dt);
            if (car.pos.x > 3375.0f && car.speed_mph > peak_entry) peak_entry = car.speed_mph;
            if (car.pos.y < min_y) min_y = car.pos.y;
            if (car.vel.y < min_vy) min_vy = car.vel.y;
            if (car.pitch > max_pitch) max_pitch = car.pitch;
        }
        printf("[MARKET2 RAMP COUGAR] entry=%.1fmph -> min_y=%.1f (ramp top=-250), launch_vy=%.1f, pitch=%.2f, end_x=%.0f\n",
               (double)peak_entry, (double)min_y, (double)min_vy, (double)max_pitch, (double)car.pos.x);
        CHECK(min_y < -250.0f, "Cougar climbed & jumped cleanly off Supermarket 2 ramp (not stopped at base!)");
        CHECK(min_vy < -350.0f, "Cougar launched into the air off Supermarket 2 ramp");
        CHECK(car.pos.x < 2800.0f, "Cougar cleared well past the top of Supermarket 2 ramp");
    }

    /* 9. User Screenshot Test: Toys in the Hood Dirt Pit (-17297, 562, 21157) with Toyeca! */
    {
        snprintf(path, sizeof(path), "%s/cars/toyeca/parameters.txt", assets);
        uint8_t *ty_raw = load_file(path, &sz);
        if (!ty_raw) { snprintf(path, sizeof(path), "%s/cars/toyeca/Parameters.txt", assets); ty_raw = load_file(path, &sz); }
        rv_car_params_t toyeca_params;
        CHECK(ty_raw && rv_parse_car_params((const char *)ty_raw, sz, &toyeca_params), "parse Toyeca parameters.txt");
        free(ty_raw);

        /* Spawn Toyeca at the pipe-to-dirt-pit exit (-17560, 625, 21400) facing -Z (0.5 turns),
         * the exact Toys in the Hood racing line climbing from y=650 up to street level y=75! */
        rv_car_reset(&car, rv_v3(-17560.0f, 625.0f, 21400.0f), 0.5f);
        float min_y = car.pos.y, max_mph = 0.0f;
        for (int f = 0; f < 200; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            in.throttle = 1.0f;
            rv_car_step(&car, &toyeca_params, &ncp, &inst_cols, &in, dt);
            if (car.pos.y < min_y) min_y = car.pos.y;
            if (car.speed_mph > max_mph) max_mph = car.speed_mph;
        }
        printf("[DIRT PIT TOYECA] start_y=625 -> min_y=%.1f (climbed %.1fu), max_mph=%.1f, end=(%.0f,%.0f,%.0f)\n",
               (double)min_y, (double)(625.0f - min_y), (double)max_mph,
               (double)car.pos.x, (double)car.pos.y, (double)car.pos.z);
        CHECK(min_y < 120.0f, "Toyeca climbed cleanly out of Toys in the Hood dirt pit to street level");
        CHECK(max_mph > 20.0f, "Toyeca accelerated cleanly up the dirt pit exit ramp");
    }

    /* 10. v0.3 6-DOF Test: Curved Drainage Pipe ("El Tubo") Wall-Ride in Toys in the Hood!
     * Pipe runs along X in [-14275 .. -12175], bottom at y=850, z=26100, curved walls at 67.7 deg! */
    {
        /* Spawn Toyeca inside the drainage pipe moving along +X (0.25 turns) at 32 MPH (2860 u/s)! */
        rv_car_reset(&car, rv_v3(-14000.0f, 825.0f, 26100.0f), 0.25f);
        car.vel = rv_v3(2860.0f, 0.0f, 0.0f);
        float max_abs_roll = 0.0f;
        float min_pipe_y   = car.pos.y;
        float min_spd_mph  = 999.0f;
        int   pipe_gnd     = 0;
        bool  pipe_finite  = true;
        for (int f = 0; f < 46; ++f) {
            rv_car_input_t in;
            memset(&in, 0, sizeof(in));
            in.throttle = 1.0f;
            /* Steer toward the curved side wall to climb the pipe bank, then straighten */
            if (f >= 4 && f < 24) in.steer = 0.45f;
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
            if (fabsf(car.roll) > max_abs_roll) max_abs_roll = fabsf(car.roll);
            if (car.pos.y < min_pipe_y) min_pipe_y = car.pos.y;
            if (f > 8 && car.speed_mph < min_spd_mph) min_spd_mph = car.speed_mph;
            if (car.grounded_count >= 2) pipe_gnd++;
            if (!isfinite(car.pos.x) || !isfinite(car.pos.y) || !isfinite(car.pos.z)) pipe_finite = false;
        }
        printf("[DRAINAGE PIPE] max_roll=%.2f rad, min_y=%.1f (bottom=850), min_mph=%.1f, gnd=%d/46, end=(%.0f,%.0f,%.0f)\n",
               (double)max_abs_roll, (double)min_pipe_y, (double)min_spd_mph, pipe_gnd,
               (double)car.pos.x, (double)car.pos.y, (double)car.pos.z);
        CHECK(pipe_finite, "drainage pipe 6-DOF physics stayed finite");
        CHECK(max_abs_roll > 0.35f, "car banked dynamically up the curved drainage pipe wall");
        CHECK(min_pipe_y < 770.0f, "car climbed high up the curved pipe wall instead of hitting a vertical stop");
        CHECK(min_spd_mph > 18.0f, "car maintained speed smoothly through the curved pipe without wall friction snag");
        CHECK(pipe_gnd >= 32, "local-down suspension kept tires engaged on curved pipe wall");
    }

    /* 11. v0.3 6-DOF Test: Authentic 27-Material Detection (DIRT2=19 in pit, GRASS=12 on lawn, NOT ICE!) */
    {
        /* Drop RC Bandit onto the dirt pit floor (mat=19 = DIRT2) */
        rv_car_reset(&car, rv_v3(-17550.0f, 620.0f, 21600.0f), 0.0f);
        for (int f = 0; f < 25; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
        }
        printf("[MAT CHECK] dirt pit mat=%u (%s), inertia=(%.0f,%.0f,%.0f)\n",
               car.surface_material, rv_material_name(car.surface_material),
               (double)params.inertia.x, (double)params.inertia.y, (double)params.inertia.z);
        CHECK(car.surface_material == RV_MAT_DIRT2, "dirt pit surface identified as exact RV_MAT_DIRT2 (19)");
        CHECK(strcmp(rv_material_name(RV_MAT_GRASS), "GRASS") == 0, "material 12 is GRASS (not ICE)");
        CHECK(params.inertia.x > 800.0f && params.inertia.z > 200.0f, "parsed 3x3 BODY.Inertia diagonal from Parameters.txt");
    }

    /* 12. v0.5 Test: Manual Animated Flip (stays upside-down until Triangle pressed, then hops & rolls upright!) */
    {
        rv_car_reset(&car, inf.start_pos, inf.start_rot);
        /* Invert the car upside down (roof on road) */
        car.down  = rv_v3(0.0f, -1.0f, 0.0f);
        car.right = rv_v3_scale(car.right, -1.0f);
        for (int f = 0; f < 180; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
        }
        bool stayed_flipped = (car.down.y < -0.25f);
        float y_before_flip = car.pos.y;
        rv_car_input_t flip_in; memset(&flip_in, 0, sizeof(flip_in));
        flip_in.flip_car = true;
        rv_car_step(&car, &params, &ncp, &inst_cols, &flip_in, dt);
        float min_flip_y = car.pos.y;
        bool mid_air_rolling = (car.flip_anim_timer > 0.3f && car.down.y < 0.85f);
        for (int f = 0; f < 55; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
            if (car.pos.y < min_flip_y) min_flip_y = car.pos.y;
        }
        bool manual_flipped = (car.down.y > 0.85f);
        printf("[ANIMATED FLIP] stayed=%d, hop=%.1fu, mid_roll=%d, landed_down_y=%.2f\n",
               stayed_flipped ? 1 : 0, (double)(y_before_flip - min_flip_y),
               mid_air_rolling ? 1 : 0, (double)car.down.y);
        CHECK(stayed_flipped, "upside-down car stays flipped (no auto-flip)");
        CHECK(mid_air_rolling && (y_before_flip - min_flip_y) > 15.0f, "manual flip executes animated physics hop+roll");
        CHECK(manual_flipped, "animated flip finishes cleanly upright on 4 wheels");
    }

    /* 13. v0.3.1 Test: Rear-View Camera (L1 look_back) & Arcade vs Simulation Differentiation */
    {
        rv_car_state_t c_arc, c_sim;
        memset(&c_arc, 0, sizeof(c_arc));
        memset(&c_sim, 0, sizeof(c_sim));
        c_arc.handling_mode = RV_HANDLING_ARCADE;
        c_sim.handling_mode = RV_HANDLING_SIMULATION;
        rv_car_reset(&c_arc, inf.start_pos, inf.start_rot);
        rv_car_reset(&c_sim, inf.start_pos, inf.start_rot);

        /* Rear-view camera check */
        rv_chase_cam_t rcam;
        memset(&rcam, 0, sizeof(rcam));
        rv_chase_cam_update(&rcam, &c_arc, &ncp, &inst_cols, 0, false, dt);
        rv_vec3_t fwd_view = rv_v3_norm(rv_v3_sub(rcam.target, rcam.eye));
        rv_chase_cam_update(&rcam, &c_arc, &ncp, &inst_cols, 0, true, dt);
        rv_vec3_t rear_view = rv_v3_norm(rv_v3_sub(rcam.target, rcam.eye));
        float dot_fwd  = rv_v3_dot(fwd_view,  c_arc.fwd);
        float dot_rear = rv_v3_dot(rear_view, c_arc.fwd);
        CHECK(dot_fwd > 0.80f && dot_rear < -0.80f, "rear-view camera looks cleanly backward on L1");

        /* Arcade vs Simulation launch + braking + corner roll comparison */
        float arc_30f = 0.0f, sim_30f = 0.0f;
        float arc_max_roll = 0.0f, sim_max_roll = 0.0f;
        for (int f = 0; f < 100; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            if (f >= 5) in.throttle = 1.0f;
            if (f >= 45 && f < 95) in.steer = 1.0f;
            rv_car_step(&c_arc, &params, &ncp, &inst_cols, &in, dt);
            rv_car_step(&c_sim, &params, &ncp, &inst_cols, &in, dt);
            if (f == 18) { arc_30f = c_arc.speed_mph; sim_30f = c_sim.speed_mph; }
            if (fabsf(c_arc.roll) > arc_max_roll) arc_max_roll = fabsf(c_arc.roll);
            if (fabsf(c_sim.roll) > sim_max_roll) sim_max_roll = fabsf(c_sim.roll);
        }
        printf("[ARCADE vs SIM] 0.5s launch: ARC=%.1f SIM=%.1f | corner_roll: ARC=%.3f SIM=%.3f | rear_dot=%.2f\n",
               (double)arc_30f, (double)sim_30f, (double)arc_max_roll, (double)sim_max_roll, (double)dot_rear);
        CHECK(arc_30f > sim_30f + 1.0f, "Arcade launches snappier than Simulation");
        CHECK(sim_max_roll > arc_max_roll + 0.02f, "Simulation exhibits noticeably deeper body roll in hard turns");
    }

    /* 14. v0.5 Test: Per-Car Personality (Pest Control Glow/RWD oversteer vs Toyeca 4WD + Skidmarks!) */
    {
        snprintf(path, sizeof(path), "%s/cars/tc3/parameters.txt", assets);
        uint8_t *pc_raw = load_file(path, &sz);
        snprintf(path, sizeof(path), "%s/cars/toyeca/parameters.txt", assets);
        uint8_t *ty_raw = load_file(path, &sz);
        size_t sz_pc = 0, sz_ty = 0;
        free(pc_raw); free(ty_raw);
        snprintf(path, sizeof(path), "%s/cars/tc3/parameters.txt", assets);
        pc_raw = load_file(path, &sz_pc);
        snprintf(path, sizeof(path), "%s/cars/toyeca/parameters.txt", assets);
        ty_raw = load_file(path, &sz_ty);

        rv_car_params_t p_pc, p_ty;
        CHECK(pc_raw && rv_parse_car_params((const char *)pc_raw, sz_pc, &p_pc), "parse Pest Control for personality test");
        CHECK(ty_raw && rv_parse_car_params((const char *)ty_raw, sz_ty, &p_ty), "parse Toyeca for personality test");
        free(pc_raw); free(ty_raw);

        rv_car_state_t c_pc, c_ty;
        memset(&c_pc, 0, sizeof(c_pc)); memset(&c_ty, 0, sizeof(c_ty));
        rv_car_reset(&c_pc, inf.start_pos, inf.start_rot);
        rv_car_reset(&c_ty, inf.start_pos, inf.start_rot);

        float pc_slip_sum = 0.0f, ty_slip_sum = 0.0f;
        float pc_lat_max  = 0.0f, ty_lat_max  = 0.0f;
        for (int f = 0; f < 95; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            in.throttle = 1.0f;
            if (f >= 45 && f < 85) in.steer = 0.85f;
            rv_car_step(&c_pc, &p_pc, &ncp, &inst_cols, &in, dt);
            rv_car_step(&c_ty, &p_ty, &ncp, &inst_cols, &in, dt);
            if (f >= 45 && f < 85) {
                pc_slip_sum += c_pc.wheel_slip[2] + c_pc.wheel_slip[3];
                ty_slip_sum += c_ty.wheel_slip[2] + c_ty.wheel_slip[3];
                float lp = fabsf(rv_v3_dot(c_pc.vel, c_pc.right));
                float lt = fabsf(rv_v3_dot(c_ty.vel, c_ty.right));
                if (lp > pc_lat_max) pc_lat_max = lp;
                if (lt > ty_lat_max) ty_lat_max = lt;
            }
        }
        printf("[PERSONALITY] Pest Control (Glow/RWD): lat=%.0f slip=%.1f | Toyeca (4WD): lat=%.0f slip=%.1f\n",
               (double)pc_lat_max, (double)pc_slip_sum, (double)ty_lat_max, (double)ty_slip_sum);
        CHECK(pc_slip_sum > 2.0f, "cornering generates live wheel_slip for 3D skidmarks");
        CHECK(pc_slip_sum > ty_slip_sum * 1.15f, "Pest Control RWD/UnderMax=0.95 slides tail noticeably more than Toyeca 4WD");
    }

    /* 15. v0.5 Test: Mass-Dependent 6-DOF Impact (1/Mass: Light R6 Turbo vs Heavy Mouse!) */
    {
        snprintf(path, sizeof(path), "%s/cars/r5/parameters.txt", assets);
        size_t sz_l = 0, sz_h = 0;
        uint8_t *l_raw = load_file(path, &sz_l);
        snprintf(path, sizeof(path), "%s/cars/mouse/parameters.txt", assets);
        uint8_t *h_raw = load_file(path, &sz_h);

        rv_car_params_t p_light, p_heavy;
        CHECK(l_raw && rv_parse_car_params((const char *)l_raw, sz_l, &p_light), "parse light car (R6 Turbo)");
        CHECK(h_raw && rv_parse_car_params((const char *)h_raw, sz_h, &p_heavy), "parse heavy car (Mouse)");
        free(l_raw); free(h_raw);

        rv_car_state_t c_light, c_heavy;
        memset(&c_light, 0, sizeof(c_light)); memset(&c_heavy, 0, sizeof(c_heavy));
        rv_car_reset(&c_light, inf.start_pos, inf.start_rot);
        rv_car_reset(&c_heavy, inf.start_pos, inf.start_rot);

        /* Apply IDENTICAL Firework blast impulse to both cars */
        rv_vec3_t blast = rv_v3(0.0f, -900.0f, 800.0f);
        rv_vec3_t hit_r = rv_v3(16.0f, 8.0f, -18.0f);
        rv_car_apply_impulse(&c_light, &p_light, blast, hit_r);
        rv_car_apply_impulse(&c_heavy, &p_heavy, blast, hit_r);

        float v_light = -c_light.vel.y;
        float v_heavy = -c_heavy.vel.y;
        float w_light = rv_v3_len(c_light.ang_vel);
        float w_heavy = rv_v3_len(c_heavy.ang_vel);
        printf("[1/MASS IMPACT] Light (%.1fkg): vy=%.0f w=%.2f | Heavy (%.1fkg): vy=%.0f w=%.2f\n",
               (double)p_light.mass, (double)v_light, (double)w_light,
               (double)p_heavy.mass, (double)v_heavy, (double)w_heavy);
        CHECK(v_light > v_heavy * 1.8f, "light car launches far higher than heavy car under identical weapon impulse");
        CHECK(w_light > w_heavy * 1.3f, "light car tumbles with stronger angular velocity than heavy car");
    }

    /* 16. v0.5 Test: Flexible RC Whip Antenna Physics (bends back under accel, swings forward under braking!) */
    {
        rv_car_reset(&car, inf.start_pos, inf.start_rot);
        float min_bend_accel = 0.0f, max_bend_brake = -1.0f;
        for (int f = 0; f < 80; ++f) {
            rv_car_input_t in; memset(&in, 0, sizeof(in));
            if (f < 45) in.throttle = 1.0f;
            else        in.brake    = 1.0f;
            rv_car_step(&car, &params, &ncp, &inst_cols, &in, dt);
            if (f < 45 && car.aerial_bend_z < min_bend_accel) min_bend_accel = car.aerial_bend_z;
            if (f >= 45 && car.aerial_bend_z > max_bend_brake) max_bend_brake = car.aerial_bend_z;
        }
        rv_mat4_t segs[3], tip, axm, spm;
        bool ok_aer = rv_car_build_aerial_matrices(&car, &params, segs, &tip);
        bool ok_axl = rv_car_build_axle_matrix(&car, &params, 0, &axm);
        bool ok_spr = rv_car_build_spring_matrix(&car, &params, 0, &spm);
        printf("[AERIAL & SUSP] bend_accel=%.3f, bend_brake=%.3f | mats: aer=%d axl=%d spr=%d\n",
               (double)min_bend_accel, (double)max_bend_brake, ok_aer ? 1 : 0, ok_axl ? 1 : 0, ok_spr ? 1 : 0);
        CHECK(ok_aer && ok_axl && ok_spr, "RC Bandit aerial, axle and spring visual matrices build cleanly");
        CHECK(min_bend_accel < -0.05f, "flexible whip antenna bends backward under acceleration");
        CHECK(max_bend_brake > min_bend_accel + 0.06f, "flexible whip antenna rebounds forward under hard braking");
    }

    /* 17. v0.5 Test: 2 AI Cars on .fan + .fob Pickups + Car-vs-Car Elastic Collision */
    {
        snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.fan", assets);
        size_t sz_fan = 0, sz_fob = 0;
        uint8_t *fan_raw = load_file(path, &sz_fan);
        snprintf(path, sizeof(path), "%s/levels/nhood1/nhood1.fob", assets);
        uint8_t *fob_raw = load_file(path, &sz_fob);
        rv_fan_t fan; rv_fob_t fob;
        CHECK(fan_raw && rv_parse_fan(fan_raw, sz_fan, &arena, &fan), "parse nhood1.fan for AI test");
        CHECK(fob_raw && rv_parse_fob(fob_raw, sz_fob, &arena, &fob), "parse nhood1.fob for pickup test");
        free(fan_raw); free(fob_raw);

        rv_car_state_t racers[3];
        rv_car_params_t rparams[3] = { params, params, params };
        rv_ai_driver_t ais[2];
        rv_weapons_world_t ww;
        rv_weapons_init(&ww, &fob);
        CHECK(ww.pickup_count == 27, "weapons world loaded 27 .fob pickups");

        float yaw = inf.start_rot * RV_TWO_PI;
        rv_vec3_t fwd = rv_v3(sinf(yaw), 0.0f, cosf(yaw));
        rv_vec3_t rgt = rv_v3(cosf(yaw), 0.0f, -sinf(yaw));
        rv_car_reset(&racers[0], inf.start_pos, inf.start_rot);
        rv_car_reset(&racers[1], rv_v3_add(inf.start_pos, rv_v3_add(rv_v3_scale(fwd, 105.0f), rv_v3_scale(rgt, -54.0f))), inf.start_rot);
        rv_car_reset(&racers[2], rv_v3_add(inf.start_pos, rv_v3_add(rv_v3_scale(fwd, 165.0f), rv_v3_scale(rgt,  54.0f))), inf.start_rot);
        rv_ai_init(&ais[0], &fan, racers[1].pos, -0.16f, 0.94f);
        rv_ai_init(&ais[1], &fan, racers[2].pos,  0.16f, 0.98f);

        rv_vec3_t ai0_start = racers[1].pos, ai1_start = racers[2].pos;
        for (int f = 0; f < 240; ++f) {
            rv_car_input_t in0; memset(&in0, 0, sizeof(in0)); in0.throttle = 0.8f;
            rv_car_step(&racers[0], &rparams[0], &ncp, &inst_cols, &in0, dt);
            for (int a = 0; a < 2; ++a) {
                rv_car_input_t a_in;
                rv_ai_update(&ais[a], &racers[a + 1], &fan, dt, &a_in);
                rv_car_step(&racers[a + 1], &rparams[a + 1], &ncp, &inst_cols, &a_in, dt);
            }
            for (int a = 0; a < 3; ++a)
                for (int b = a + 1; b < 3; ++b)
                    rv_cars_resolve_collision(&racers[a], &rparams[a], &racers[b], &rparams[b]);
            rv_weapons_update(&ww, racers, rparams, NULL, 3, &ncp, dt);
        }
        float d0 = rv_v3_len(rv_v3_sub(racers[1].pos, ai0_start));
        float d1 = rv_v3_len(rv_v3_sub(racers[2].pos, ai1_start));
        /* Direct elastic collision test between 2 cars colliding head-on */
        rv_car_state_t ca = racers[0], cb = racers[1];
        ca.pos = rv_v3(0.0f, 0.0f, 0.0f); ca.vel = rv_v3(0.0f, 0.0f, 600.0f);
        cb.pos = rv_v3(0.0f, 0.0f, 40.0f); cb.vel = rv_v3(0.0f, 0.0f, 0.0f);
        bool collided = rv_cars_resolve_collision(&ca, &params, &cb, &params);
        printf("[2 AI + PICKUPS] AI0 dist=%.0fu (nodes=%d), AI1 dist=%.0fu (nodes=%d), car_hit=%d (cb.vz=%.0f)\n",
               (double)d0, ais[0].nodes_passed, (double)d1, ais[1].nodes_passed,
               collided ? 1 : 0, (double)cb.vel.z);
        CHECK(d0 > 2000.0f && d1 > 2000.0f, "both AI cars drove smoothly >2000u along .fan racing line");
        CHECK(collided && cb.vel.z > 300.0f, "car-vs-car elastic collision transferred momentum cleanly");

        /* 18. v0.7 Test: Full 8-Car Grid (1 Player + 7 AI LOD) 12-second multi-turn race soak! */
        {
            rv_car_state_t  grid8[8];
            rv_car_params_t gpar8[8];
            rv_ai_driver_t  gai8[8];
            rv_weapons_world_t ww8;
            rv_weapons_init(&ww8, &fob);
            static const float GF[8] = { 0, 95, 155, 220, 280, 345, 405, 470 };
            static const float GR[8] = { 0, -54, 54, -54, 54, -54, 54, 0 };
            static const float GB[8] = { 0, -0.15f, 0.15f, -0.08f, 0.08f, -0.18f, 0.18f, 0.0f };
            for (int c = 0; c < 8; ++c) {
                gpar8[c] = params;
                rv_vec3_t sp = rv_v3_add(inf.start_pos, rv_v3_add(rv_v3_scale(fwd, GF[c]), rv_v3_scale(rgt, GR[c])));
                memset(&grid8[c], 0, sizeof(grid8[c]));
                grid8[c].is_ai_lod = (c > 0);
                rv_car_reset(&grid8[c], sp, inf.start_rot);
                if (c > 0) rv_ai_init(&gai8[c], &fan, sp, GB[c], 0.90f + 0.015f * (float)c);
            }
            bool all_finite = true;
            /* Run 720 frames (12 full seconds!) — past Turn 1, Turn 2 and ZN 04/19! */
            for (int f = 0; f < 720; ++f) {
                rv_car_input_t in0; memset(&in0, 0, sizeof(in0)); in0.throttle = 0.85f;
                rv_car_step(&grid8[0], &gpar8[0], &ncp, &inst_cols, &in0, dt);
                for (int c = 1; c < 8; ++c) {
                    rv_car_input_t ain;
                    rv_ai_update(&gai8[c], &grid8[c], &fan, dt, &ain);
                    rv_car_step(&grid8[c], &gpar8[c], &ncp, &inst_cols, &ain, dt);
                }
                for (int a = 0; a < 8; ++a)
                    for (int b = a + 1; b < 8; ++b)
                        rv_cars_resolve_collision(&grid8[a], &gpar8[a], &grid8[b], &gpar8[b]);
                rv_weapons_update(&ww8, grid8, gpar8, NULL, 8, &ncp, dt);
            }
            int ai_racing_ok = 0;
            float min_prog = 1e9f, max_prog = 0.0f;
            for (int c = 0; c < 8; ++c) {
                if (!isfinite(grid8[c].pos.x) || !isfinite(grid8[c].pos.y) || !isfinite(grid8[c].pos.z)) all_finite = false;
                if (c > 0) {
                    float pr = rv_fan_node_progress(&fan, gai8[c].cur_node);
                    if (pr < min_prog) min_prog = pr;
                    if (pr > max_prog) max_prog = pr;
                    if (pr > 8000.0f) ai_racing_ok++;
                }
            }
            printf("[8-CAR 12s MULTI-TURN] finite=%d, AI_past_8000u=%d/7 (prog=%.0f..%.0fu)\n",
                   all_finite ? 1 : 0, ai_racing_ok, (double)min_prog, (double)max_prog);
            CHECK(all_finite && ai_racing_ok >= 6, "AI cars follow fixed .fan racing line cleanly around multiple turns!");
        }

        /* 19. v0.8 Test: ALL 11 Official Re-Volt Power-Ups (.ncp collisions, splashes, auras, Bomb pass, Global Star!) */
        {
            rv_car_state_t  wc[3];
            rv_car_params_t wp[3] = { params, params, params };
            rv_weapons_world_t ww11;
            rv_weapons_init(&ww11, &fob);

            /* Place car 0 at start, car 1 260u ahead, car 2 180u behind */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[1], rv_v3_mad(inf.start_pos, fwd, 260.0f), inf.start_rot);
            rv_car_reset(&wc[2], rv_v3_mad(inf.start_pos, fwd, -180.0f), inf.start_rot);

            /* (a) Firework Pack x3 + Lock-On + Homing Hit + 1/Mass Launch */
            int lock_t = rv_weapons_find_lock_target(wc, 0, 3);
            CHECK(lock_t == 1, "Firework lock-on targets rival ahead (car 1)");
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_FIREWORK_PACK, wc);
            CHECK(ww11.slots[0].ammo == 3, "Firework Pack starts with 3 ammo");
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            CHECK(ww11.slots[0].ammo == 2 && ww11.slots[0].held == RV_PWR_FIREWORK_PACK, "Firework Pack decrements to 2");
            float c1_vy_before = wc[1].vel.y;
            for (int f = 0; f < 30; ++f) rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
            CHECK(wc[1].vel.y < c1_vy_before - 200.0f, "Homing Firework hit rival ahead with upward 1/Mass blast!");

            /* (b) Water Balloon x3: bounces off real .ncp floor (does NOT fall through world!) & drenches! */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[1], rv_v3_mad(inf.start_pos, fwd, 520.0f), inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_WBALLOON, wc);
            CHECK(ww11.slots[0].ammo == 3, "Water Balloon starts with 3 ammo");
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            bool wb_bounced = false;
            float wb_max_y = -1e9f;
            for (int f = 0; f < 65; ++f) {
                rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
                for (int p = 0; p < RV_MAX_PROJECTILES; ++p) {
                    if (ww11.projectiles[p].active && ww11.projectiles[p].kind == RV_PWR_WBALLOON) {
                        if (ww11.projectiles[p].bounces >= 1) wb_bounced = true;
                        if (ww11.projectiles[p].pos.y > wb_max_y) wb_max_y = ww11.projectiles[p].pos.y;
                    }
                }
            }
            CHECK(wb_bounced && wb_max_y < inf.start_pos.y + 80.0f, "Water Balloon bounced off .ncp floor instead of falling through!");

            /* (c) Traveling Shockwave moves forward along .ncp & launches car 1 */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[1], rv_v3_mad(inf.start_pos, fwd, 320.0f), inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_SHOCKWAVE, wc);
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            for (int f = 0; f < 30; ++f) rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
            CHECK(wc[1].vel.y < -300.0f, "Traveling Shockwave launched rival ahead into the air!");

            /* (d) Electro Pulse zaps rival + Battery blocks/cancels zap! */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[1], rv_v3_mad(inf.start_pos, fwd, 180.0f), inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_ELECTRO, wc);
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
            CHECK(wc[0].electro_timer > 9.0f && wc[1].zapped_timer > 2.5f && ww11.arc_count >= 1,
                  "Electro Pulse activates blue aura, lightning arc & cuts rival power!");
            rv_weapons_give_powerup(&ww11, 1, RV_PWR_BATTERY, wc);
            rv_weapons_fire(&ww11, 1, wc, wp, 3, false);
            CHECK(wc[1].turbo_timer > 5.0f && wc[1].zapped_timer == 0.0f,
                  "Battery Turbo activates orange aura & immediately cancels Electro Pulse zap!");

            /* (e) Ball Bearing drops behind & rolls along .ncp to smash car 2 */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[2], rv_v3_mad(inf.start_pos, fwd, -140.0f), inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_BALL, wc);
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            for (int f = 0; f < 35; ++f) rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
            CHECK(rv_v3_len(wc[2].vel) > 250.0f, "Rolling steel Ball Bearing struck pursuing rival on .ncp!");

            /* (f) Clone Pick Up explodes like a Bomb when rival touches it */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_CLONE, wc);
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            rv_car_reset(&wc[2], rv_v3_mad(inf.start_pos, fwd, -62.0f), inf.start_rot);
            rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
            CHECK(wc[2].vel.y < -300.0f, "Clone Pick Up detonated when rival touched decoy bolt!");

            /* (g) Bomb auto-arms (10s), passes on bump to car 1, then detonates at 0! */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[1], rv_v3_mad(inf.start_pos, fwd, 40.0f), inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_BOMB, wc);
            CHECK(wc[0].bomb_timer > 9.5f, "Bomb auto-activates 10s countdown on receipt");
            rv_weapons_on_car_bump(&ww11, 0, 1, wc);
            CHECK(wc[0].bomb_timer == 0.0f && wc[1].bomb_timer > 9.0f && wc[0].bomb_grace_timer > 0.5f,
                  "Hot-Potato Bomb transferred cleanly from car 0 to car 1 on bump!");
            wc[1].bomb_timer = 0.05f;
            for (int f = 0; f < 6; ++f) rv_weapons_update(&ww11, wc, wp, NULL, 3, &ncp, dt);
            CHECK(wc[1].bomb_timer == 0.0f && wc[1].vel.y < -400.0f, "Bomb detonated at 0s with massive upward blast!");

            /* (h) Global Star cuts power of ALL opponents track-wide (even 5000u away!) */
            rv_car_reset(&wc[0], inf.start_pos, inf.start_rot);
            rv_car_reset(&wc[1], rv_v3_mad(inf.start_pos, fwd, 4500.0f), inf.start_rot);
            rv_car_reset(&wc[2], rv_v3_mad(inf.start_pos, fwd, -3500.0f), inf.start_rot);
            rv_weapons_give_powerup(&ww11, 0, RV_PWR_GLOBAL_STAR, wc);
            rv_weapons_fire(&ww11, 0, wc, wp, 3, false);
            CHECK(wc[0].star_flash_timer > 1.0f && wc[1].zapped_timer > 2.5f && wc[2].zapped_timer > 2.5f,
                  "Global Star zaps ALL opponents across entire track simultaneously!");

            printf("[ALL 11 POWER-UPS] lock=%d fw_hit=1 wb_bounce=%d sw_hit=1 elec_arc=%d ball=1 clone=1 bomb_pass=1 gstar=1\n",
                   lock_t, wb_bounced ? 1 : 0, ww11.arc_count);
        }

        /* 20. v0.8.5 User Screenshot Test: Botanical Garden ZN 13/16 Stone Ramp Jump (1280u gap!) with Toyeca in SIM! */
        {
            snprintf(path, sizeof(path), "%s/levels/garden1/garden1.ncp", assets);
            uint8_t *g1_raw = load_file(path, &sz);
            CHECK(g1_raw != NULL, "load garden1.ncp");
            rv_ncp_t g1_ncp;
            CHECK(g1_raw && rv_parse_ncp(g1_raw, sz, &arena, &g1_ncp), "parse garden1.ncp");
            free(g1_raw);

            snprintf(path, sizeof(path), "%s/cars/toyeca/parameters.txt", assets);
            uint8_t *ty_raw = load_file(path, &sz);
            rv_car_params_t ty_p;
            CHECK(ty_raw && rv_parse_car_params((const char *)ty_raw, sz, &ty_p), "parse Toyeca for Garden1 jump");
            free(ty_raw);

            /* Ramp p[2904..2907] (24.7 deg) tops at y=-1188, z=-14648; far bridge lands at y=-1188, z=-13368 (1280u gap!).
             * Start Toyeca in SIMULATION mode approaching straight down the stone path (+Z, 0.0 turns) from z=-16800! */
            rv_car_state_t gcar;
            memset(&gcar, 0, sizeof(gcar));
            gcar.handling_mode = RV_HANDLING_SIMULATION;
            rv_car_reset(&gcar, rv_v3(1000.0f, -1060.0f, -16800.0f), 0.0f);

            float peak_mph = 0.0f, min_y = 0.0f, best_z = -99999.0f;
            bool landed_across = false;
            for (int f = 0; f < 160; ++f) {
                rv_car_input_t in; memset(&in, 0, sizeof(in));
                in.throttle = 1.0f;
                rv_car_step(&gcar, &ty_p, &g1_ncp, NULL, &in, dt);
                if (gcar.speed_mph > peak_mph) peak_mph = gcar.speed_mph;
                if (gcar.pos.y < min_y) min_y = gcar.pos.y;
                if (gcar.pos.z > best_z) best_z = gcar.pos.z;
                if (gcar.pos.z >= -13368.0f && gcar.pos.y <= -1150.0f && gcar.grounded_count >= 2) {
                    landed_across = true;
                }
            }
            printf("[GARDEN1 ZN13 JUMP TOYECA SIM] peak=%.1fmph (TopEnd=%.0f) min_y=%.0f best_z=%.0f (target>=-13368) landed=%d\n",
                   (double)peak_mph, (double)ty_p.top_end, (double)min_y, (double)best_z, landed_across ? 1 : 0);
            CHECK(peak_mph >= 36.0f, "Toyeca reaches authentic >=36 MPH in Simulation mode before Botanical Garden ramp");
            CHECK(best_z >= -13368.0f && landed_across, "Toyeca clears the 1280u Botanical Garden ZN 13 gap cleanly onto the far bridge!");
        }
    }

    printf("=== PHYSICS TESTS: %d/%d PASSED ===\n", g_run - g_fail, g_run);
    return g_fail ? 1 : 0;
}
