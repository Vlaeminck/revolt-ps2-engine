#include "physics/rv_physics.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

/* Re-Volt world scale calibration:
 * ~100 units ~= 1 meter (RC scale); crisp RC gravity in +Y (downwards).
 * 4x internal sub-stepping (240 Hz at 60 FPS) prevents tunneling through thin ramps/curbs
 * even for 49 MPH supercars (Cougar moves ~8.5 units/substep vs 27.6-unit RAMP3 thickness). */
#define RV_GRAVITY        2150.0f
#define RV_SPEED_TO_MPH   (1.0f / 42.0f)
#define RV_PHYS_SUBSTEPS  4

const char *rv_material_name(uint32_t mat) {
    switch (mat) {
        case RV_MAT_DEFAULT:  return "ASPHALT";
        case RV_MAT_MARBLE:   return "MARBLE";
        case RV_MAT_STONE:    return "STONE";
        case RV_MAT_WOOD:
        case RV_MAT_WOOD2:    return "WOOD";
        case RV_MAT_SAND:     return "SAND";
        case RV_MAT_PLASTIC:  return "PLASTIC";
        case RV_MAT_CARPET:
        case RV_MAT_CARPET2:  return "CARPET";
        case RV_MAT_DIRT1:
        case RV_MAT_DIRT2:
        case RV_MAT_DIRT3:    return "DIRT";
        case RV_MAT_ICE1:
        case RV_MAT_ICE2:
        case RV_MAT_ICE3:     return "ICE";
        case RV_MAT_CONVEYOR: return "CONVEYOR";
        case RV_MAT_GRASS:    return "GRASS";
        default:              return "ROAD";
    }
}

static void material_traction(uint32_t mat, float *grip_mul, float *drag_mul) {
    switch (mat) {
        case RV_MAT_ICE1:
        case RV_MAT_ICE2:
        case RV_MAT_ICE3:
            *grip_mul = 0.28f; *drag_mul = 0.45f; break;
        case RV_MAT_GRASS:
            *grip_mul = 0.65f; *drag_mul = 1.60f; break;
        case RV_MAT_SAND:
        case RV_MAT_DIRT1:
        case RV_MAT_DIRT2:
        case RV_MAT_DIRT3:
            *grip_mul = 0.74f; *drag_mul = 1.40f; break;
        case RV_MAT_CARPET:
        case RV_MAT_CARPET2:
            *grip_mul = 1.08f; *drag_mul = 1.18f; break;
        default:
            *grip_mul = 1.00f; *drag_mul = 1.00f; break;
    }
}

void rv_car_reset(rv_car_state_t *car, rv_vec3_t start_pos, float start_rot_turns) {
    memset(car, 0, sizeof(*car));
    car->pos           = rv_v3(start_pos.x, start_pos.y - 12.0f, start_pos.z);
    car->yaw           = start_rot_turns * RV_TWO_PI;
    car->ground_normal = rv_v3(0.0f, -1.0f, 0.0f);
    car->safe_pos      = car->pos;
    car->safe_yaw      = car->yaw;
}

static bool point_inside_ncp_edges(const rv_ncp_poly_t *p, rv_vec3_t pt, float margin) {
    int edge_count = (p->type & RV_NCP_QUAD) ? 4 : 3;
    for (int e = 1; e <= edge_count; ++e) {
        const rv_plane_t *pl = &p->planes[e];
        float sd = pl->nx * pt.x + pl->ny * pt.y + pl->nz * pt.z + pl->d;
        if (sd > margin) {
            return false;
        }
    }
    return true;
}

/* World -> Instance local (R^T * (w - pos)) matching rv_game.c rendering basis */
static rv_vec3_t world_to_inst(const rv_instance_t *it, rv_vec3_t wp) {
    float dx = wp.x - it->pos.x;
    float dy = wp.y - it->pos.y;
    float dz = wp.z - it->pos.z;
    const float *r = it->rot;
    return rv_v3(
        r[0] * dx + r[1] * dy + r[2] * dz,
        r[3] * dx + r[4] * dy + r[5] * dz,
        r[6] * dx + r[7] * dy + r[8] * dz
    );
}

/* Instance local normal -> World normal (R * ln) */
static rv_vec3_t inst_normal_to_world(const rv_instance_t *it, rv_vec3_t ln) {
    const float *r = it->rot;
    return rv_v3(
        r[0] * ln.x + r[3] * ln.y + r[6] * ln.z,
        r[1] * ln.x + r[4] * ln.y + r[7] * ln.z,
        r[2] * ln.x + r[5] * ln.y + r[8] * ln.z
    );
}

/*
 * Downward (+Y) suspension raycast against BOTH World .ncp and .fin Instance .ncp colliders.
 * Ray starts `origin` well above the wheel center and scans [min_t .. max_dist].
 * Picks the highest driveable surface (smallest y_hit) within reachable climb height so
 * wheels cleanly ride up ramps sitting over flat asphalt without snapping to overhead bridges.
 */
