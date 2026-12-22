#include "physics/rv_physics.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

/* Re-Volt world scale calibration:
 * ~100 units ~= 1 meter (RC scale); gravity ~1850 units/s^2 in +Y (downwards). */
#define RV_GRAVITY      1850.0f
#define RV_SPEED_TO_MPH (1.0f / 42.0f)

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
            *grip_mul = 0.65f; *drag_mul = 1.65f; break;
        case RV_MAT_SAND:
        case RV_MAT_DIRT1:
        case RV_MAT_DIRT2:
        case RV_MAT_DIRT3:
            *grip_mul = 0.72f; *drag_mul = 1.45f; break;
        case RV_MAT_CARPET:
        case RV_MAT_CARPET2:
            *grip_mul = 1.10f; *drag_mul = 1.20f; break;
        default:
            *grip_mul = 1.00f; *drag_mul = 1.00f; break;
    }
}

void rv_car_reset(rv_car_state_t *car, rv_vec3_t start_pos, float start_rot_turns) {
    memset(car, 0, sizeof(*car));
    car->pos           = rv_v3(start_pos.x, start_pos.y - 10.0f, start_pos.z);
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

static bool raycast_ncp_down(const rv_ncp_t *ncp,
                             const rv_inst_colliders_t *inst_cols,
                             rv_vec3_t origin,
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
                    /* Driveable floor/ramp/mound faces upward (-Y in Re-Volt, up to ~75 deg) */
                    if (p->planes[0].ny > -0.25f) continue;
                    if (origin.x < p->bbox[0] - 8.0f || origin.x > p->bbox[1] + 8.0f) continue;
                    if (origin.z < p->bbox[4] - 8.0f || origin.z > p->bbox[5] + 8.0f) continue;

                    float ny = p->planes[0].ny;
                    float y_hit = -(p->planes[0].nx * origin.x + p->planes[0].nz * origin.z + p->planes[0].d) / ny;
                    float dist = y_hit - origin.y;
                    if (dist < -26.0f || dist > max_dist) continue;

                    rv_vec3_t hit_pt = rv_v3(origin.x, y_hit, origin.z);
                    if (!point_inside_ncp_edges(p, hit_pt, 6.0f)) continue;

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

    /* 2. .fin Track Instance .ncp colliders (ramps, parked cars, skateparks, decks!) */
    if (inst_cols && inst_cols->fin && inst_cols->ncps) {
        const rv_fin_t *fin = inst_cols->fin;
        for (int32_t i = 0; i < fin->count; ++i) {
            const rv_instance_t *it = &fin->items[i];
            if (it->ncp_idx < 0 || it->ncp_idx >= inst_cols->ncp_count) continue;
            const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];
            if (incp->poly_count == 0) continue;

            /* Fast 2D XZ broad-phase sphere reject */
            float rad = incp->bound_radius + 32.0f;
            float ddx = origin.x - it->pos.x;
            float ddz = origin.z - it->pos.z;
            if (ddx * ddx + ddz * ddz > rad * rad) continue;
            float ddy = origin.y - it->pos.y;
            if (fabsf(ddy) > rad + max_dist) continue;

            /* Transform world ray (origin, dir=(0,+1,0)) into instance local space */
            rv_vec3_t lo = world_to_inst(it, origin);
            rv_vec3_t ld = rv_v3(it->rot[1], it->rot[4], it->rot[7]);

            for (uint16_t k = 0; k < incp->poly_count; ++k) {
                const rv_ncp_poly_t *p = &incp->polys[k];
                if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;

                rv_vec3_t ln = rv_v3(p->planes[0].nx, p->planes[0].ny, p->planes[0].nz);
                rv_vec3_t wn = inst_normal_to_world(it, ln);
                /* dot(ln, ld) == wn.y because ld = R^T * (0,1,0) */
                if (wn.y > -0.25f) continue;

                float sd = ln.x * lo.x + ln.y * lo.y + ln.z * lo.z + p->planes[0].d;
                float t = -sd / wn.y;
                if (t < -26.0f || t > max_dist) continue;

                rv_vec3_t hit_local = rv_v3(lo.x + ld.x * t, lo.y + ld.y * t, lo.z + ld.z * t);
                if (hit_local.x < p->bbox[0] - 8.0f || hit_local.x > p->bbox[1] + 8.0f) continue;
                if (hit_local.y < p->bbox[2] - 8.0f || hit_local.y > p->bbox[3] + 8.0f) continue;
                if (hit_local.z < p->bbox[4] - 8.0f || hit_local.z > p->bbox[5] + 8.0f) continue;
                if (!point_inside_ncp_edges(p, hit_local, 6.0f)) continue;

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

static void push_car_from_plane(rv_car_state_t *car, rv_vec3_t n, float pen) {
    car->pos.x += n.x * pen;
    car->pos.y += n.y * pen;
    car->pos.z += n.z * pen;

    float vn = car->vel.x * n.x + car->vel.y * n.y + car->vel.z * n.z;
    if (vn < 0.0f) {
        float imp = -vn;
        if (imp > car->collision_impulse) {
            car->collision_impulse = imp;
        }
        float restitution = 0.22f;
        car->vel.x -= (1.0f + restitution) * vn * n.x;
        car->vel.y -= (1.0f + restitution) * vn * n.y;
        car->vel.z -= (1.0f + restitution) * vn * n.z;
        car->vel.x *= 0.94f;
        car->vel.z *= 0.94f;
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
                /* Walls, curbs, steep embankments & ceilings (ny > -0.60f) */
                if (p->planes[0].ny < -0.60f) continue;

                pt = rv_v3_add(car->pos, probe_off);
                if (pt.x + radius < p->bbox[0] || pt.x - radius > p->bbox[1]) continue;
                if (pt.y + radius < p->bbox[2] || pt.y - radius > p->bbox[3]) continue;
                if (pt.z + radius < p->bbox[4] || pt.z - radius > p->bbox[5]) continue;

                const rv_plane_t *fp = &p->planes[0];
                float sd = fp->nx * pt.x + fp->ny * pt.y + fp->nz * pt.z + fp->d;
                if (sd >= radius || sd < -radius * 1.4f) continue;

                rv_vec3_t proj = rv_v3(
                    pt.x - fp->nx * sd,
                    pt.y - fp->ny * sd,
                    pt.z - fp->nz * sd
                );
                if (!point_inside_ncp_edges(p, proj, radius * 0.55f)) continue;

                push_car_from_plane(car, rv_v3(fp->nx, fp->ny, fp->nz), radius - sd);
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
            /* Side walls / bumpers / vertical surfaces of props (allow driving onto ramp tops) */
            if (wn.y < -0.58f) continue;

            pt = rv_v3_add(car->pos, probe_off);
            lp = world_to_inst(it, pt);
            if (lp.x + radius < p->bbox[0] || lp.x - radius > p->bbox[1]) continue;
            if (lp.y + radius < p->bbox[2] || lp.y - radius > p->bbox[3]) continue;
            if (lp.z + radius < p->bbox[4] || lp.z - radius > p->bbox[5]) continue;

            float sd = ln.x * lp.x + ln.y * lp.y + ln.z * lp.z + p->planes[0].d;
            if (sd >= radius || sd < -radius * 1.4f) continue;

            rv_vec3_t proj = rv_v3(
                lp.x - ln.x * sd,
                lp.y - ln.y * sd,
                lp.z - ln.z * sd
            );
            if (!point_inside_ncp_edges(p, proj, radius * 0.55f)) continue;

            push_car_from_plane(car, wn, radius - sd);
        }
    }
}

static void resolve_all_walls(rv_car_state_t *car,
                              const rv_ncp_t *ncp,
                              const rv_inst_colliders_t *inst_cols) {
    float sy = sinf(car->yaw);
    float cy = cosf(car->yaw);
    rv_vec3_t fwd   = rv_v3(sy, 0.0f, cy);
    rv_vec3_t right = rv_v3(cy, 0.0f, -sy);

    /* 5-point chassis hull: center + 4 oriented corners (FL, FR, BL, BR) */
    static const float OFF_X[5] = {  0.0f, -15.0f,  15.0f, -15.0f,  15.0f };
    static const float OFF_Y[5] = { -4.0f,  -4.0f,  -4.0f,  -4.0f,  -4.0f };
    static const float OFF_Z[5] = {  0.0f,  28.0f,  28.0f, -28.0f, -28.0f };
    static const float RAD[5]   = { 20.0f,  14.0f,  14.0f,  14.0f,  14.0f };

    for (int iter = 0; iter < 2; ++iter) {
        for (int s = 0; s < 5; ++s) {
            rv_vec3_t off = rv_v3(
                right.x * OFF_X[s] + fwd.x * OFF_Z[s],
                OFF_Y[s],
                right.z * OFF_X[s] + fwd.z * OFF_Z[s]
            );
            resolve_sphere_vs_world(car, ncp, off, RAD[s]);
            resolve_sphere_vs_instances(car, inst_cols, off, RAD[s]);
        }
    }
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

    /* Forward & right basis vectors in XZ plane (+Z forward at yaw=0) */
    float sy = sinf(car->yaw);
    float cy = cosf(car->yaw);
    rv_vec3_t fwd   = rv_v3(sy, 0.0f, cy);
    rv_vec3_t right = rv_v3(cy, 0.0f, -sy);

    /* Steering response */
    float target_steer = in->steer * 0.55f;
    float steer_rate   = RV_CLAMP(params->steer_rate * 2.6f, 4.0f, 14.0f);
    car->steer_angle  += (target_steer - car->steer_angle) * RV_CLAMP(steer_rate * dt, 0.0f, 1.0f);

    /* 4-wheel suspension ground probes (World .ncp + .fin Instance .ncp) */
    int grounded = 0;
    float avg_ground_y = 0.0f;
    rv_vec3_t avg_n = rv_v3(0.0f, 0.0f, 0.0f);
    uint32_t hit_mat = RV_MAT_DEFAULT;
    float wheel_hit_y[4] = {0, 0, 0, 0};

    for (int w = 0; w < 4; ++w) {
        const rv_wheel_param_t *wp = &params->wheels[w];
        float ox = wp->offset1.x + wp->offset2.x;
        float oy = wp->offset1.y;
        float oz = wp->offset1.z + wp->offset2.z;
        float rad = (wp->radius > 2.0f) ? wp->radius : 10.0f;
        float max_travel = (wp->max_pos > 2.0f) ? wp->max_pos : 8.0f;

        rv_vec3_t w_origin = rv_v3(
            car->pos.x + right.x * ox + fwd.x * oz,
            car->pos.y + oy - 14.0f,
            car->pos.z + right.z * ox + fwd.z * oz
        );

        float hy = 0.0f;
        rv_vec3_t hn;
        uint32_t hmat = RV_MAT_DEFAULT;
        if (raycast_ncp_down(ncp, inst_cols, w_origin, 14.0f + rad + max_travel + 16.0f, &hy, &hn, &hmat)) {
            float target_chassis_y = hy - (oy + rad);
            float comp = car->pos.y - target_chassis_y;
            car->wheel_grounded[w] = true;
            car->wheel_comp[w]     = RV_CLAMP(comp + max_travel * 0.5f, 0.0f, max_travel);
            wheel_hit_y[w]         = hy;
            avg_ground_y          += target_chassis_y;
            avg_n                  = rv_v3_add(avg_n, hn);
            hit_mat                = hmat;
            grounded++;
        } else {
            car->wheel_grounded[w] = false;
            car->wheel_comp[w]     = 0.0f;
        }
    }

    car->grounded_count = grounded;

    float grip_mul = 1.0f;
    float drag_mul = 1.0f;
    if (grounded > 0) {
        car->surface_material = hit_mat;
        material_traction(hit_mat, &grip_mul, &drag_mul);
        avg_n = rv_v3_norm(avg_n);
        car->ground_normal = rv_v3_norm(rv_v3_lerp(car->ground_normal, avg_n, RV_CLAMP(10.0f * dt, 0.0f, 1.0f)));
        car->air_timer = 0.0f;

        float target_y = avg_ground_y / (float)grounded;
        float err_y = target_y - car->pos.y;
        car->vel.y += err_y * 95.0f * dt;
        car->vel.y *= expf(-11.0f * dt);
        if (car->pos.y > target_y + 4.0f) {
            car->pos.y = target_y + 4.0f;
            if (car->vel.y > 0.0f) car->vel.y = 0.0f;
        }

        if (grounded >= 3 && hit_mat != RV_MAT_ICE1) {
            car->safe_pos = car->pos;
            car->safe_yaw = car->yaw;
        }
    } else {
        car->vel.y += RV_GRAVITY * dt;
        car->air_timer += dt;
        car->ground_normal = rv_v3_norm(rv_v3_lerp(car->ground_normal, rv_v3(0.0f, -1.0f, 0.0f), 2.0f * dt));
    }

    float v_fwd = car->vel.x * fwd.x + car->vel.z * fwd.z;
    float v_lat = car->vel.x * right.x + car->vel.z * right.z;

    float max_fwd_speed = RV_CLAMP(params->top_speed * 42.0f, 900.0f, 2200.0f);
    float max_rev_speed = max_fwd_speed * 0.42f;
    float accel = max_fwd_speed * 1.45f * RV_CLAMP(params->engine_rate * 0.24f, 0.7f, 1.5f);

    if (grounded > 0) {
        if (in->throttle > 0.01f) {
            float speed_ratio = RV_CLAMP(v_fwd / max_fwd_speed, 0.0f, 1.0f);
            v_fwd += in->throttle * accel * (1.15f - 0.75f * speed_ratio) * grip_mul * dt;
        }
        if (in->brake > 0.01f) {
            if (v_fwd > 40.0f) {
                v_fwd -= in->brake * accel * 1.9f * grip_mul * dt;
                if (v_fwd < 0.0f) v_fwd = 0.0f;
            } else {
                v_fwd -= in->brake * accel * 0.85f * grip_mul * dt;
            }
        }
        if (in->handbrake) {
            v_fwd *= expf(-3.8f * dt);
            grip_mul *= 0.35f;
        }

        v_fwd *= expf(-0.75f * drag_mul * dt);
        v_fwd = RV_CLAMP(v_fwd, -max_rev_speed, max_fwd_speed);

        float lat_damp = (in->handbrake ? 2.2f : 8.5f) * grip_mul;
        v_lat *= expf(-lat_damp * dt);

        float speed_factor = RV_CLAMP(fabsf(v_fwd) / 260.0f, 0.0f, 1.0f);
        float high_speed_damping = 1.0f / (1.0f + fabsf(v_fwd) * 0.00055f);
        float dir_sign = (v_fwd >= -5.0f) ? 1.0f : -1.0f;
        float turn_rate = car->steer_angle * 4.4f * speed_factor * high_speed_damping * dir_sign;
        car->yaw += turn_rate * dt;
        car->ang_vel_y = turn_rate;
    } else {
        v_fwd *= expf(-0.25f * dt);
        v_lat *= expf(-0.25f * dt);
        car->yaw += car->steer_angle * 0.6f * dt;
    }

    sy = sinf(car->yaw);
    cy = cosf(car->yaw);
    fwd   = rv_v3(sy, 0.0f, cy);
    right = rv_v3(cy, 0.0f, -sy);

    car->vel.x = fwd.x * v_fwd + right.x * v_lat;
    car->vel.z = fwd.z * v_fwd + right.z * v_lat;

    car->pos.x += car->vel.x * dt;
    car->pos.y += car->vel.y * dt;
    car->pos.z += car->vel.z * dt;

    /* Resolve 5-point chassis hull collisions against world .ncp AND instance .ncp! */
    resolve_all_walls(car, ncp, inst_cols);

    if (car->air_timer > 3.5f || car->pos.y > car->safe_pos.y + 1800.0f) {
        rv_car_reset(car, car->safe_pos, car->safe_yaw / RV_TWO_PI);
        return;
    }

    /* Pitch & lateral terrain Roll from wheel heights + cornering body roll */
    float target_pitch = 0.0f;
    float corner_roll  = RV_CLAMP(-car->steer_angle * (v_fwd / max_fwd_speed) * 0.14f, -0.16f, 0.16f);
    float terrain_roll = 0.0f;

    if (grounded > 0) {
        /* Compute terrain slope directly from smoothed ground normal as reliable baseline.
         * Coordinate convention (+X right, +Y down, +Z forward):
         *   rot_x(+pitch): front (0,0,+1) -> y' = -sin(pitch) (UP when pitch > 0).
         *   rot_z(+roll):  right (+1,0,0) -> y' = +sin(roll)  (DOWN when roll > 0). */
        float n_fwd   = car->ground_normal.x * fwd.x   + car->ground_normal.z * fwd.z;
        float n_right = car->ground_normal.x * right.x + car->ground_normal.z * right.z;
        float n_up    = RV_MAX(-car->ground_normal.y, 0.25f);
        target_pitch  = atan2f(-n_fwd, n_up);
        terrain_roll  = atan2f(n_right, n_up);
    }
    if (car->wheel_grounded[0] && car->wheel_grounded[1] &&
        car->wheel_grounded[2] && car->wheel_grounded[3]) {
        float front_y = 0.5f * (wheel_hit_y[0] + wheel_hit_y[1]);
        float rear_y  = 0.5f * (wheel_hit_y[2] + wheel_hit_y[3]);
        float left_y  = 0.5f * (wheel_hit_y[0] + wheel_hit_y[2]);
        float right_y = 0.5f * (wheel_hit_y[1] + wheel_hit_y[3]);
        target_pitch  = atan2f(rear_y - front_y, 84.0f);
        terrain_roll  = atan2f(right_y - left_y, 40.0f);
    }

    target_pitch = RV_CLAMP(target_pitch, -0.85f, 0.85f);
    float target_roll = RV_CLAMP(terrain_roll + corner_roll, -0.75f, 0.75f);
    car->pitch += (target_pitch - car->pitch) * RV_CLAMP(11.0f * dt, 0.0f, 1.0f);
    car->roll  += (target_roll  - car->roll)  * RV_CLAMP(11.0f * dt, 0.0f, 1.0f);

    float avg_rad = (params->wheels[0].radius > 2.0f) ? params->wheels[0].radius : 10.0f;
    car->wheel_spin += (v_fwd / avg_rad) * dt;
    if (car->wheel_spin > RV_TWO_PI)  car->wheel_spin -= RV_TWO_PI;
    if (car->wheel_spin < -RV_TWO_PI) car->wheel_spin += RV_TWO_PI;

    car->speed_units = v_fwd;
    car->speed_mph   = fabsf(v_fwd) * RV_SPEED_TO_MPH;
    car->engine_rpm_norm = RV_CLAMP(fabsf(v_fwd) / max_fwd_speed + in->throttle * 0.15f, 0.0f, 1.0f);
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
        if (sd < r && sd > -r * 1.5f) {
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
        float k_eye = RV_CLAMP(7.5f * dt, 0.0f, 1.0f);
        float k_tgt = RV_CLAMP(14.0f * dt, 0.0f, 1.0f);
        cam->eye    = rv_v3_lerp(cam->eye, desired_eye, k_eye);
        cam->target = rv_v3_lerp(cam->target, desired_tgt, k_tgt);
    }
}