static bool raycast_ncp_down(const rv_ncp_t *ncp,
                             const rv_inst_colliders_t *inst_cols,
                             rv_vec3_t origin,
                             float min_t,
                             float max_dist,
                             float *out_hit_y,
                             rv_vec3_t *out_normal,
                             uint32_t *out_mat) {
    bool found = false;
    float best_y = origin.y + max_dist + 1.0f;
    rv_vec3_t best_n = rv_v3(0.0f, -1.0f, 0.0f);
    uint32_t best_mat = RV_MAT_DEFAULT;

    /* 1. World .ncp spatial lookup grid (3x3 neighborhood) */
    if (ncp && ncp->poly_count > 0 && ncp->has_grid && ncp->cells) {
        int32_t cx = (int32_t)floorf((origin.x - ncp->grid_x_start) / ncp->grid_cell_size);
        int32_t cz = (int32_t)floorf((origin.z - ncp->grid_z_start) / ncp->grid_cell_size);

        for (int32_t dz = -1; dz <= 1; ++dz) {
            int32_t iz = cz + dz;
            if (iz < 0 || iz >= ncp->grid_z_size) continue;
            for (int32_t dx = -1; dx <= 1; ++dx) {
                int32_t ix = cx + dx;
                if (ix < 0 || ix >= ncp->grid_x_size) continue;

                const rv_ncp_cell_t *cell = &ncp->cells[(size_t)iz * (size_t)ncp->grid_x_size + (size_t)ix];
                for (uint32_t k = 0; k < cell->count; ++k) {
                    const rv_ncp_poly_t *p = &ncp->polys[cell->indices[k]];
                    if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;
                    /* Driveable floor/ramp/bank faces upward (-Y in Re-Volt, up to ~72 deg) */
                    if (p->planes[0].ny > -0.30f) continue;
                    if (origin.x < p->bbox[0] - 8.0f || origin.x > p->bbox[1] + 8.0f) continue;
                    if (origin.z < p->bbox[4] - 8.0f || origin.z > p->bbox[5] + 8.0f) continue;

                    float ny = p->planes[0].ny;
                    float y_hit = -(p->planes[0].nx * origin.x + p->planes[0].nz * origin.z + p->planes[0].d) / ny;
                    float dist = y_hit - origin.y;
                    if (dist < min_t || dist > max_dist) continue;

                    rv_vec3_t hit_pt = rv_v3(origin.x, y_hit, origin.z);
                    if (!point_inside_ncp_edges(p, hit_pt, 5.0f)) continue;

                    if (!found || y_hit < best_y) {
                        found    = true;
                        best_y   = y_hit;
                        best_n   = rv_v3(p->planes[0].nx, p->planes[0].ny, p->planes[0].nz);
                        best_mat = p->material;
                    }
                }
            }
        }
    }

    /* 2. .fin Track Instance .ncp colliders (ramps, parked cars, skateparks, decks) */
    if (inst_cols && inst_cols->fin && inst_cols->ncps) {
        const rv_fin_t *fin = inst_cols->fin;
        for (int32_t i = 0; i < fin->count; ++i) {
            const rv_instance_t *it = &fin->items[i];
            if (it->ncp_idx < 0 || it->ncp_idx >= inst_cols->ncp_count) continue;
            const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];
            if (incp->poly_count == 0) continue;

            float rad = incp->bound_radius + 36.0f;
            float ddx = origin.x - it->pos.x;
            float ddz = origin.z - it->pos.z;
            if (ddx * ddx + ddz * ddz > rad * rad) continue;
            float ddy = origin.y - it->pos.y;
            if (fabsf(ddy) > rad + max_dist) continue;

            rv_vec3_t lo = world_to_inst(it, origin);
            rv_vec3_t ld = rv_v3(it->rot[1], it->rot[4], it->rot[7]);

            for (uint16_t k = 0; k < incp->poly_count; ++k) {
                const rv_ncp_poly_t *p = &incp->polys[k];
                if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;

                rv_vec3_t ln = rv_v3(p->planes[0].nx, p->planes[0].ny, p->planes[0].nz);
                rv_vec3_t wn = inst_normal_to_world(it, ln);
                if (wn.y > -0.30f) continue;

                float sd = ln.x * lo.x + ln.y * lo.y + ln.z * lo.z + p->planes[0].d;
                float t = -sd / wn.y;
                if (t < min_t || t > max_dist) continue;

                rv_vec3_t hit_local = rv_v3(lo.x + ld.x * t, lo.y + ld.y * t, lo.z + ld.z * t);
                if (hit_local.x < p->bbox[0] - 8.0f || hit_local.x > p->bbox[1] + 8.0f) continue;
                if (hit_local.y < p->bbox[2] - 8.0f || hit_local.y > p->bbox[3] + 8.0f) continue;
                if (hit_local.z < p->bbox[4] - 8.0f || hit_local.z > p->bbox[5] + 8.0f) continue;
                if (!point_inside_ncp_edges(p, hit_local, 5.0f)) continue;

                float y_hit = origin.y + t;
                if (!found || y_hit < best_y) {
                    found    = true;
                    best_y   = y_hit;
                    best_n   = wn;
                    best_mat = p->material;
                }
            }
        }
    }

    if (found) {
        *out_hit_y  = best_y;
        *out_normal = best_n;
        *out_mat    = best_mat;
    }
    return found;
}

static void push_car_from_plane(rv_car_state_t *car, rv_vec3_t n, float pen, bool is_driveable_slope) {
    if (is_driveable_slope) {
        /* Pure vertical climb onto driveable ramp/slope (ZERO backward horizontal push!) */
        float inv_ny = 1.0f / RV_MAX(-n.y, 0.35f);
        float lift = RV_MIN(pen * inv_ny, 24.0f);
        car->pos.y -= lift;

        /* Redirect incoming velocity smoothly onto the ramp plane while PRESERVING speed! */
        float vn = car->vel.x * n.x + car->vel.y * n.y + car->vel.z * n.z;
        if (vn < 0.0f) {
            float spd_before = rv_v3_len(car->vel);
            car->vel.x -= vn * n.x;
            car->vel.y -= vn * n.y;
            car->vel.z -= vn * n.z;
            float spd_after = rv_v3_len(car->vel);
            if (spd_after > 10.0f && spd_before > spd_after) {
                /* Retain 98% of entry momentum up the ramp for smooth Re-Volt jumps */
                float scale = (spd_before * 0.98f) / spd_after;
                car->vel.x *= scale;
                car->vel.y *= scale;
                car->vel.z *= scale;
            }
        }
        return;
    }

    car->pos.x += n.x * pen;
    car->pos.y += n.y * pen;
    car->pos.z += n.z * pen;

    float vn = car->vel.x * n.x + car->vel.y * n.y + car->vel.z * n.z;
    if (vn < 0.0f) {
        float imp = -vn;
        if (imp > car->collision_impulse) {
            car->collision_impulse = imp;
        }
        float restitution = 0.20f;
        car->vel.x -= (1.0f + restitution) * vn * n.x;
        car->vel.y -= (1.0f + restitution) * vn * n.y;
        car->vel.z -= (1.0f + restitution) * vn * n.z;
        car->vel.x *= 0.96f;
        car->vel.z *= 0.96f;
    }
}

static void resolve_sphere_vs_world(rv_car_state_t *car,
                                    const rv_ncp_t *ncp,
                                    rv_vec3_t probe_off,
                                    float radius) {
    if (!ncp || !ncp->has_grid || !ncp->cells) return;

    rv_vec3_t pt = rv_v3_add(car->pos, probe_off);
    int32_t cx = (int32_t)floorf((pt.x - ncp->grid_x_start) / ncp->grid_cell_size);
    int32_t cz = (int32_t)floorf((pt.z - ncp->grid_z_start) / ncp->grid_cell_size);

    for (int32_t dz = -1; dz <= 1; ++dz) {
        int32_t iz = cz + dz;
        if (iz < 0 || iz >= ncp->grid_z_size) continue;
        for (int32_t dx = -1; dx <= 1; ++dx) {
            int32_t ix = cx + dx;
            if (ix < 0 || ix >= ncp->grid_x_size) continue;

            const rv_ncp_cell_t *cell = &ncp->cells[(size_t)iz * (size_t)ncp->grid_x_size + (size_t)ix];
            for (uint32_t k = 0; k < cell->count; ++k) {
                const rv_ncp_poly_t *p = &ncp->polys[cell->indices[k]];
                if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;

                const rv_plane_t *fp = &p->planes[0];
                pt = rv_v3_add(car->pos, probe_off);
                if (pt.x + radius < p->bbox[0] || pt.x - radius > p->bbox[1]) continue;
                if (pt.y + radius < p->bbox[2] || pt.y - radius > p->bbox[3]) continue;
                if (pt.z + radius < p->bbox[4] || pt.z - radius > p->bbox[5]) continue;

                float sd = fp->nx * pt.x + fp->ny * pt.y + fp->nz * pt.z + fp->d;
                /* Strict front-side window prevents thin double-sided ramps/undersides from pulling car through */
                float min_sd = (fp->ny > 0.35f) ? 0.0f : (-radius * 0.45f);
                if (sd >= radius || sd < min_sd) continue;

                rv_vec3_t proj = rv_v3(
                    pt.x - fp->nx * sd,
                    pt.y - fp->ny * sd,
                    pt.z - fp->nz * sd
                );
                if (!point_inside_ncp_edges(p, proj, radius * 0.40f)) continue;

                bool driveable_slope = (fp->ny <= -0.35f);
                push_car_from_plane(car, rv_v3(fp->nx, fp->ny, fp->nz), radius - sd, driveable_slope);
            }
        }
    }
}

static void resolve_sphere_vs_instances(rv_car_state_t *car,
                                        const rv_inst_colliders_t *inst_cols,
                                        rv_vec3_t probe_off,
                                        float radius) {
    if (!inst_cols || !inst_cols->fin || !inst_cols->ncps) return;
    const rv_fin_t *fin = inst_cols->fin;

    for (int32_t i = 0; i < fin->count; ++i) {
        const rv_instance_t *it = &fin->items[i];
        if (it->ncp_idx < 0 || it->ncp_idx >= inst_cols->ncp_count) continue;
        const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];
        if (incp->poly_count == 0) continue;

        rv_vec3_t pt = rv_v3_add(car->pos, probe_off);
        float rad = incp->bound_radius + radius + 24.0f;
        float ddx = pt.x - it->pos.x;
        float ddy = pt.y - it->pos.y;
        float ddz = pt.z - it->pos.z;
        if (ddx * ddx + ddy * ddy + ddz * ddz > rad * rad) continue;

        rv_vec3_t lp = world_to_inst(it, pt);
        if (lp.x + radius < incp->total_bbox[0] || lp.x - radius > incp->total_bbox[1]) continue;
        if (lp.y + radius < incp->total_bbox[2] || lp.y - radius > incp->total_bbox[3]) continue;
        if (lp.z + radius < incp->total_bbox[4] || lp.z - radius > incp->total_bbox[5]) continue;

        for (uint16_t k = 0; k < incp->poly_count; ++k) {
            const rv_ncp_poly_t *p = &incp->polys[k];
            if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;

            rv_vec3_t ln = rv_v3(p->planes[0].nx, p->planes[0].ny, p->planes[0].nz);
            rv_vec3_t wn = inst_normal_to_world(it, ln);

            pt = rv_v3_add(car->pos, probe_off);
            lp = world_to_inst(it, pt);
            if (lp.x + radius < p->bbox[0] || lp.x - radius > p->bbox[1]) continue;
            if (lp.y + radius < p->bbox[2] || lp.y - radius > p->bbox[3]) continue;
            if (lp.z + radius < p->bbox[4] || lp.z - radius > p->bbox[5]) continue;

            float sd = ln.x * lp.x + ln.y * lp.y + ln.z * lp.z + p->planes[0].d;
            /*
             * Critical for thin wooden ramps (e.g. RAMP3 is 27.6u thick):
             * - Undersides/ceilings (wn.y > 0.35f) only collide if probe center is strictly
             *   on the underside (sd >= 0.0f), never pulling a car down from the top face!
             * - Top ramp faces (wn.y <= -0.35f) smoothly lift the chassis onto the ramp!
             */
            float min_sd = (wn.y > 0.35f) ? 0.0f : (-radius * 0.45f);
            if (sd >= radius || sd < min_sd) continue;

            rv_vec3_t proj = rv_v3(
                lp.x - ln.x * sd,
                lp.y - ln.y * sd,
                lp.z - ln.z * sd
            );
            if (!point_inside_ncp_edges(p, proj, radius * 0.40f)) continue;

            bool driveable_slope = (wn.y <= -0.35f);
            push_car_from_plane(car, wn, radius - sd, driveable_slope);
        }
    }
}

static void resolve_all_hull_collisions(rv_car_state_t *car,
                                        const rv_car_params_t *params,
                                        const rv_ncp_t *ncp,
                                        const rv_inst_colliders_t *inst_cols) {
    rv_mat4_t bm;
    rv_car_build_body_matrix(car, &bm);
    rv_vec3_t b_right = rv_v3(bm.m[0][0], bm.m[1][0], bm.m[2][0]);
    rv_vec3_t b_down  = rv_v3(bm.m[0][1], bm.m[1][1], bm.m[2][1]);
    rv_vec3_t b_fwd   = rv_v3(bm.m[0][2], bm.m[1][2], bm.m[2][2]);

    /* Derive per-car hull dimensions from wheel layout so each car has accurate clearance & footprint */
    float half_w = 15.0f;
    float half_l = 28.0f;
    float avg_ride_h = 0.0f;
    for (int w = 0; w < 4; ++w) {
        const rv_wheel_param_t *wp = &params->wheels[w];
        float wx = fabsf(wp->offset1.x + wp->offset2.x);
        float wz = fabsf(wp->offset1.z + wp->offset2.z);
        float wr = (wp->radius > 2.0f) ? wp->radius : 10.0f;
        if (wx > half_w) half_w = wx;
        if (wz > half_l) half_l = wz;
        avg_ride_h += wp->offset1.y + wr;
    }
    avg_ride_h *= 0.25f;
    half_w = RV_CLAMP(half_w + 2.0f, 12.0f, 32.0f);
    half_l = RV_CLAMP(half_l + 8.0f, 22.0f, 48.0f);

    /* Position hull spheres ~3.5u above flat resting road so wheels handle flat ground
     * while the bumper/hull catches ramps, curbs, walls, and hard landings immediately! */
    const float rad_center = 14.0f;
    const float rad_corner = 11.0f;
    float y_center = avg_ride_h - rad_center - 3.5f;
    float y_corner = avg_ride_h - rad_corner - 3.0f;

    float ox[5] = { 0.0f, -half_w, half_w, -half_w, half_w };
    float oy[5] = { y_center, y_corner, y_corner, y_corner, y_corner };
    float oz[5] = { 0.0f, half_l, half_l, -half_l, -half_l };
    float rr[5] = { rad_center, rad_corner, rad_corner, rad_corner, rad_corner };

    for (int iter = 0; iter < 2; ++iter) {
        for (int s = 0; s < 5; ++s) {
            rv_vec3_t off = rv_v3(
                b_right.x * ox[s] + b_down.x * oy[s] + b_fwd.x * oz[s],
                b_right.y * ox[s] + b_down.y * oy[s] + b_fwd.y * oz[s],
                b_right.z * ox[s] + b_down.z * oy[s] + b_fwd.z * oz[s]
            );
            resolve_sphere_vs_world(car, ncp, off, rr[s]);
            resolve_sphere_vs_instances(car, inst_cols, off, rr[s]);
        }
    }
}

static void car_substep(rv_car_state_t *car,
                        const rv_car_params_t *params,
                        const rv_ncp_t *ncp,
                        const rv_inst_colliders_t *inst_cols,
                        const rv_car_input_t *in,
                        float dt) {
    /* Extract per-car physical characteristics from parameters.txt */
    float mass = RV_CLAMP(params->mass, 0.70f, 4.50f);
    float max_fwd_speed = RV_CLAMP(params->top_speed * 42.0f, 800.0f, 2500.0f);
    float max_rev_speed = max_fwd_speed * 0.38f;
    float acc_stat      = (params->acc > 0.5f) ? params->acc : 5.5f;
    float downforce     = RV_CLAMP(params->downforce_mod, 0.5f, 5.0f);
    float steer_mod     = RV_CLAMP(params->steer_mod, 0.15f, 1.0f);

    float avg_sfric = 0.0f, avg_kfric = 0.0f;
    float avg_stiff = 0.0f, avg_damp  = 0.0f;
    int   powered_total = 0;
    float front_steer_ratio = 0.0f;
    for (int w = 0; w < 4; ++w) {
        const rv_wheel_param_t *wp = &params->wheels[w];
        avg_sfric += (wp->static_friction > 0.1f)  ? wp->static_friction  : 1.60f;
        avg_kfric += (wp->kinetic_friction > 0.1f) ? wp->kinetic_friction : 1.45f;
        avg_stiff += (params->spring_stiffness[w] > 50.0f) ? params->spring_stiffness[w] : 500.0f;
        avg_damp  += (params->spring_damping[w] > 1.0f)    ? params->spring_damping[w]   : 10.0f;
        if (wp->is_powered) powered_total++;
        if (wp->is_turnable && fabsf(wp->steer_ratio) > front_steer_ratio) {
            front_steer_ratio = fabsf(wp->steer_ratio);
        }
    }
    avg_sfric *= 0.25f;
    avg_kfric *= 0.25f;
    avg_stiff *= 0.25f;
    avg_damp  *= 0.25f;
    if (front_steer_ratio < 0.05f) front_steer_ratio = 0.40f;

    float grip_norm  = RV_CLAMP(avg_sfric / 1.60f, 0.65f, 1.45f);
    float drift_norm = RV_CLAMP(avg_kfric / 1.45f, 0.55f, 1.45f);

    /* Horizontal heading basis & 3D body basis (incorporating current pitch/roll) */
    float sy = sinf(car->yaw);
    float cy = cosf(car->yaw);
    rv_vec3_t fwd   = rv_v3(sy, 0.0f, cy);
    rv_vec3_t right = rv_v3(cy, 0.0f, -sy);

    rv_mat4_t bm;
    rv_car_build_body_matrix(car, &bm);
    rv_vec3_t b_right = rv_v3(bm.m[0][0], bm.m[1][0], bm.m[2][0]);
    rv_vec3_t b_down  = rv_v3(bm.m[0][1], bm.m[1][1], bm.m[2][1]);
    rv_vec3_t b_fwd   = rv_v3(bm.m[0][2], bm.m[1][2], bm.m[2][2]);

    /* Per-car steering angle & response */
    float max_steer_rad = RV_CLAMP(0.38f + front_steer_ratio * 0.42f, 0.42f, 0.68f);
    float target_steer  = in->steer * max_steer_rad;
    float steer_rate    = RV_CLAMP(params->steer_rate * 3.0f, 5.0f, 16.0f);
    car->steer_angle   += (target_steer - car->steer_angle) * RV_CLAMP(steer_rate * dt, 0.0f, 1.0f);

    /* 4-wheel suspension ground probes in 3D body space (World .ncp + .fin Instance .ncp) */
    int grounded = 0;
    int powered_grounded = 0;
    float avg_ground_y = 0.0f;
    rv_vec3_t avg_n = rv_v3(0.0f, 0.0f, 0.0f);
    uint32_t hit_mat = RV_MAT_DEFAULT;
    float wheel_hit_y[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

    for (int w = 0; w < 4; ++w) {
        const rv_wheel_param_t *wp = &params->wheels[w];
        float ox = wp->offset1.x + wp->offset2.x;
        float oy = wp->offset1.y;
        float oz = wp->offset1.z + wp->offset2.z;
        float rad = (wp->radius > 2.0f) ? wp->radius : 10.0f;
        float max_travel = RV_CLAMP((wp->max_pos > 2.0f) ? wp->max_pos : 8.0f, 3.0f, 24.0f);

        /* Wheel attachment point in 3D world space using pitched/rolled body */
        rv_vec3_t w_pos = rv_v3(
            car->pos.x + b_right.x * ox + b_down.x * oy + b_fwd.x * oz,
            car->pos.y + b_right.y * ox + b_down.y * oy + b_fwd.y * oz,
            car->pos.z + b_right.z * ox + b_down.z * oy + b_fwd.z * oz
        );
        /* Start ray 36u vertically above wheel center to climb steep ramps cleanly */
        const float ray_up = 36.0f;
        rv_vec3_t w_origin = rv_v3(w_pos.x, w_pos.y - ray_up, w_pos.z);
        float max_dist = ray_up + rad + max_travel + 18.0f;

        float hy = 0.0f;
        rv_vec3_t hn;
        uint32_t hmat = RV_MAT_DEFAULT;
        if (raycast_ncp_down(ncp, inst_cols, w_origin, -6.0f, max_dist, &hy, &hn, &hmat)) {
            /* Account for body tilt contribution to this wheel's Y offset */
            float tilt_dy = b_right.y * ox + b_down.y * oy + b_fwd.y * oz;
            float target_chassis_y = hy - (tilt_dy + rad);
            float comp = car->pos.y - target_chassis_y;
            car->wheel_grounded[w] = true;
            car->wheel_comp[w]     = RV_CLAMP(comp + max_travel * 0.45f, 0.0f, max_travel);
            wheel_hit_y[w]         = hy;
            avg_ground_y          += target_chassis_y;
            avg_n                  = rv_v3_add(avg_n, hn);
            hit_mat                = hmat;
            grounded++;
            if (wp->is_powered) powered_grounded++;
        } else {
            car->wheel_grounded[w] = false;
            car->wheel_comp[w]     = 0.0f;
        }
    }

    car->grounded_count = grounded;

    float grip_mul = 1.0f;
    float drag_mul = 1.0f;
    float v_norm   = 0.0f;
    bool  has_slope = false;
    rv_vec3_t t_fwd   = fwd;
    rv_vec3_t t_right = right;
    rv_vec3_t surf_n  = rv_v3(0.0f, -1.0f, 0.0f);

    if (grounded > 0) {
        car->surface_material = hit_mat;
        material_traction(hit_mat, &grip_mul, &drag_mul);
        avg_n = rv_v3_norm(avg_n);
        /* Fast normal adaptation so entering a ramp immediately builds upward slope velocity */
        car->ground_normal = rv_v3_norm(rv_v3_lerp(car->ground_normal, avg_n, RV_CLAMP(22.0f * dt, 0.0f, 1.0f)));
        car->air_timer = 0.0f;
        has_slope = true;

        /* Exact orthonormal 3D surface basis (t_fwd, t_right, surf_n):
         * dot(surf_n, t_fwd) == 0 so suspension spring forces NEVER leak into forward speed! */
        surf_n  = car->ground_normal;
        t_fwd   = rv_v3_norm(rv_v3_sub(fwd,   rv_v3_scale(surf_n, rv_v3_dot(fwd,   surf_n))));
        t_right = rv_v3_norm(rv_v3_cross(surf_n, t_fwd));
        if (rv_v3_dot(t_right, right) < 0.0f) {
            t_right = rv_v3_scale(t_right, -1.0f);
        }

        /* Per-car spring-damper suspension strictly along surface normal */
        float spring_k = RV_CLAMP((avg_stiff / mass) * 0.24f, 65.0f, 165.0f);
        float damp_k   = RV_CLAMP((avg_damp  / mass) * 1.60f, 10.0f, 22.0f);
        float target_y = avg_ground_y / (float)grounded;
        float err_n    = (car->pos.y - target_y) * (-surf_n.y); /* >0 when car is below target -> push along +surf_n */
        float cur_vn   = rv_v3_dot(car->vel, surf_n);
        v_norm = cur_vn * expf(-damp_k * dt) + err_n * spring_k * dt;
        v_norm = RV_CLAMP(v_norm, -180.0f, 180.0f);

        /* Firm bottom-out stop when entering steep ramps or landing big jumps */
        if (car->pos.y > target_y + 3.0f) {
            car->pos.y = target_y + 3.0f;
            if (v_norm < 0.0f) v_norm = 0.0f;
        }
        if (car->pos.y < target_y - 2.0f && v_norm > 0.0f) {
            v_norm = 0.0f;
        }

        if (grounded >= 3 && hit_mat != RV_MAT_ICE1) {
            car->safe_pos = car->pos;
            car->safe_yaw = car->yaw;
        }
    } else {
        /* Airborne parabolic arc + slight aerodynamic downforce */
        float horiz_spd = sqrtf(car->vel.x * car->vel.x + car->vel.z * car->vel.z);
        float aero_down = downforce * 32.0f * RV_CLAMP(horiz_spd / max_fwd_speed, 0.0f, 1.2f);
        car->vel.y += (RV_GRAVITY + aero_down) * dt;
        car->air_timer += dt;
        car->ground_normal = rv_v3_norm(rv_v3_lerp(car->ground_normal, rv_v3(0.0f, -1.0f, 0.0f), 2.5f * dt));
    }

    /* Decompose velocity into 3D slope forward & lateral components (or horizontal if airborne) */
    float v_fwd = has_slope ? rv_v3_dot(car->vel, t_fwd)   : (car->vel.x * fwd.x   + car->vel.z * fwd.z);
    float v_lat = has_slope ? rv_v3_dot(car->vel, t_right) : (car->vel.x * right.x + car->vel.z * right.z);

    if (grounded > 0) {
        float speed_ratio = RV_CLAMP(fabsf(v_fwd) / max_fwd_speed, 0.0f, 1.2f);
        float aero_grip   = 1.0f + downforce * 0.06f * speed_ratio * speed_ratio;

        /* 2WD vs 4WD traction: 4WD keeps fuller climb grip on bumps/creases without stalling 2WD */
        float raw_ratio = (powered_total > 0)
            ? ((float)powered_grounded / (float)powered_total)
            : ((float)grounded * 0.25f);
        float drive_ratio = 0.65f + 0.35f * RV_CLAMP(raw_ratio, 0.0f, 1.0f);

        /* Per-car launch & acceleration curve driven by Acc, EngineRate, Mass & Grip */
        float mass_accel_mul = 1.32f / (0.62f + 0.45f * mass);
        float eng_rate_mul   = RV_CLAMP(0.84f + params->engine_rate * 0.032f, 0.85f, 1.32f);
        float base_accel     = (640.0f + acc_stat * 245.0f) * mass_accel_mul * eng_rate_mul * drive_ratio;

        if (in->throttle > 0.01f) {
            float signed_ratio = RV_CLAMP(v_fwd / max_fwd_speed, -0.5f, 1.08f);
            /* Strong launch punch at low speed, reaches authentic TopSpeed smoothly */
            float torque_curve = (signed_ratio < 0.0f) ? 1.35f : RV_MAX(1.30f - 0.72f * signed_ratio, 0.12f);
            float launch_grip  = RV_CLAMP(0.75f + 0.25f * grip_norm, 0.70f, 1.15f);
            v_fwd += in->throttle * base_accel * torque_curve * grip_mul * launch_grip * dt;
            if (v_fwd > max_fwd_speed) {
                /* Soft rev limiter at car's authentic TopSpeed (downhills can slightly exceed it) */
                v_fwd -= (v_fwd - max_fwd_speed) * RV_CLAMP(4.0f * dt, 0.0f, 1.0f);
            }
        }

        if (in->brake > 0.01f) {
            if (v_fwd > 35.0f) {
                /* Per-car braking: scales with tire friction, downforce & inverse mass */
                float brake_decel = (1650.0f + 800.0f * grip_norm) *
                                    (1.26f / (0.66f + 0.35f * mass)) *
                                    grip_mul * aero_grip;
                v_fwd -= in->brake * brake_decel * dt;
                if (v_fwd < 0.0f) v_fwd = 0.0f;
            } else {
                /* Reverse gear */
                v_fwd -= in->brake * base_accel * 0.68f * grip_mul * dt;
            }
        }

        /* Mass-dependent RC slope gravity:
         * Heavy cars noticeably lose more speed climbing ramps & roll backward if coasting,
         * while RC high torque-to-weight still climbs 35-50 deg ramps/dirt banks and launches! */
        float slope_grav_fwd = 680.0f * t_fwd.y * (0.65f + 0.35f * mass);
        float slope_grav_lat = 520.0f * t_right.y;
        v_fwd += slope_grav_fwd * dt;
        v_lat += slope_grav_lat * dt;

        if (in->handbrake) {
            float hb_drag = 3.6f * drift_norm * grip_mul;
            v_fwd *= expf(-hb_drag * dt);
            grip_mul *= 0.34f;
        }

        /* Rolling resistance + aerodynamic drag calibrated to let each car hit its TopSpeed */
        float roll_drag = (0.30f + 0.22f * speed_ratio * speed_ratio) * drag_mul;
        v_fwd *= expf(-roll_drag * dt);
        v_fwd = RV_CLAMP(v_fwd, -max_rev_speed, max_fwd_speed * 1.12f);

        /* Lateral tire grip: high StaticFriction cars corner on rails; lower KineticFriction slides */
        float lat_base = in->handbrake ? (2.1f * drift_norm) : (7.8f * grip_norm * aero_grip);
        float lat_damp = lat_base * grip_mul;
        v_lat *= expf(-lat_damp * dt);

        /* Steering yaw response shaped by SteerMod & forward speed */
        float speed_factor = RV_CLAMP(fabsf(v_fwd) / 240.0f, 0.0f, 1.0f);
        float high_spd_damp = 1.0f / (1.0f + fabsf(v_fwd) * (0.00038f + (1.0f - steer_mod) * 0.00035f));
        float dir_sign = (v_fwd >= -5.0f) ? 1.0f : -1.0f;
        float turn_grip = RV_CLAMP(grip_mul * (0.85f + 0.15f * grip_norm), 0.35f, 1.25f);
        float turn_rate = car->steer_angle * 4.5f * speed_factor * high_spd_damp * turn_grip * dir_sign;
        car->yaw += turn_rate * dt;
        car->ang_vel_y = turn_rate;
    } else {
        /* Air drag & subtle mid-air yaw control */
        v_fwd *= expf(-0.18f * dt);
        v_lat *= expf(-0.22f * dt);
        car->yaw += car->steer_angle * 0.45f * dt;
    }

    /* Recompute heading & orthonormal slope basis after yaw update */
    sy = sinf(car->yaw);
    cy = cosf(car->yaw);
    fwd   = rv_v3(sy, 0.0f, cy);
    right = rv_v3(cy, 0.0f, -sy);

    if (has_slope) {
        t_fwd   = rv_v3_norm(rv_v3_sub(fwd, rv_v3_scale(surf_n, rv_v3_dot(fwd, surf_n))));
        t_right = rv_v3_norm(rv_v3_cross(surf_n, t_fwd));
        if (rv_v3_dot(t_right, right) < 0.0f) {
            t_right = rv_v3_scale(t_right, -1.0f);
        }

        car->vel.x = t_fwd.x * v_fwd + t_right.x * v_lat + surf_n.x * v_norm;
        car->vel.y = t_fwd.y * v_fwd + t_right.y * v_lat + surf_n.y * v_norm;
        car->vel.z = t_fwd.z * v_fwd + t_right.z * v_lat + surf_n.z * v_norm;
    } else {
        car->vel.x = fwd.x * v_fwd + right.x * v_lat;
        car->vel.z = fwd.z * v_fwd + right.z * v_lat;
    }

    /* Integrate 3D position */
    car->pos.x += car->vel.x * dt;
    car->pos.y += car->vel.y * dt;
    car->pos.z += car->vel.z * dt;

    /* Resolve 5-point oriented chassis hull against world .ncp AND instance .ncp (incl. ramps!) */
    resolve_all_hull_collisions(car, params, ncp, inst_cols);

    if (car->air_timer > 3.5f || car->pos.y > car->safe_pos.y + 1800.0f) {
        rv_car_reset(car, car->safe_pos, car->safe_yaw / RV_TWO_PI);
        return;
    }

    /* Pitch & lateral terrain Roll from wheel heights, ground normal, and mid-air flight trajectory */
    float target_pitch = 0.0f;
    float corner_roll  = RV_CLAMP(-car->steer_angle * (v_fwd / max_fwd_speed) * (0.16f / RV_MAX(grip_norm, 0.7f)),
                                  -0.18f, 0.18f);
    float terrain_roll = 0.0f;
    float orient_rate  = 14.0f;

    if (grounded > 0) {
        /* Coordinate convention (+X right, +Y down, +Z forward):
         *   rot_x(+pitch): front (0,0,+1) -> y' = -sin(pitch) (UP when pitch > 0).
         *   rot_z(+roll):  right (+1,0,0) -> y' = +sin(roll)  (DOWN when roll > 0). */
        float n_fwd   = car->ground_normal.x * fwd.x   + car->ground_normal.z * fwd.z;
        float n_right = car->ground_normal.x * right.x + car->ground_normal.z * right.z;
        float n_up    = RV_MAX(-car->ground_normal.y, 0.25f);
        target_pitch  = atan2f(-n_fwd, n_up);
        terrain_roll  = atan2f(n_right, n_up);

        if (car->wheel_grounded[0] && car->wheel_grounded[1] &&
            car->wheel_grounded[2] && car->wheel_grounded[3]) {
            float front_y = 0.5f * (wheel_hit_y[0] + wheel_hit_y[1]);
            float rear_y  = 0.5f * (wheel_hit_y[2] + wheel_hit_y[3]);
            float left_y  = 0.5f * (wheel_hit_y[0] + wheel_hit_y[2]);
            float right_y = 0.5f * (wheel_hit_y[1] + wheel_hit_y[3]);
            float wb = fabsf(params->wheels[0].offset1.z - params->wheels[2].offset1.z);
            float wt = fabsf(params->wheels[1].offset1.x - params->wheels[0].offset1.x);
            if (wb < 24.0f) wb = 64.0f;
            if (wt < 14.0f) wt = 36.0f;
            target_pitch = atan2f(rear_y - front_y, wb);
            terrain_roll = atan2f(right_y - left_y, wt);
        }
        /* Subtle squat under launch acceleration & nose dive under braking */
        float pitch_dyn = (in->throttle * 0.045f) - (in->brake * (v_fwd > 60.0f ? 0.065f : 0.0f));
        target_pitch += pitch_dyn;
    } else {
        /* Airborne: nose naturally arcs with 3D jump velocity vector! */
        float horiz_spd = sqrtf(car->vel.x * car->vel.x + car->vel.z * car->vel.z);
        if (horiz_spd > 120.0f) {
            target_pitch = atan2f(-car->vel.y, horiz_spd) * 0.65f;
        }
        terrain_roll = 0.0f;
        corner_roll  = 0.0f;
        orient_rate  = 4.5f;
    }

    target_pitch = RV_CLAMP(target_pitch, -0.88f, 0.88f);
    float target_roll = RV_CLAMP(terrain_roll + corner_roll, -0.78f, 0.78f);
    car->pitch += (target_pitch - car->pitch) * RV_CLAMP(orient_rate * dt, 0.0f, 1.0f);
    car->roll  += (target_roll  - car->roll)  * RV_CLAMP(orient_rate * dt, 0.0f, 1.0f);

    float avg_rad = (params->wheels[0].radius > 2.0f) ? params->wheels[0].radius : 10.0f;
    car->wheel_spin += (v_fwd / avg_rad) * dt;
    if (car->wheel_spin > RV_TWO_PI)  car->wheel_spin -= RV_TWO_PI;
    if (car->wheel_spin < -RV_TWO_PI) car->wheel_spin += RV_TWO_PI;

    car->speed_units     = v_fwd;
    car->speed_mph       = fabsf(v_fwd) * RV_SPEED_TO_MPH;
    car->engine_rpm_norm = RV_CLAMP(fabsf(v_fwd) / max_fwd_speed + in->throttle * 0.15f, 0.0f, 1.0f);
}

void rv_car_step(rv_car_state_t *car,
                 const rv_car_params_t *params,
                 const rv_ncp_t *ncp,
                 const rv_inst_colliders_t *inst_cols,
                 const rv_car_input_t *in,
                 float dt) {
    if (!car || !params || !in) return;
    dt = RV_CLAMP(dt, 0.001f, 0.05f);

    if (in->reset_car) {
        rv_car_reset(car, car->safe_pos, car->safe_yaw / RV_TWO_PI);
        return;
    }

    car->collision_impulse = 0.0f;
    float sub_dt = dt * (1.0f / (float)RV_PHYS_SUBSTEPS);
    for (int s = 0; s < RV_PHYS_SUBSTEPS; ++s) {
        car_substep(car, params, ncp, inst_cols, in, sub_dt);
    }
}

void rv_car_build_body_matrix(const rv_car_state_t *car, rv_mat4_t *out) {
    rv_mat4_t tr, ry, rx, rz, r1, r2;
    rv_mat4_translate(&tr, car->pos.x, car->pos.y, car->pos.z);
    rv_mat4_rot_y(&ry, car->yaw);
    rv_mat4_rot_x(&rx, car->pitch);
    rv_mat4_rot_z(&rz, car->roll);
    rv_mat4_mul(&r1, &ry, &rx);
    rv_mat4_mul(&r2, &r1, &rz);
    rv_mat4_mul(out, &tr, &r2);
}

void rv_car_build_wheel_matrix(const rv_car_state_t *car,
                               const rv_car_params_t *params,
                               int wheel_idx,
                               rv_mat4_t *out) {
    rv_mat4_t body_m, local_t, steer_m, spin_m, tmp1, tmp2;
    rv_car_build_body_matrix(car, &body_m);

    const rv_wheel_param_t *wp = &params->wheels[wheel_idx];
    float ox = wp->offset1.x + wp->offset2.x;
    float oy = wp->offset1.y + wp->offset2.y - car->wheel_comp[wheel_idx] * 0.5f;
    float oz = wp->offset1.z + wp->offset2.z;

    rv_mat4_translate(&local_t, ox, oy, oz);
    float steer = wp->is_turnable ? car->steer_angle : 0.0f;
    rv_mat4_rot_y(&steer_m, steer);
    rv_mat4_rot_x(&spin_m, car->wheel_spin);

    rv_mat4_mul(&tmp1, &steer_m, &spin_m);
    rv_mat4_mul(&tmp2, &local_t, &tmp1);
    rv_mat4_mul(out, &body_m, &tmp2);
}

static bool point_blocked_by_wall(const rv_ncp_t *ncp, rv_vec3_t pt, float r) {
    if (!ncp || !ncp->has_grid || !ncp->cells) return false;
    const rv_ncp_cell_t *cell = rv_ncp_get_cell(ncp, pt.x, pt.z);
    if (!cell) return false;
    for (uint32_t k = 0; k < cell->count; ++k) {
        const rv_ncp_poly_t *p = &ncp->polys[cell->indices[k]];
        if (p->type & RV_NCP_OBJECT_ONLY) continue;
        if (pt.x + r < p->bbox[0] || pt.x - r > p->bbox[1]) continue;
        if (pt.y + r < p->bbox[2] || pt.y - r > p->bbox[3]) continue;
        if (pt.z + r < p->bbox[4] || pt.z - r > p->bbox[5]) continue;
        const rv_plane_t *fp = &p->planes[0];
        float sd = fp->nx * pt.x + fp->ny * pt.y + fp->nz * pt.z + fp->d;
        if (sd < r && sd > -r * 0.6f) {
            rv_vec3_t proj = rv_v3(pt.x - fp->nx * sd, pt.y - fp->ny * sd, pt.z - fp->nz * sd);
            if (point_inside_ncp_edges(p, proj, r * 0.5f)) {
                return true;
            }
        }
    }
    return false;
}

void rv_chase_cam_update(rv_chase_cam_t *cam,
                         const rv_car_state_t *car,
                         const rv_ncp_t *ncp,
                         const rv_inst_colliders_t *inst_cols,
                         int mode,
                         float dt) {
    (void)inst_cols;
    float sy = sinf(car->yaw);
    float cy = cosf(car->yaw);
    rv_vec3_t fwd = rv_v3(sy, 0.0f, cy);

    rv_vec3_t desired_eye;
    rv_vec3_t desired_tgt;

    if (mode == 1) {
        desired_eye = rv_v3(car->pos.x + fwd.x * 16.0f, car->pos.y - 26.0f, car->pos.z + fwd.z * 16.0f);
        desired_tgt = rv_v3(car->pos.x + fwd.x * 260.0f, car->pos.y - 14.0f, car->pos.z + fwd.z * 260.0f);
    } else if (mode == 2) {
        desired_eye = rv_v3(car->pos.x - fwd.x * 260.0f, car->pos.y - 125.0f, car->pos.z - fwd.z * 260.0f);
        desired_tgt = rv_v3(car->pos.x + fwd.x * 80.0f,  car->pos.y - 16.0f,  car->pos.z + fwd.z * 80.0f);
    } else {
        desired_eye = rv_v3(car->pos.x - fwd.x * 175.0f, car->pos.y - 72.0f, car->pos.z - fwd.z * 175.0f);
        desired_tgt = rv_v3(car->pos.x + fwd.x * 70.0f,  car->pos.y - 16.0f, car->pos.z + fwd.z * 70.0f);
    }

    /* Anti-wall camera pullback: keep chase cam inside walls/fences */
    if (mode != 1 && ncp) {
        rv_vec3_t pivot = rv_v3(car->pos.x, car->pos.y - 28.0f, car->pos.z);
        for (int step = 1; step <= 4; ++step) {
            float frac = (float)step * 0.25f;
            rv_vec3_t probe = rv_v3_lerp(pivot, desired_eye, frac);
            if (point_blocked_by_wall(ncp, probe, 18.0f)) {
                float safe_frac = RV_MAX(frac - 0.22f, 0.22f);
                desired_eye = rv_v3_lerp(pivot, desired_eye, safe_frac);
                break;
            }
        }
    }

    if (!cam->initialized) {
        cam->eye         = desired_eye;
        cam->target      = desired_tgt;
        cam->initialized = true;
    } else {
        float k_eye = RV_CLAMP(8.5f * dt, 0.0f, 1.0f);
        float k_tgt = RV_CLAMP(15.0f * dt, 0.0f, 1.0f);
        cam->eye    = rv_v3_lerp(cam->eye, desired_eye, k_eye);
        cam->target = rv_v3_lerp(cam->target, desired_tgt, k_tgt);
    }
}
