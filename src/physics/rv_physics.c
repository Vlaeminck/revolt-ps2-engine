#include "physics/rv_physics.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

/*
 * RE-VOLT PS2 ENGINE — True 6-DOF Rigid-Body + 4-Wheel Local-Axis Suspension Physics (v0.3)
 *
 * Coordinate convention: right-handed (+X right, +Y down, +Z forward).
 * Scale: ~100 units ~= 1 meter, Gravity = 2200 units/s^2 along +Y (authentic Re-Volt scale).
 * Internal sub-stepping: 4x per 60 Hz frame (240 Hz) — unconditionally stable for stiff
 * Stiffness=1000 springs (w_n * dt ~= 0.186 << 2.0) and zero-tunneling on thin ramps.
 */
/* Authentic Re-Volt world scale: 1 meter = 200 units, Gravity = 2200 u/s^2,
 * 1 MPH (0.44704 m/s) = 89.408 Re-Volt units/s (matches parameters.txt TopEnd directly!). */
#define RV_GRAVITY        2200.0f
#define RV_MPH_TO_UNITS   89.408f
#define RV_SPEED_TO_MPH   (1.0f / RV_MPH_TO_UNITS)
#define RV_PHYS_SUBSTEPS  4

const char *rv_material_name(uint32_t mat) {
    switch (mat) {
        case RV_MAT_DEFAULT:          return "ASPHALT";
        case RV_MAT_MARBLE:           return "MARBLE";
        case RV_MAT_STONE:            return "STONE";
        case RV_MAT_WOOD:
        case RV_MAT_WOOD2:            return "WOOD";
        case RV_MAT_SAND:             return "SAND";
        case RV_MAT_PLASTIC:          return "PLASTIC";
        case RV_MAT_CARPET:
        case RV_MAT_CARPET2:          return "CARPET";
        case RV_MAT_BOUNDARY:         return "WALL";
        case RV_MAT_GLASS:            return "GLASS";
        case RV_MAT_ICE1:
        case RV_MAT_ICE2:
        case RV_MAT_ICE3:             return "ICE";
        case RV_MAT_METAL:
        case RV_MAT_BUMPMETAL:        return "METAL";
        case RV_MAT_GRASS:            return "GRASS";
        case RV_MAT_PEBBLES:          return "PEBBLES";
        case RV_MAT_GRAVEL:           return "GRAVEL";
        case RV_MAT_CONVEYOR:
        case RV_MAT_CONVEYOR2:
        case RV_MAT_CONVEYOR_MARKET1:
        case RV_MAT_CONVEYOR_MARKET2: return "CONVEYOR";
        case RV_MAT_DIRT1:
        case RV_MAT_DIRT2:
        case RV_MAT_DIRT3:            return "DIRT";
        case RV_MAT_PAVING:           return "PAVING";
        default:                      return "ROAD";
    }
}

static void material_traction(uint32_t mat, float *grip_mul, float *drag_mul) {
    switch (mat) {
        case RV_MAT_ICE1:
        case RV_MAT_ICE2:
        case RV_MAT_ICE3:
            *grip_mul = 0.24f; *drag_mul = 0.40f; break;
        case RV_MAT_GLASS:
            *grip_mul = 0.72f; *drag_mul = 0.80f; break;
        case RV_MAT_MARBLE:
            *grip_mul = 0.88f; *drag_mul = 0.90f; break;
        case RV_MAT_GRASS:
            *grip_mul = 0.72f; *drag_mul = 1.45f; break;
        case RV_MAT_SAND:
            *grip_mul = 0.68f; *drag_mul = 1.55f; break;
        case RV_MAT_PEBBLES:
        case RV_MAT_GRAVEL:
            *grip_mul = 0.78f; *drag_mul = 1.35f; break;
        case RV_MAT_DIRT1:
        case RV_MAT_DIRT2:
        case RV_MAT_DIRT3:
            *grip_mul = 0.80f; *drag_mul = 1.28f; break;
        case RV_MAT_CARPET:
        case RV_MAT_CARPET2:
            *grip_mul = 1.08f; *drag_mul = 1.18f; break;
        case RV_MAT_WOOD:
        case RV_MAT_WOOD2:
            *grip_mul = 0.94f; *drag_mul = 1.02f; break;
        case RV_MAT_METAL:
        case RV_MAT_BUMPMETAL:
            *grip_mul = 0.90f; *drag_mul = 0.95f; break;
        default:
            *grip_mul = 1.00f; *drag_mul = 1.00f; break;
    }
}

/* Orthonormalize right-handed basis (right, down, fwd) where right = cross(down, fwd) */
static void orthonormalize_basis(rv_vec3_t *right, rv_vec3_t *down, rv_vec3_t *fwd) {
    *fwd = rv_v3_norm(*fwd);
    if (rv_v3_len_sq(*fwd) < 1e-6f) *fwd = rv_v3(0.0f, 0.0f, 1.0f);

    rv_vec3_t r = rv_v3_cross(*down, *fwd);
    if (rv_v3_len_sq(r) < 1e-6f) {
        r = rv_v3_cross(rv_v3(0.0f, 1.0f, 0.0f), *fwd);
        if (rv_v3_len_sq(r) < 1e-6f) r = rv_v3(1.0f, 0.0f, 0.0f);
    }
    *right = rv_v3_norm(r);
    *down  = rv_v3_norm(rv_v3_cross(*fwd, *right));
}

static void sync_euler_readouts(rv_car_state_t *car) {
    car->yaw   = atan2f(car->fwd.x, car->fwd.z);
    car->pitch = asinf(RV_CLAMP(-car->fwd.y, -1.0f, 1.0f));
    car->roll  = atan2f(car->right.y, car->down.y);
    car->ang_vel_y = rv_v3_dot(car->ang_vel, car->down);
}

void rv_car_reset(rv_car_state_t *car, rv_vec3_t start_pos, float start_rot_turns) {
    rv_handling_mode_t prev_mode = car->handling_mode;
    bool               prev_ai   = car->is_ai_lod;
    memset(car, 0, sizeof(*car));
    float yaw = start_rot_turns * RV_TWO_PI;
    float sy  = sinf(yaw);
    float cy  = cosf(yaw);

    car->pos           = rv_v3(start_pos.x, start_pos.y - 12.0f, start_pos.z);
    car->right         = rv_v3(cy, 0.0f, -sy);
    car->down          = rv_v3(0.0f, 1.0f, 0.0f);
    car->fwd           = rv_v3(sy, 0.0f, cy);
    car->ground_normal = rv_v3(0.0f, -1.0f, 0.0f);
    car->safe_pos      = car->pos;
    car->safe_yaw      = yaw;
    car->handling_mode = prev_mode;
    car->is_ai_lod     = prev_ai;
    sync_euler_readouts(car);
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

/* World -> Instance local: R^T * (wp - pos) */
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

/* World direction -> Instance local direction: R^T * wd */
static rv_vec3_t world_dir_to_inst(const rv_instance_t *it, rv_vec3_t wd) {
    const float *r = it->rot;
    return rv_v3(
        r[0] * wd.x + r[1] * wd.y + r[2] * wd.z,
        r[3] * wd.x + r[4] * wd.y + r[5] * wd.z,
        r[6] * wd.x + r[7] * wd.y + r[8] * wd.z
    );
}

/* Instance local normal -> World normal: R * ln */
static rv_vec3_t inst_normal_to_world(const rv_instance_t *it, rv_vec3_t ln) {
    const float *r = it->rot;
    return rv_v3(
        r[0] * ln.x + r[3] * ln.y + r[6] * ln.z,
        r[1] * ln.x + r[4] * ln.y + r[7] * ln.z,
        r[2] * ln.x + r[5] * ln.y + r[8] * ln.z
    );
}

/* Per-car broad-phase cache of nearby solid .fin instance indices (rebuilt once per frame!) */
#define RV_MAX_NEARBY_INST 16
typedef struct {
    int32_t indices[RV_MAX_NEARBY_INST];
    int     count;
} rv_nearby_insts_t;

static void build_nearby_insts(const rv_inst_colliders_t *inst_cols,
                               rv_vec3_t car_pos,
                               rv_nearby_insts_t *out) {
    out->count = 0;
    if (!inst_cols || !inst_cols->fin || !inst_cols->ncps) return;
    const rv_fin_t *fin = inst_cols->fin;
    if (inst_cols->solid_indices && inst_cols->solid_count >= 0) {
        /* Fast path: iterate ONLY solid props with valid .ncp (cuts Botanical Garden 185 -> ~12!) */
        for (int s = 0; s < inst_cols->solid_count; ++s) {
            int32_t i = inst_cols->solid_indices[s];
            const rv_instance_t *it = &fin->items[i];
            const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];
            float rad = incp->bound_radius + 220.0f;
            float ddx = car_pos.x - it->pos.x;
            float ddy = car_pos.y - it->pos.y;
            float ddz = car_pos.z - it->pos.z;
            if (ddx * ddx + ddy * ddy + ddz * ddz <= rad * rad) {
                if (out->count < RV_MAX_NEARBY_INST) {
                    out->indices[out->count++] = i;
                }
            }
        }
        return;
    }
    for (int32_t i = 0; i < fin->count; ++i) {
        const rv_instance_t *it = &fin->items[i];
        if (it->ncp_idx < 0 || it->ncp_idx >= inst_cols->ncp_count) continue;
        const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];
        if (incp->poly_count == 0) continue;
        float rad = incp->bound_radius + 220.0f;
        float ddx = car_pos.x - it->pos.x;
        float ddy = car_pos.y - it->pos.y;
        float ddz = car_pos.z - it->pos.z;
        if (ddx * ddx + ddy * ddy + ddz * ddz <= rad * rad) {
            if (out->count < RV_MAX_NEARBY_INST) {
                out->indices[out->count++] = i;
            }
        }
    }
}

/*
 * General 3D directed raycast along `dir` (typically car->down, the car's local suspension axis!).
 * Uses pre-filtered `nearby` .fin instances for O(1) skip when no solid props are near the car!
 */
static bool raycast_ncp_dir(const rv_ncp_t *ncp,
                            const rv_inst_colliders_t *inst_cols,
                            const rv_nearby_insts_t *nearby,
                            rv_vec3_t origin,
                            rv_vec3_t dir,
                            float min_t,
                            float max_dist,
                            float *out_hit_t,
                            rv_vec3_t *out_normal,
                            uint32_t *out_mat) {
    bool found = false;
    float best_t = max_dist + 1.0f;
    rv_vec3_t best_n = rv_v3(0.0f, -1.0f, 0.0f);
    uint32_t best_mat = RV_MAT_DEFAULT;

    rv_vec3_t end_pt = rv_v3_mad(origin, dir, max_dist);
    float r_xmin = RV_MIN(origin.x, end_pt.x) - 8.0f;
    float r_xmax = RV_MAX(origin.x, end_pt.x) + 8.0f;
    float r_ymin = RV_MIN(origin.y, end_pt.y) - 8.0f;
    float r_ymax = RV_MAX(origin.y, end_pt.y) + 8.0f;
    float r_zmin = RV_MIN(origin.z, end_pt.z) - 8.0f;
    float r_zmax = RV_MAX(origin.z, end_pt.z) + 8.0f;

    /* 1. World .ncp spatial lookup grid across cells touched by ray segment */
    if (ncp && ncp->poly_count > 0 && ncp->has_grid && ncp->cells) {
        int32_t cx0 = (int32_t)floorf((r_xmin - ncp->grid_x_start) / ncp->grid_cell_size) - 1;
        int32_t cx1 = (int32_t)floorf((r_xmax - ncp->grid_x_start) / ncp->grid_cell_size) + 1;
        int32_t cz0 = (int32_t)floorf((r_zmin - ncp->grid_z_start) / ncp->grid_cell_size) - 1;
        int32_t cz1 = (int32_t)floorf((r_zmax - ncp->grid_z_start) / ncp->grid_cell_size) + 1;
        if (cx0 < 0) cx0 = 0;
        if (cz0 < 0) cz0 = 0;
        if (cx1 >= ncp->grid_x_size) cx1 = ncp->grid_x_size - 1;
        if (cz1 >= ncp->grid_z_size) cz1 = ncp->grid_z_size - 1;

        for (int32_t iz = cz0; iz <= cz1; ++iz) {
            for (int32_t ix = cx0; ix <= cx1; ++ix) {
                const rv_ncp_cell_t *cell = &ncp->cells[(size_t)iz * (size_t)ncp->grid_x_size + (size_t)ix];
                for (uint32_t k = 0; k < cell->count; ++k) {
                    const rv_ncp_poly_t *p = &ncp->polys[cell->indices[k]];
                    if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;

                    const rv_plane_t *fp = &p->planes[0];
                    /* Accept any surface facing the car's belly (works up to 77 deg inside curved pipes!) */
                    float denom = fp->nx * dir.x + fp->ny * dir.y + fp->nz * dir.z;
                    if (denom > -0.22f) continue;

                    if (r_xmax < p->bbox[0] || r_xmin > p->bbox[1]) continue;
                    if (r_ymax < p->bbox[2] || r_ymin > p->bbox[3]) continue;
                    if (r_zmax < p->bbox[4] || r_zmin > p->bbox[5]) continue;

                    float sd = fp->nx * origin.x + fp->ny * origin.y + fp->nz * origin.z + fp->d;
                    float t = -sd / denom;
                    if (t < min_t || t > max_dist) continue;
                    if (found && t >= best_t) continue;

                    rv_vec3_t hit_pt = rv_v3_mad(origin, dir, t);
                    if (hit_pt.x < p->bbox[0] - 6.0f || hit_pt.x > p->bbox[1] + 6.0f) continue;
                    if (hit_pt.y < p->bbox[2] - 6.0f || hit_pt.y > p->bbox[3] + 6.0f) continue;
                    if (hit_pt.z < p->bbox[4] - 6.0f || hit_pt.z > p->bbox[5] + 6.0f) continue;
                    if (!point_inside_ncp_edges(p, hit_pt, 5.0f)) continue;

                    found    = true;
                    best_t   = t;
                    best_n   = rv_v3(fp->nx, fp->ny, fp->nz);
                    best_mat = p->material;
                }
            }
        }
    }

    /* 2. .fin Track Instance .ncp colliders (broad-phase filtered: 0 loop when no nearby props!) */
    if (inst_cols && inst_cols->fin && inst_cols->ncps && nearby && nearby->count > 0) {
        const rv_fin_t *fin = inst_cols->fin;
        rv_vec3_t mid = rv_v3_mad(origin, dir, max_dist * 0.5f);
        float half_ray = max_dist * 0.5f + 24.0f;

        for (int ni = 0; ni < nearby->count; ++ni) {
            const rv_instance_t *it = &fin->items[nearby->indices[ni]];
            const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];

            float rad = incp->bound_radius + half_ray;
            float ddx = mid.x - it->pos.x;
            float ddy = mid.y - it->pos.y;
            float ddz = mid.z - it->pos.z;
            if (ddx * ddx + ddy * ddy + ddz * ddz > rad * rad) continue;

            rv_vec3_t lo = world_to_inst(it, origin);
            rv_vec3_t ld = world_dir_to_inst(it, dir);

            for (uint16_t k = 0; k < incp->poly_count; ++k) {
                const rv_ncp_poly_t *p = &incp->polys[k];
                if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;

                rv_vec3_t ln = rv_v3(p->planes[0].nx, p->planes[0].ny, p->planes[0].nz);
                float denom = rv_v3_dot(ln, ld);
                if (denom > -0.22f) continue;

                float sd = rv_v3_dot(ln, lo) + p->planes[0].d;
                float t = -sd / denom;
                if (t < min_t || t > max_dist) continue;
                if (found && t >= best_t) continue;

                rv_vec3_t hit_local = rv_v3_mad(lo, ld, t);
                if (hit_local.x < p->bbox[0] - 6.0f || hit_local.x > p->bbox[1] + 6.0f) continue;
                if (hit_local.y < p->bbox[2] - 6.0f || hit_local.y > p->bbox[3] + 6.0f) continue;
                if (hit_local.z < p->bbox[4] - 6.0f || hit_local.z > p->bbox[5] + 6.0f) continue;
                if (!point_inside_ncp_edges(p, hit_local, 5.0f)) continue;

                found    = true;
                best_t   = t;
                best_n   = inst_normal_to_world(it, ln);
                best_mat = p->material;
            }
        }
    }

    if (found) {
        *out_hit_t  = best_t;
        *out_normal = best_n;
        *out_mat    = best_mat;
    }
    return found;
}

/* Compute world-space inverse inertia tensor applied to vector `v`: R * I^-1 * R^T * v */
static rv_vec3_t apply_inv_inertia_world(const rv_car_state_t *car, rv_vec3_t inv_I, rv_vec3_t v) {
    float lx = rv_v3_dot(v, car->right) * inv_I.x;
    float ly = rv_v3_dot(v, car->down)  * inv_I.y;
    float lz = rv_v3_dot(v, car->fwd)   * inv_I.z;
    return rv_v3(
        car->right.x * lx + car->down.x * ly + car->fwd.x * lz,
        car->right.y * lx + car->down.y * ly + car->fwd.y * lz,
        car->right.z * lx + car->down.z * ly + car->fwd.z * lz
    );
}

/* Rigid-body contact impulse at offset `r` (from CoM) against plane normal `n` with penetration `pen` */
static void resolve_rigid_contact(rv_car_state_t *car,
                                  float inv_mass,
                                  rv_vec3_t inv_I,
                                  float hardness,
                                  rv_vec3_t r,
                                  rv_vec3_t n,
                                  float pen,
                                  bool is_roof_probe) {
    /* Is this contact facing the car's belly (driveable ramp / pipe curve / floor)? */
    float n_dot_down = rv_v3_dot(n, car->down);
    bool is_belly_slope = (!is_roof_probe && n_dot_down < -0.45f);

    if (is_belly_slope) {
        /* Smooth ramp/pipe ride-up: lift along normal (or vertically on gentle ramps) without stopping forward flow */
        float push = RV_MIN(pen, 18.0f);
        if (n.y < -0.55f) {
            /* Gentle/medium ramp: lift cleanly vertically so nose rides up smoothly without backward kick */
            car->pos.y -= RV_MIN(push / (-n.y), 20.0f);
        } else {
            car->pos = rv_v3_mad(car->pos, n, push);
        }

        rv_vec3_t v_pt = rv_v3_add(car->vel, rv_v3_cross(car->ang_vel, r));
        float vn = rv_v3_dot(v_pt, n);
        if (vn < 0.0f) {
            float spd_before = rv_v3_len(car->vel);
            /* Apply normal deflection + gentle pitch/roll torque so nose naturally lifts up the ramp! */
            rv_vec3_t r_x_n = rv_v3_cross(r, n);
            rv_vec3_t ang_term = rv_v3_cross(apply_inv_inertia_world(car, inv_I, r_x_n), r);
            float denom = inv_mass + rv_v3_dot(ang_term, n);
            float j = (denom > 1e-6f) ? (-vn / denom) : 0.0f;

            car->vel = rv_v3_mad(car->vel, n, j * inv_mass);
            rv_vec3_t dw = apply_inv_inertia_world(car, inv_I, rv_v3_scale(r_x_n, j * 0.45f));
            car->ang_vel = rv_v3_add(car->ang_vel, dw);

            /* Preserve 98% of entry speed magnitude along the ramp surface */
            float spd_after = rv_v3_len(car->vel);
            if (spd_after > 40.0f && spd_before > spd_after) {
                float sc = (spd_before * 0.98f) / spd_after;
                car->vel = rv_v3_scale(car->vel, sc);
            }
        }
        return;
    }

    /* Solid wall, bumper, fence, BMW tire, or roof impact: real rigid-body impulse + low-friction wall glide! */
    car->pos = rv_v3_mad(car->pos, n, RV_MIN(pen, 22.0f));

    rv_vec3_t v_pt = rv_v3_add(car->vel, rv_v3_cross(car->ang_vel, r));
    float vn = rv_v3_dot(v_pt, n);
    if (vn < 0.0f) {
        float imp = -vn;
        if (imp > car->collision_impulse) {
            car->collision_impulse = imp;
        }
        bool is_sim = (car->handling_mode == RV_HANDLING_SIMULATION);
        float base_rest = is_sim ? 0.24f : 0.14f;
        float restitution = RV_CLAMP(base_rest + hardness * 0.14f, 0.10f, 0.48f);
        rv_vec3_t r_x_n = rv_v3_cross(r, n);
        rv_vec3_t ang_term = rv_v3_cross(apply_inv_inertia_world(car, inv_I, r_x_n), r);
        float denom = inv_mass + rv_v3_dot(ang_term, n);
        float j = (denom > 1e-6f) ? (-(1.0f + restitution) * vn / denom) : 0.0f;

        car->vel = rv_v3_mad(car->vel, n, j * inv_mass);
        /* Controlled angular deflection lets the nose glance off pipe walls & fences smoothly */
        float ang_scale = is_sim ? 0.72f : 0.48f;
        rv_vec3_t dw = apply_inv_inertia_world(car, inv_I, rv_v3_scale(r_x_n, j * ang_scale));
        car->ang_vel = rv_v3_add(car->ang_vel, dw);

        /* Low wall sliding friction (0.04) lets cars glide smoothly around curved pipe walls & fences;
         * only apply heavier roof drag (0.22) when the car is actually upside-down! */
        rv_vec3_t v_tan = rv_v3_sub(v_pt, rv_v3_scale(n, vn));
        float vt_len = rv_v3_len(v_tan);
        if (vt_len > 1.0f) {
            float mu_wall = (is_roof_probe && car->down.y < -0.20f) ? 0.22f : 0.04f;
            float jt = RV_MIN(j * mu_wall, vt_len / RV_MAX(inv_mass, 1e-4f));
            rv_vec3_t t_dir = rv_v3_scale(v_tan, 1.0f / vt_len);
            car->vel = rv_v3_mad(car->vel, t_dir, -jt * inv_mass);
        }
    }
}

static void resolve_hull_probe_world(rv_car_state_t *car,
                                     const rv_ncp_t *ncp,
                                     float inv_mass,
                                     rv_vec3_t inv_I,
                                     float hardness,
                                     rv_vec3_t r_world,
                                     float radius,
                                     bool is_roof) {
    if (!ncp || !ncp->has_grid || !ncp->cells) return;

    rv_vec3_t pt = rv_v3_add(car->pos, r_world);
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

                pt = rv_v3_add(car->pos, r_world);
                if (pt.x + radius < p->bbox[0] || pt.x - radius > p->bbox[1]) continue;
                if (pt.y + radius < p->bbox[2] || pt.y - radius > p->bbox[3]) continue;
                if (pt.z + radius < p->bbox[4] || pt.z - radius > p->bbox[5]) continue;

                const rv_plane_t *fp = &p->planes[0];
                rv_vec3_t n = rv_v3(fp->nx, fp->ny, fp->nz);
                float sd = rv_v3_dot(n, pt) + fp->d;
                float min_sd = (rv_v3_dot(n, car->down) > 0.35f) ? 0.0f : (-radius * 0.45f);
                if (sd >= radius || sd < min_sd) continue;

                rv_vec3_t proj = rv_v3_mad(pt, n, -sd);
                if (!point_inside_ncp_edges(p, proj, radius * 0.38f)) continue;

                resolve_rigid_contact(car, inv_mass, inv_I, hardness, r_world, n, radius - sd, is_roof);
            }
        }
    }
}

static void resolve_hull_probe_instances(rv_car_state_t *car,
                                         const rv_inst_colliders_t *inst_cols,
                                         const rv_nearby_insts_t *nearby,
                                         float inv_mass,
                                         rv_vec3_t inv_I,
                                         float hardness,
                                         rv_vec3_t r_world,
                                         float radius,
                                         bool is_roof) {
    if (!inst_cols || !inst_cols->fin || !inst_cols->ncps || !nearby || nearby->count == 0) return;
    const rv_fin_t *fin = inst_cols->fin;

    for (int ni = 0; ni < nearby->count; ++ni) {
        const rv_instance_t *it = &fin->items[nearby->indices[ni]];
        const rv_ncp_t *incp = &inst_cols->ncps[it->ncp_idx];

        rv_vec3_t pt = rv_v3_add(car->pos, r_world);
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

            pt = rv_v3_add(car->pos, r_world);
            lp = world_to_inst(it, pt);
            if (lp.x + radius < p->bbox[0] || lp.x - radius > p->bbox[1]) continue;
            if (lp.y + radius < p->bbox[2] || lp.y - radius > p->bbox[3]) continue;
            if (lp.z + radius < p->bbox[4] || lp.z - radius > p->bbox[5]) continue;

            rv_vec3_t ln = rv_v3(p->planes[0].nx, p->planes[0].ny, p->planes[0].nz);
            rv_vec3_t wn = inst_normal_to_world(it, ln);

            float sd = rv_v3_dot(ln, lp) + p->planes[0].d;
            /* Thin wooden ramp guard (RAMP3 = 27.6u thick): undersides never pull from above */
            float min_sd = (rv_v3_dot(wn, car->down) > 0.35f) ? 0.0f : (-radius * 0.45f);
            if (sd >= radius || sd < min_sd) continue;

            rv_vec3_t proj = rv_v3_mad(lp, ln, -sd);
            if (!point_inside_ncp_edges(p, proj, radius * 0.38f)) continue;

            resolve_rigid_contact(car, inv_mass, inv_I, hardness, r_world, wn, radius - sd, is_roof);
        }
    }
}

static void resolve_8pt_chassis_hull(rv_car_state_t *car,
                                     const rv_car_params_t *params,
                                     const rv_ncp_t *ncp,
                                     const rv_inst_colliders_t *inst_cols,
                                     const rv_nearby_insts_t *nearby,
                                     float inv_mass,
                                     rv_vec3_t inv_I) {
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

    /* 4 lower bumper corners (~3.5u above flat road at resting sag) + 4 upper roof corners */
    const float rad_low  = 11.0f;
    const float rad_roof = 9.0f;
    float y_low  = avg_ride_h - rad_low - 3.5f;
    float y_roof = -12.0f;

    float ox[8] = { -half_w,  half_w, -half_w,  half_w, -half_w * 0.72f,  half_w * 0.72f, -half_w * 0.72f,  half_w * 0.72f };
    float oy[8] = {  y_low,   y_low,   y_low,   y_low,   y_roof,          y_roof,          y_roof,          y_roof         };
    float oz[8] = {  half_l,  half_l, -half_l, -half_l,  half_l * 0.55f,  half_l * 0.55f, -half_l * 0.55f, -half_l * 0.55f };
    float rr[8] = {  rad_low, rad_low, rad_low, rad_low, rad_roof,        rad_roof,        rad_roof,        rad_roof       };

    /* Player: full 2 iters x 8 probes; AI upright grounded: 2 front bumper probes (cuts Garden1 PH in half!) */
    int max_iters = car->is_ai_lod ? 1 : 2;
    int probe_cnt = 8;
    if (car->is_ai_lod) {
        if (car->down.y > 0.75f && car->grounded_count >= 3) probe_cnt = 2;
        else if (car->down.y > 0.60f)                        probe_cnt = 4;
    }

    for (int iter = 0; iter < max_iters; ++iter) {
        for (int s = 0; s < probe_cnt; ++s) {
            bool is_roof = (s >= 4);
            rv_vec3_t r_world = rv_v3(
                car->right.x * ox[s] + car->down.x * oy[s] + car->fwd.x * oz[s],
                car->right.y * ox[s] + car->down.y * oy[s] + car->fwd.y * oz[s],
                car->right.z * ox[s] + car->down.z * oy[s] + car->fwd.z * oz[s]
            );
            resolve_hull_probe_world(car, ncp, inv_mass, inv_I, params->hardness, r_world, rr[s], is_roof);
            if (nearby && nearby->count > 0) {
                resolve_hull_probe_instances(car, inst_cols, nearby, inv_mass, inv_I, params->hardness, r_world, rr[s], is_roof);
            }
        }
    }
}

static void car_substep_6dof(rv_car_state_t *car,
                             const rv_car_params_t *params,
                             const rv_ncp_t *ncp,
                             const rv_inst_colliders_t *inst_cols,
                             const rv_nearby_insts_t *nearby,
                             const rv_car_input_t *in,
                             float dt) {
    /* Handling profile multipliers: ARCADE (planted, forgiving) vs SIMULATION (lively roll/drift, FULL power!) */
    bool is_sim = (car->handling_mode == RV_HANDLING_SIMULATION);
    float mode_accel_mul   = is_sim ? 0.98f : 1.08f;
    float mode_brake_mul   = is_sim ? 0.94f : 1.12f;
    float mode_lat_mul     = is_sim ? 0.88f : 1.12f;
    float mode_arb_mul     = is_sim ? 0.45f : 1.65f;
    float mode_roll_lever  = is_sim ? 0.25f : 0.10f; /* scaled for true 2000+ u/s^2 tire forces -> deep roll without flat-ground flip! */
    float mode_yaw_damp    = is_sim ? 2.9f  : 4.4f;

    /* Per-car authentic rigid-body parameters from parameters.txt (true Re-Volt TopEnd u/s scale!) */
    float mass          = RV_CLAMP(params->mass, 0.70f, 4.50f);
    float inv_mass      = 1.0f / mass;
    float water_spd_mul = (car->water_slow_timer > 0.0f) ? 0.62f : 1.0f;
    float turbo_spd_mul = (car->turbo_timer > 0.0f) ? 1.22f : ((car->shield_timer > 0.0f) ? 1.10f : 1.0f);
    float turbo_acc_mul = (car->turbo_timer > 0.0f) ? 1.60f : ((car->shield_timer > 0.0f) ? 1.15f : 1.0f);
    if (car->zapped_timer > 0.0f && car->turbo_timer <= 0.0f) {
        turbo_acc_mul = 0.0f; /* Electro Pulse / Global Star cuts engine power! */
    }
    float base_top_u    = (params->top_end > 1200.0f && params->top_end < 6200.0f)
                          ? params->top_end
                          : (params->top_speed * RV_MPH_TO_UNITS);
    float max_fwd_speed = RV_CLAMP(base_top_u, 1800.0f, 5200.0f) * turbo_spd_mul * water_spd_mul;
    float max_rev_speed = max_fwd_speed * 0.36f;
    /* Clamp special bonus cars (Panga, Probe UFO, Clockwork have Acc=50.0 in parameters.txt) */
    float acc_stat      = RV_CLAMP((params->acc > 0.5f) ? params->acc : 5.5f, 2.5f, 12.5f);
    float downforce     = RV_CLAMP(params->downforce_mod, 0.5f, 5.0f);
    float steer_mod     = RV_CLAMP(params->steer_mod, 0.15f, 1.0f);
    float res_mod       = RV_CLAMP(params->res_mod, 5.0f, 50.0f);

    /* Diagonal inertia tensor (Ix pitch, Iy yaw, Iz roll) in Re-Volt units (mass * u^2) */
    float ix = RV_CLAMP(params->inertia.x, 400.0f, 6000.0f);
    float iy = RV_CLAMP(params->inertia.y, 500.0f, 7000.0f);
    float iz = RV_CLAMP(params->inertia.z, 220.0f, 4000.0f);
    rv_vec3_t inv_I = rv_v3(1.0f / ix, 1.0f / iy, 1.0f / iz);

    /* Fuel / Engine Class personality:
     *   Class 0 (Electric): instant 100% torque from 0 RPM, snappy throttle.
     *   Class 1 (Glow / Nitro combustion): progressive RPM spool ramp (bogs slightly off line,
     *            then pulls hard in mid/high range — iconic Pest Control / Cougar / Toyeca feel!). */
    float cur_fwd_spd = rv_v3_dot(car->vel, car->fwd);
    float class_torque_mul = 1.0f;
    if (params->car_class == 1) {
        float target_rpm = RV_CLAMP(RV_MAX(in->throttle * 0.92f, fabsf(cur_fwd_spd) / RV_MAX(max_fwd_speed, 400.0f)), 0.0f, 1.0f);
        float spool_rate = (target_rpm > car->glow_rpm)
            ? RV_CLAMP(params->engine_rate * 0.58f, 1.8f, 5.0f)
            : 2.1f;
        car->glow_rpm += (target_rpm - car->glow_rpm) * RV_CLAMP(spool_rate * dt, 0.0f, 1.0f);
        /* Glow nitro band: lively progressive spool (0.76x off line -> 1.18x peak RPM!) */
        class_torque_mul = 0.76f + 0.42f * car->glow_rpm;
    } else {
        car->glow_rpm = RV_CLAMP(fabsf(cur_fwd_spd) / RV_MAX(max_fwd_speed, 400.0f), 0.0f, 1.0f);
        /* Electric: instant punch off the line (1.10x low-end, tapering to 0.94x top-end) */
        class_torque_mul = 1.10f - 0.16f * car->glow_rpm;
    }

    /* Compute front steer ratio & powered wheel count */
    int   powered_total = 0;
    float front_steer_ratio = 0.0f;
    for (int w = 0; w < 4; ++w) {
        if (params->wheels[w].is_powered) powered_total++;
        if (params->wheels[w].is_turnable && fabsf(params->wheels[w].steer_ratio) > front_steer_ratio) {
            front_steer_ratio = fabsf(params->wheels[w].steer_ratio);
        }
    }
    if (front_steer_ratio < 0.05f) front_steer_ratio = 0.40f;

    /* Speed-sensitive steering angle response (scaled for true Re-Volt ~2800..4000 u/s speeds!) */
    float spd_steer_damp = 1.0f / (1.0f + fabsf(cur_fwd_spd) * (0.00024f + (1.0f - steer_mod) * 0.00022f));
    float max_steer_rad = RV_CLAMP(0.36f + front_steer_ratio * 0.38f, 0.40f, 0.62f) * spd_steer_damp;
    float target_steer  = in->steer * max_steer_rad;
    float steer_rate    = RV_CLAMP(params->steer_rate * 3.4f, 6.0f, 18.0f);
    car->steer_angle   += (target_steer - car->steer_angle) * RV_CLAMP(steer_rate * dt, 0.0f, 1.0f);

    /* Force & Torque accumulators for this 240 Hz sub-step */
    rv_vec3_t force_acc  = rv_v3(0.0f, mass * RV_GRAVITY, 0.0f); /* Pure 3D real gravity! */
    rv_vec3_t torque_acc = rv_v3(0.0f, 0.0f, 0.0f);

    /* Animated manual flip (Triangle): smooth physics roll-righting torque in mid-air! */
    if (car->flip_anim_timer > 0.0f) {
        car->flip_anim_timer -= dt;
        if (car->flip_anim_timer < 0.0f) car->flip_anim_timer = 0.0f;

        rv_vec3_t desired_down = rv_v3(0.0f, 1.0f, 0.0f);
        rv_vec3_t align_axis   = rv_v3_cross(car->down, desired_down);

        if (car->down.y < 0.65f) {
            /* Drive clean 180-deg roll around car->fwd until past 45 deg of upright */
            float w_roll = rv_v3_dot(car->ang_vel, car->fwd);
            float tgt_w  = car->flip_anim_dir * 7.8f;
            torque_acc   = rv_v3_mad(torque_acc, car->fwd, (tgt_w - w_roll) * iz * 14.0f);
            /* Damp stray pitch/yaw while rolling cleanly */
            float w_pitch = rv_v3_dot(car->ang_vel, car->right);
            float w_yaw   = rv_v3_dot(car->ang_vel, car->down);
            torque_acc   = rv_v3_mad(torque_acc, car->right, -w_pitch * ix * 8.0f);
            torque_acc   = rv_v3_mad(torque_acc, car->down,  -w_yaw   * iy * 8.0f);
        } else {
            /* Approaching upright: settle smoothly onto all 4 wheels without overshooting */
            torque_acc = rv_v3_mad(torque_acc, align_axis, iz * 42.0f);
            torque_acc = rv_v3_mad(torque_acc, car->ang_vel, -iz * 11.0f);
        }
    }

    /* Aerodynamic downforce along car's local DOWN axis (keeps fast cars planted in pipes & curves!) */
    float spd_sq_norm = RV_CLAMP((cur_fwd_spd * cur_fwd_spd) / (max_fwd_speed * max_fwd_speed), 0.0f, 1.5f);
    float f_aero_down = mass * downforce * 165.0f * spd_sq_norm;
    force_acc = rv_v3_mad(force_acc, car->down, f_aero_down);

    /* Per-wheel independent local-axis raycast & spring-damper forces */
    int grounded = 0;
    int powered_grounded = 0;
    rv_vec3_t avg_n = rv_v3(0.0f, 0.0f, 0.0f);
    uint32_t hit_mat = RV_MAT_DEFAULT;

    /* Per-wheel contact cache for tire force pass */
    bool      w_hit[4]   = { false, false, false, false };
    rv_vec3_t w_n[4];
    rv_vec3_t w_r_rel[4];
    float     w_fsusp[4] = { 0, 0, 0, 0 };
    uint32_t  w_mat[4]   = { 0, 0, 0, 0 };

    const float eq_wheel_load = mass * RV_GRAVITY * 0.25f;
    const float ray_up        = 28.0f;

    /* Gentle CoM offset (clamped for arcade stability) */
    rv_vec3_t com_local = rv_v3(
        RV_CLAMP(params->com.x, -4.0f, 4.0f),
        RV_CLAMP(params->com.y, -6.0f, 8.0f),
        RV_CLAMP(params->com.z, -12.0f, 12.0f)
    );

    for (int w = 0; w < 4; ++w) {
        const rv_wheel_param_t *wp = &params->wheels[w];
        float ox = wp->offset1.x + wp->offset2.x;
        float oy = wp->offset1.y;
        float oz = wp->offset1.z + wp->offset2.z;
        float rad = (wp->radius > 2.0f) ? wp->radius : 10.0f;
        /* Ensure minimum 5.5u physical suspension travel for smooth ramp/bump absorption */
        float travel = RV_CLAMP((wp->max_pos > 2.0f) ? wp->max_pos : 8.0f, 5.5f, 22.0f);

        /* Lever arm relative to CoM in body space -> world space */
        float rx_l = ox - com_local.x;
        float ry_l = oy - com_local.y;
        float rz_l = oz - com_local.z;
        rv_vec3_t r_world = rv_v3(
            car->right.x * rx_l + car->down.x * ry_l + car->fwd.x * rz_l,
            car->right.y * rx_l + car->down.y * ry_l + car->fwd.y * rz_l,
            car->right.z * rx_l + car->down.z * ry_l + car->fwd.z * rz_l
        );
        rv_vec3_t w_mount = rv_v3(
            car->pos.x + car->right.x * ox + car->down.x * oy + car->fwd.x * oz,
            car->pos.y + car->right.y * ox + car->down.y * oy + car->fwd.y * oz,
            car->pos.z + car->right.z * ox + car->down.z * oy + car->fwd.z * oz
        );

        /* Cast suspension ray strictly along car's OWN local DOWN axis (car->down)!
         * Rest length below mount = rad + travel * 0.55f (sags smoothly under static car weight). */
        float rest_len = rad + travel * 0.65f;
        rv_vec3_t ray_origin = rv_v3_mad(w_mount, car->down, -ray_up);
        float max_ray = ray_up + rest_len + 4.0f;

        float hit_t = 0.0f;
        rv_vec3_t hn;
        uint32_t hmat = RV_MAT_DEFAULT;
        if (raycast_ncp_dir(ncp, inst_cols, nearby, ray_origin, car->down, -4.0f, max_ray, &hit_t, &hn, &hmat)) {
            float dist_from_mount = hit_t - ray_up;
            float comp = rest_len - dist_from_mount;
            if (comp > 0.0f) {
                float k_spr = (params->spring_stiffness[w] > 50.0f) ? params->spring_stiffness[w] : 500.0f;
                /* Scale stiffness gently for short-travel cars so static sag stays realistic (~30-45%) */
                float k_eff = RV_CLAMP(k_spr, eq_wheel_load / (travel * 0.52f), 1400.0f);
                float c_crit = 2.0f * sqrtf(k_eff * (mass * 0.25f));
                float c_raw  = (params->spring_damping[w] > 1.0f) ? (params->spring_damping[w] * 1.45f) : (c_crit * 0.48f);
                float c_eff  = RV_CLAMP(c_raw, c_crit * 0.44f, c_crit * 0.85f);

                /* Compression velocity from wheel attachment velocity projected onto surface normal */
                rv_vec3_t v_mount = rv_v3_add(car->vel, rv_v3_cross(car->ang_vel, r_world));
                float v_comp = -rv_v3_dot(v_mount, hn);

                float f_spring = k_eff * comp + c_eff * v_comp;
                /* Progressive bump-stop if suspension bottoms out on a big landing or steep ramp lip */
                if (comp > travel) {
                    float over = comp - travel;
                    f_spring += k_eff * 2.6f * over;
                }
                if (f_spring < 0.0f) f_spring = 0.0f;
                /* Safety cap against numerical spikes */
                f_spring = RV_MIN(f_spring, eq_wheel_load * 7.5f);

                /* Apply suspension normal force & true 3D pitch/roll torque (tau = r x F)! */
                rv_vec3_t f_susp_vec = rv_v3_scale(hn, f_spring);
                force_acc  = rv_v3_add(force_acc, f_susp_vec);
                torque_acc = rv_v3_add(torque_acc, rv_v3_cross(r_world, f_susp_vec));

                car->wheel_grounded[w] = true;
                car->wheel_comp[w]     = RV_CLAMP(comp, 0.0f, travel);
                car->wheel_load[w]     = f_spring;
                car->wheel_hit_pos[w]  = rv_v3_mad(ray_origin, car->down, hit_t);
                car->wheel_hit_norm[w] = hn;
                car->wheel_mat[w]      = hmat;
                w_hit[w]               = true;
                w_n[w]                 = hn;
                w_r_rel[w]             = r_world;
                w_fsusp[w]             = f_spring;
                w_mat[w]               = hmat;

                avg_n = rv_v3_add(avg_n, hn);
                hit_mat = hmat;
                grounded++;
                if (wp->is_powered) powered_grounded++;
            } else {
                car->wheel_grounded[w] = false;
                car->wheel_comp[w]     = 0.0f;
                car->wheel_load[w]     = 0.0f;
                car->wheel_slip[w]     = 0.0f;
            }
        } else {
            car->wheel_grounded[w] = false;
            car->wheel_comp[w]     = 0.0f;
            car->wheel_load[w]     = 0.0f;
            car->wheel_slip[w]     = 0.0f;
        }
        car->wheel_prev_comp[w] = car->wheel_comp[w];
    }

    /* Virtual RC anti-roll bar (stronger in Arcade for planted turns; softer in Simulation for real body roll!) */
    if (w_hit[0] && w_hit[1]) {
        float diff_f = car->wheel_comp[0] - car->wheel_comp[1];
        float f_arb  = diff_f * (eq_wheel_load * 0.08f * mode_arb_mul);
        torque_acc   = rv_v3_mad(torque_acc, car->fwd, f_arb * 18.0f);
    }
    if (w_hit[2] && w_hit[3]) {
        float diff_r = car->wheel_comp[2] - car->wheel_comp[3];
        float f_arb  = diff_r * (eq_wheel_load * 0.08f * mode_arb_mul);
        torque_acc   = rv_v3_mad(torque_acc, car->fwd, f_arb * 18.0f);
    }

    car->grounded_count = grounded;

    /* Per-wheel 3D tire forces (Drive, Brake, Cornering Grip, Drift) on each wheel's own contact plane! */
    if (grounded > 0) {
        car->surface_material = hit_mat;
        car->air_timer = 0.0f;
        avg_n = rv_v3_norm(avg_n);
        car->ground_normal = rv_v3_norm(rv_v3_lerp(car->ground_normal, avg_n, RV_CLAMP(18.0f * dt, 0.0f, 1.0f)));

        /* Powered drive scaling: authentic RC 0->top launch at true Re-Volt TopEnd (u/s) scale! */
        float mass_accel_mul = 1.40f / (0.58f + 0.46f * mass);
        float eng_rate_mul   = RV_CLAMP(0.88f + params->engine_rate * 0.032f, 0.88f, 1.34f);
        float total_drive_accel = (2380.0f + acc_stat * 645.0f) * mass_accel_mul * eng_rate_mul *
                                  mode_accel_mul * class_torque_mul * turbo_acc_mul;
        float inv_powered = (powered_total > 0) ? (1.0f / (float)powered_total) : 0.25f;

        /* Per-car drivetrain & Under/Oversteer personality (e.g. Pest Control RWD tail-happy vs Toyeca 4WD) */
        bool is_rwd = (params->trans == 2 || (powered_total == 2 && !params->wheels[0].is_powered && params->wheels[2].is_powered));
        bool is_fwd = (params->trans == 1 || (powered_total == 2 && params->wheels[0].is_powered && !params->wheels[2].is_powered));
        float lat_car_spd = fabsf(rv_v3_dot(car->vel, car->right));
        float under_excess = RV_CLAMP((fabsf(cur_fwd_spd) * 0.55f + lat_car_spd * 1.4f - params->under_thresh) /
                                      RV_MAX(params->under_range, 350.0f), 0.0f, 1.0f);
        float u_max = RV_CLAMP(params->under_max, 0.20f, 1.0f);
        /* Lower UnderRear relative to UnderFront means rear axle breaks traction much earlier (Pest Control!) */
        float rear_loose_bias  = RV_CLAMP(1.15f - (params->under_rear / 2800.0f), 0.15f, 1.0f);
        float front_loose_bias = RV_CLAMP(1.15f - (params->under_front / 2800.0f), 0.15f, 1.0f);

        /* Ensure 2WD cars don't stall on sharp ramp creases when 1 powered wheel briefly unloads */
        float drive_boost = (powered_total == 2 && powered_grounded == 1) ? 1.35f : 1.0f;

        for (int w = 0; w < 4; ++w) {
            if (!w_hit[w]) continue;
            const rv_wheel_param_t *wp = &params->wheels[w];
            rv_vec3_t n = w_n[w];

            float grip_mul = 1.0f, drag_mul = 1.0f;
            material_traction(w_mat[w], &grip_mul, &drag_mul);
            if (car->turbo_timer > 0.0f) {
                grip_mul *= 1.18f; /* Battery Turbo gives crisp boosted traction! */
            }
            if (car->water_slow_timer > 0.0f) {
                grip_mul *= 0.42f; /* Water Balloon drench reduces grip & adds drag */
                drag_mul *= 1.85f;
            }
            if (car->zapped_timer > 0.0f && car->turbo_timer <= 0.0f) {
                drag_mul *= 2.40f; /* Short-circuited motor coasts down rapidly */
            }
            if (car->oil_spin_timer > 0.0f && car->shield_timer <= 0.0f) {
                grip_mul *= 0.15f; /* Oil slick kills tire lateral bite! */
            }

            float sfric = (wp->static_friction > 0.1f)  ? wp->static_friction  : 1.60f;
            float kfric = (wp->kinetic_friction > 0.1f) ? wp->kinetic_friction : 1.45f;
            float grip_norm  = RV_CLAMP(sfric / 1.60f, 0.65f, 1.45f);
            float drift_norm = RV_CLAMP(kfric / 1.45f, 0.55f, 1.45f);

            /* Project car heading onto this wheel's contact plane, then steer front wheels around `n` */
            rv_vec3_t w_fwd = rv_v3_norm(rv_v3_sub(car->fwd, rv_v3_scale(n, rv_v3_dot(car->fwd, n))));
            if (rv_v3_len_sq(w_fwd) < 1e-6f) continue;
            rv_vec3_t w_right = rv_v3_norm(rv_v3_cross(w_fwd, n));
            if (rv_v3_dot(w_right, car->right) < 0.0f) {
                w_right = rv_v3_scale(w_right, -1.0f);
            }

            if (wp->is_turnable && fabsf(car->steer_angle) > 1e-4f) {
                float cs = cosf(car->steer_angle);
                float sn = sinf(car->steer_angle);
                rv_vec3_t sf = rv_v3_add(rv_v3_scale(w_fwd, cs), rv_v3_scale(w_right, sn));
                rv_vec3_t sr = rv_v3_sub(rv_v3_scale(w_right, cs), rv_v3_scale(w_fwd, sn));
                w_fwd   = rv_v3_norm(sf);
                w_right = rv_v3_norm(sr);
            }

            /* Real 3D velocity at this wheel's contact patch */
            rv_vec3_t v_patch = rv_v3_add(car->vel, rv_v3_cross(car->ang_vel, w_r_rel[w]));
            float v_lon = rv_v3_dot(v_patch, w_fwd);
            float v_lat = rv_v3_dot(v_patch, w_right);

            /* Weight-transfer load factor: loaded wheels grip harder, barely-touching wheels slip */
            float load_ratio = RV_CLAMP(w_fsusp[w] / RV_MAX(eq_wheel_load, 1.0f), 0.15f, 2.2f);
            float load_grip  = 0.52f + 0.48f * load_ratio;

            /* 1. Longitudinal Force: Engine Drive / Braking / Reverse / Rolling Drag */
            float f_lon = 0.0f;
            float speed_ratio = RV_CLAMP(fabsf(v_lon) / max_fwd_speed, 0.0f, 1.2f);

            if (in->throttle > 0.01f && wp->is_powered) {
                float signed_ratio = RV_CLAMP(v_lon / max_fwd_speed, -0.5f, 1.08f);
                float torque_curve = (signed_ratio < 0.0f) ? 1.35f : RV_MAX(1.26f - 0.64f * signed_ratio, 0.14f);
                if (v_lon > max_fwd_speed) {
                    torque_curve = 0.0f;
                }
                float w_accel = total_drive_accel * inv_powered * drive_boost * torque_curve;
                f_lon += in->throttle * mass * w_accel * grip_mul * (0.78f + 0.22f * grip_norm) * RV_MIN(load_grip, 1.25f);
            }

            if (in->brake > 0.01f) {
                if (v_lon > 55.0f) {
                    /* All 4 wheels brake! Scaled for true Re-Volt velocities (~3000-4000 u/s) */
                    float brake_a = (920.0f + 440.0f * grip_norm) * (1.26f / (0.66f + 0.35f * mass)) * mode_brake_mul;
                    float f_brk = in->brake * mass * brake_a * grip_mul * load_grip;
                    /* Clamp so braking cannot reverse sign in a single substep */
                    float max_stop = (v_lon * mass * 0.25f) / dt;
                    f_lon -= RV_MIN(f_brk, max_stop);
                } else if (wp->is_powered && v_lon > -max_rev_speed) {
                    /* Reverse gear */
                    f_lon -= in->brake * mass * total_drive_accel * inv_powered * 0.55f * grip_mul;
                }
            }

            if (in->handbrake && !wp->is_turnable) {
                /* Handbrake locks rear wheels slightly to initiate lively RC drifts */
                f_lon -= v_lon * mass * 1.15f * drift_norm * grip_mul;
            }

            /* Per-wheel rolling resistance (incorporates authentic WHEEL.AxleFriction) */
            float axle_f = RV_CLAMP(wp->axle_friction, 0.005f, 0.15f);
            float roll_drag = (0.09f + axle_f * 1.25f + 0.07f * speed_ratio * speed_ratio) * drag_mul;
            f_lon -= v_lon * mass * roll_drag;

            /* 2. Lateral Tire Force (Cornering Grip, Per-Car Under/Oversteer Personality & Drift!) */
            bool rear_drift = (in->handbrake && !wp->is_turnable);
            float personality_mul = 1.0f;
            if (!wp->is_turnable) {
                /* Rear axle oversteer personality: RWD + high UnderMax + low UnderRear (Pest Control!)
                 * steps the tail out smoothly under cornering throttle! */
                float rwd_gas = (is_rwd && wp->is_powered) ? (0.45f + 0.55f * in->throttle) : 0.30f;
                float rear_drop = under_excess * u_max * rear_loose_bias * rwd_gas * (is_rwd ? 0.54f : 0.22f);
                personality_mul = RV_CLAMP(1.0f - rear_drop, 0.40f, 1.05f);
            } else {
                /* Front axle understeer personality: FWD pushes slightly wider on full throttle */
                float fwd_gas = (is_fwd && wp->is_powered) ? (0.40f + 0.60f * in->throttle) : 0.20f;
                float front_drop = under_excess * u_max * front_loose_bias * fwd_gas * (is_fwd ? 0.30f : 0.14f);
                personality_mul = RV_CLAMP(1.0f - front_drop, 0.58f, 1.05f);
            }

            float lat_k = (rear_drift ? (1.05f * drift_norm) : (3.15f * grip_norm * personality_mul)) * mode_lat_mul;
            float f_lat = -v_lat * mass * lat_k * grip_mul * load_grip;
            /* Friction circle cap scaled for true Re-Volt 3500+ u/s speeds */
            float max_lat_f = mass * (is_sim ? 2050.0f : 2650.0f) * grip_norm * personality_mul * grip_mul * load_grip;
            f_lat = RV_CLAMP(f_lat, -max_lat_f, max_lat_f);

            /* Compute live per-wheel skidmark intensity [0..1] scaled for true 2800..4000 u/s velocities:
             * - Subtle marks on brisk cornering (depends on lateral force / steer load)
             * - Strong marks on hard braking, handbrake drift, RWD power-oversteer, or oil slick! */
            float slip_lat   = RV_CLAMP((fabsf(v_lat) - 340.0f) / 1450.0f, 0.0f, 1.0f);
            float slip_steer = (fabsf(in->steer) > 0.25f && fabsf(v_lon) > 650.0f)
                               ? RV_CLAMP((fabsf(in->steer) * fabsf(v_lon) / 3600.0f) * (1.25f - personality_mul), 0.0f, 0.55f)
                               : 0.0f;
            float slip_brk   = (in->brake > 0.35f && v_lon > 450.0f)
                               ? RV_CLAMP(in->brake * (v_lon / 1600.0f), 0.25f, 0.90f)
                               : 0.0f;
            float slip_hb    = (rear_drift && fabsf(v_lon) > 300.0f) ? 0.85f : 0.0f;
            float slip_oil   = (car->oil_spin_timer > 0.0f && fabsf(v_lon) > 200.0f) ? 0.95f : 0.0f;
            float w_slip     = RV_MAX(RV_MAX(slip_lat, slip_steer), RV_MAX(slip_brk, RV_MAX(slip_hb, slip_oil)));
            car->wheel_slip[w] = RV_CLAMP(w_slip, 0.0f, 1.0f);

            rv_vec3_t f_tire = rv_v3_add(rv_v3_scale(w_fwd, f_lon), rv_v3_scale(w_right, f_lat));
            force_acc = rv_v3_add(force_acc, f_tire);

            /* Apply tire torque using mode-dependent roll-center lever (Arcade stays flatter; Sim leans/rolls!) */
            float vert_remove = 1.0f - mode_roll_lever;
            rv_vec3_t r_tire = rv_v3_sub(w_r_rel[w], rv_v3_scale(car->down, rv_v3_dot(w_r_rel[w], car->down) * vert_remove));
            torque_acc = rv_v3_add(torque_acc, rv_v3_cross(r_tire, f_tire));
        }

        /* Oil slick induces a lively spinout yaw torque */
        if (car->oil_spin_timer > 0.0f && car->shield_timer <= 0.0f) {
            torque_acc = rv_v3_mad(torque_acc, car->down, iy * 12.0f);
        }

        /* Ground angular stabilization: Arcade adds firmer yaw stability; Simulation leaves raw oversteer */
        float w_pitch = rv_v3_dot(car->ang_vel, car->right);
        float w_yaw   = rv_v3_dot(car->ang_vel, car->down);
        float w_roll  = rv_v3_dot(car->ang_vel, car->fwd);
        torque_acc = rv_v3_mad(torque_acc, car->right, -w_pitch * ix * (is_sim ? 1.3f : 2.1f));
        torque_acc = rv_v3_mad(torque_acc, car->down,  -w_yaw   * iy * mode_yaw_damp);
        torque_acc = rv_v3_mad(torque_acc, car->fwd,   -w_roll  * iz * (is_sim ? 1.5f : 2.6f));

        /* Record safe reset checkpoint when solidly upright & grounded */
        if (grounded >= 3 && car->down.y > 0.55f &&
            hit_mat != RV_MAT_ICE1 && hit_mat != RV_MAT_ICE2 && hit_mat != RV_MAT_ICE3) {
            car->safe_pos = car->pos;
            car->safe_yaw = atan2f(car->fwd.x, car->fwd.z);
        }
    } else {
        /* Airborne: apply BODY.ResMod angular damping (+ gentle mid-air upright assist in Arcade only!) */
        car->air_timer += dt;
        float air_ang_damp = RV_CLAMP(res_mod * (is_sim ? 0.065f : 0.105f), 1.0f, 5.0f);
        torque_acc = rv_v3_mad(torque_acc, car->ang_vel, -air_ang_damp * ((ix + iy + iz) * 0.333f));

        if (!is_sim && car->down.y > -0.30f) {
            /* Arcade mode: gentle mid-air roll leveling so big ramp jumps land cleanly on all 4 wheels */
            rv_vec3_t level_corr = rv_v3_cross(car->down, rv_v3(0.0f, 1.0f, 0.0f));
            torque_acc = rv_v3_mad(torque_acc, level_corr, iz * 4.5f);
        }

        /* Subtle RC mid-air gyro steering */
        if (fabsf(in->steer) > 0.05f) {
            torque_acc = rv_v3_mad(torque_acc, car->down, in->steer * iy * (is_sim ? 1.5f : 2.6f));
        }
        car->ground_normal = rv_v3_norm(rv_v3_lerp(car->ground_normal, rv_v3(0.0f, -1.0f, 0.0f), 2.5f * dt));
    }

    /* Gentle aerodynamic linear air drag */
    float lin_drag = RV_CLAMP(params->resistance * 120.0f, 0.08f, 0.35f);
    force_acc = rv_v3_mad(force_acc, car->vel, -mass * lin_drag);

    /* Semi-implicit Euler 6-DOF integration */
    car->vel = rv_v3_mad(car->vel, force_acc, inv_mass * dt);

    /* Soft top-speed rev limiter along forward axis when grounded (downhills can still exceed slightly) */
    if (grounded > 0 && in->throttle > 0.01f) {
        float vf_now = rv_v3_dot(car->vel, car->fwd);
        float cap = max_fwd_speed * 1.06f;
        if (vf_now > cap) {
            float excess = (vf_now - cap) * RV_CLAMP(5.0f * dt, 0.0f, 1.0f);
            car->vel = rv_v3_mad(car->vel, car->fwd, -excess);
        }
    }

    rv_vec3_t ang_acc = apply_inv_inertia_world(car, inv_I, torque_acc);
    car->ang_vel = rv_v3_mad(car->ang_vel, ang_acc, dt);
    /* Clamp extreme angular velocity spikes */
    float w_mag = rv_v3_len(car->ang_vel);
    if (w_mag > 12.0f) {
        car->ang_vel = rv_v3_scale(car->ang_vel, 12.0f / w_mag);
    }

    /* Integrate position and 3x3 orientation basis: dR/dt = w x R */
    car->pos   = rv_v3_mad(car->pos, car->vel, dt);
    car->right = rv_v3_mad(car->right, rv_v3_cross(car->ang_vel, car->right), dt);
    car->down  = rv_v3_mad(car->down,  rv_v3_cross(car->ang_vel, car->down),  dt);
    car->fwd   = rv_v3_mad(car->fwd,   rv_v3_cross(car->ang_vel, car->fwd),   dt);
    orthonormalize_basis(&car->right, &car->down, &car->fwd);

    /* Resolve rigid-body chassis hull collisions (bumpers + roof + curved pipe walls!) */
    resolve_8pt_chassis_hull(car, params, ncp, inst_cols, nearby, inv_mass, inv_I);

    /* Manual flip only! Only auto-recover if the car actually fell far below the track world */
    if (car->pos.y > car->safe_pos.y + 1800.0f) {
        rv_car_reset(car, car->safe_pos, car->safe_yaw / RV_TWO_PI);
        return;
    }

    /* Update visual readouts (Euler, wheel spin, speedometer, RPM) */
    sync_euler_readouts(car);
    float v_fwd = rv_v3_dot(car->vel, car->fwd);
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

    if (in->flip_car) {
        /* Animated Manual Flip (Triangle):
         * If rolled or upside-down, trigger a physics-driven hop + smooth roll-righting flip
         * scaled by car Mass & Inertia! If already upright (wedged), hop cleanly to safe_pos. */
        if (car->down.y < 0.55f) {
            if (car->flip_anim_timer <= 0.05f) {
                float mass = RV_CLAMP(params->mass, 0.70f, 4.50f);
                car->flip_anim_timer = 0.62f;
                car->flip_anim_dir   = (car->right.y >= 0.0f) ? -1.0f : 1.0f;
                /* Hop upward scaled by mass so light cars jump snappier than heavy trucks */
                float hop_v = RV_CLAMP(720.0f / powf(mass, 0.25f), 540.0f, 740.0f);
                car->vel.x *= 0.35f;
                car->vel.z *= 0.35f;
                car->vel.y  = -hop_v;
                car->pos.y -= 10.0f;
                /* Initial roll kick around longitudinal axis */
                car->ang_vel = rv_v3_scale(car->fwd, car->flip_anim_dir * 7.6f);
            }
        } else {
            rv_car_reset(car, car->safe_pos, car->safe_yaw / RV_TWO_PI);
            return;
        }
    }

    /* Tick active power-up timers (Note: bomb_timer is ticked in rv_weapons_update so detonation fires!) */
    if (car->turbo_timer > 0.0f) {
        car->turbo_timer -= dt;
        if (car->turbo_timer < 0.0f) car->turbo_timer = 0.0f;
        car->zapped_timer = 0.0f; /* Battery cancels & blocks Electro Pulse / Global Star! */
    }
    if (car->oil_spin_timer > 0.0f) {
        car->oil_spin_timer -= dt;
        if (car->oil_spin_timer < 0.0f) car->oil_spin_timer = 0.0f;
    }
    if (car->shield_timer > 0.0f) {
        car->shield_timer -= dt;
        if (car->shield_timer < 0.0f) car->shield_timer = 0.0f;
    }
    if (car->electro_timer > 0.0f) {
        car->electro_timer -= dt;
        if (car->electro_timer < 0.0f) car->electro_timer = 0.0f;
    }
    if (car->zapped_timer > 0.0f) {
        car->zapped_timer -= dt;
        if (car->zapped_timer < 0.0f) car->zapped_timer = 0.0f;
    }
    if (car->water_slow_timer > 0.0f) {
        car->water_slow_timer -= dt;
        if (car->water_slow_timer < 0.0f) car->water_slow_timer = 0.0f;
    }
    if (car->bomb_grace_timer > 0.0f) {
        car->bomb_grace_timer -= dt;
        if (car->bomb_grace_timer < 0.0f) car->bomb_grace_timer = 0.0f;
    }
    if (car->star_flash_timer > 0.0f) {
        car->star_flash_timer -= dt;
        if (car->star_flash_timer < 0.0f) car->star_flash_timer = 0.0f;
    }

    rv_nearby_insts_t nearby;
    build_nearby_insts(inst_cols, car->pos, &nearby);

    rv_vec3_t vel_before = car->vel;
    car->collision_impulse = 0.0f;
    int substeps = car->is_ai_lod ? 2 : RV_PHYS_SUBSTEPS;
    float sub_dt = dt * (1.0f / (float)substeps);
    for (int s = 0; s < substeps; ++s) {
        car_substep_6dof(car, params, ncp, inst_cols, &nearby, in, sub_dt);
    }

    /* Update spinner animation (Sarge radar, Clockwork wind-up key) */
    if (params->spinner_model >= 0 && fabsf(params->spinner_ang_vel) > 1e-4f) {
        car->spinner_angle += params->spinner_ang_vel * RV_TWO_PI * dt;
        if (car->spinner_angle > RV_TWO_PI)  car->spinner_angle -= RV_TWO_PI;
        if (car->spinner_angle < -RV_TWO_PI) car->spinner_angle += RV_TWO_PI;
    }

    /* Update flexible RC whip antenna pendulum-spring from real chassis acceleration + air drag! */
    if (params->has_aerial) {
        rv_vec3_t acc_w = rv_v3_scale(rv_v3_sub(car->vel, vel_before), 1.0f / dt);
        float ax_local = rv_v3_dot(acc_w, car->right);
        float az_local = rv_v3_dot(acc_w, car->fwd);
        float vx_local = rv_v3_dot(car->vel, car->right);
        float vz_local = rv_v3_dot(car->vel, car->fwd);

        /* Inertial lag opposite to acceleration + air wind resistance */
        float k_aer = RV_CLAMP(params->aerial_stiffness * 0.075f, 60.0f, 240.0f);
        float c_aer = RV_CLAMP(params->aerial_damping * 1.45f, 4.0f, 18.0f);
        float drive_x = -ax_local * 0.011f - vx_local * 0.030f;
        float drive_z = -az_local * 0.012f - vz_local * 0.036f;

        car->aerial_vel_x += (drive_x - k_aer * car->aerial_bend_x - c_aer * car->aerial_vel_x) * dt;
        car->aerial_vel_z += (drive_z - k_aer * car->aerial_bend_z - c_aer * car->aerial_vel_z) * dt;
        car->aerial_bend_x = RV_CLAMP(car->aerial_bend_x + car->aerial_vel_x * dt, -0.78f, 0.78f);
        car->aerial_bend_z = RV_CLAMP(car->aerial_bend_z + car->aerial_vel_z * dt, -0.82f, 0.82f);
    }
    car->prev_vel = car->vel;
}

void rv_car_apply_impulse(rv_car_state_t *car,
                          const rv_car_params_t *params,
                          rv_vec3_t impulse_world,
                          rv_vec3_t hit_offset_world) {
    if (!car || !params) return;
    float mass     = RV_CLAMP(params->mass, 0.70f, 4.50f);
    float inv_mass = 1.0f / mass;
    float ix       = RV_CLAMP(params->inertia.x, 400.0f, 6000.0f);
    float iy       = RV_CLAMP(params->inertia.y, 500.0f, 7000.0f);
    float iz       = RV_CLAMP(params->inertia.z, 220.0f, 4000.0f);
    rv_vec3_t inv_I = rv_v3(1.0f / ix, 1.0f / iy, 1.0f / iz);

    /* Linear velocity change: dv = J / m (heavy cars move much less!) */
    car->vel = rv_v3_mad(car->vel, impulse_world, inv_mass);

    /* Angular velocity change: dw = R * I^-1 * R^T * (r x J) */
    rv_vec3_t r_x_j = rv_v3_cross(hit_offset_world, impulse_world);
    rv_vec3_t dw    = apply_inv_inertia_world(car, inv_I, r_x_j);
    car->ang_vel    = rv_v3_add(car->ang_vel, dw);

    float w_mag = rv_v3_len(car->ang_vel);
    if (w_mag > 14.0f) {
        car->ang_vel = rv_v3_scale(car->ang_vel, 14.0f / w_mag);
    }

    float imp_mag = rv_v3_len(impulse_world) * inv_mass;
    if (imp_mag > car->collision_impulse) {
        car->collision_impulse = imp_mag;
    }
}

void rv_car_build_body_matrix(const rv_car_state_t *car, rv_mat4_t *out) {
    rv_mat4_identity(out);
    out->m[0][0] = car->right.x; out->m[0][1] = car->down.x; out->m[0][2] = car->fwd.x; out->m[0][3] = car->pos.x;
    out->m[1][0] = car->right.y; out->m[1][1] = car->down.y; out->m[1][2] = car->fwd.y; out->m[1][3] = car->pos.y;
    out->m[2][0] = car->right.z; out->m[2][1] = car->down.z; out->m[2][2] = car->fwd.z; out->m[2][3] = car->pos.z;
}

static rv_vec3_t car_local_to_world(const rv_car_state_t *car, rv_vec3_t lp) {
    return rv_v3(
        car->pos.x + car->right.x * lp.x + car->down.x * lp.y + car->fwd.x * lp.z,
        car->pos.y + car->right.y * lp.x + car->down.y * lp.y + car->fwd.y * lp.z,
        car->pos.z + car->right.z * lp.x + car->down.z * lp.y + car->fwd.z * lp.z
    );
}

static rv_vec3_t wheel_hub_local(const rv_car_state_t *car, const rv_car_params_t *params, int w) {
    const rv_wheel_param_t *wp = &params->wheels[w];
    return rv_v3(
        wp->offset1.x + wp->offset2.x,
        wp->offset1.y + wp->offset2.y - car->wheel_comp[w] * 0.65f,
        wp->offset1.z + wp->offset2.z
    );
}

void rv_car_build_wheel_matrix(const rv_car_state_t *car,
                               const rv_car_params_t *params,
                               int wheel_idx,
                               rv_mat4_t *out) {
    rv_mat4_t body_m, local_t, steer_m, spin_m, tmp1, tmp2;
    rv_car_build_body_matrix(car, &body_m);

    rv_vec3_t hub = wheel_hub_local(car, params, wheel_idx);
    rv_mat4_translate(&local_t, hub.x, hub.y, hub.z);
    float steer = params->wheels[wheel_idx].is_turnable ? car->steer_angle : 0.0f;
    rv_mat4_rot_y(&steer_m, steer);
    rv_mat4_rot_x(&spin_m, car->wheel_spin);

    rv_mat4_mul(&tmp1, &steer_m, &spin_m);
    rv_mat4_mul(&tmp2, &local_t, &tmp1);
    rv_mat4_mul(out, &body_m, &tmp2);
}

/* Axle PRM extends along +Z from 0 to axle_length: connect AXLE.Offset -> live wheel hub */
bool rv_car_build_axle_matrix(const rv_car_state_t *car,
                              const rv_car_params_t *params,
                              int wheel_idx,
                              rv_mat4_t *out) {
    if (!car || !params || !out || wheel_idx < 0 || wheel_idx >= 4) return false;
    if (params->axle_model[wheel_idx] < 0) return false;

    rv_vec3_t p0 = car_local_to_world(car, params->axle_offset[wheel_idx]);
    rv_vec3_t p1 = car_local_to_world(car, wheel_hub_local(car, params, wheel_idx));
    rv_vec3_t diff = rv_v3_sub(p1, p0);
    float dist = rv_v3_len(diff);
    if (dist < 1.0f) return false;

    float ref_len = (params->axle_length[wheel_idx] > 1.0f) ? params->axle_length[wheel_idx] : 12.0f;
    float scale_z = dist / ref_len;
    rv_vec3_t ax_z = rv_v3_scale(diff, 1.0f / dist);
    rv_vec3_t ax_x = rv_v3_cross(car->down, ax_z);
    if (rv_v3_len_sq(ax_x) < 1e-5f) ax_x = car->fwd;
    ax_x = rv_v3_norm(ax_x);
    rv_vec3_t ax_y = rv_v3_norm(rv_v3_cross(ax_z, ax_x));

    rv_mat4_identity(out);
    out->m[0][0] = ax_x.x; out->m[0][1] = ax_y.x; out->m[0][2] = ax_z.x * scale_z; out->m[0][3] = p0.x;
    out->m[1][0] = ax_x.y; out->m[1][1] = ax_y.y; out->m[1][2] = ax_z.y * scale_z; out->m[1][3] = p0.y;
    out->m[2][0] = ax_x.z; out->m[2][1] = ax_y.z; out->m[2][2] = ax_z.z * scale_z; out->m[2][3] = p0.z;
    return true;
}

/* Spring PRM extends along +Y from 0 to spring_length: connect SPRING.Offset -> live wheel hub */
bool rv_car_build_spring_matrix(const rv_car_state_t *car,
                                const rv_car_params_t *params,
                                int wheel_idx,
                                rv_mat4_t *out) {
    if (!car || !params || !out || wheel_idx < 0 || wheel_idx >= 4) return false;
    if (params->spring_model[wheel_idx] < 0) return false;

    rv_vec3_t p0 = car_local_to_world(car, params->spring_offset[wheel_idx]);
    rv_vec3_t p1 = car_local_to_world(car, wheel_hub_local(car, params, wheel_idx));
    rv_vec3_t diff = rv_v3_sub(p1, p0);
    float dist = rv_v3_len(diff);
    if (dist < 1.0f) return false;

    float ref_len = (params->spring_length[wheel_idx] > 1.0f) ? params->spring_length[wheel_idx] : 16.0f;
    float scale_y = dist / ref_len;
    rv_vec3_t ax_y = rv_v3_scale(diff, 1.0f / dist);
    rv_vec3_t ax_x = rv_v3_cross(ax_y, car->fwd);
    if (rv_v3_len_sq(ax_x) < 1e-5f) ax_x = car->right;
    ax_x = rv_v3_norm(ax_x);
    rv_vec3_t ax_z = rv_v3_norm(rv_v3_cross(ax_x, ax_y));

    rv_mat4_identity(out);
    out->m[0][0] = ax_x.x; out->m[0][1] = ax_y.x * scale_y; out->m[0][2] = ax_z.x; out->m[0][3] = p0.x;
    out->m[1][0] = ax_x.y; out->m[1][1] = ax_y.y * scale_y; out->m[1][2] = ax_z.y; out->m[1][3] = p0.y;
    out->m[2][0] = ax_x.z; out->m[2][1] = ax_y.z * scale_y; out->m[2][2] = ax_z.z; out->m[2][3] = p0.z;
    return true;
}

/* Pin PRM extends along -Y from 0 to -15: connect live wheel hub upward toward SPRING.Offset */
bool rv_car_build_pin_matrix(const rv_car_state_t *car,
                             const rv_car_params_t *params,
                             int wheel_idx,
                             rv_mat4_t *out) {
    if (!car || !params || !out || wheel_idx < 0 || wheel_idx >= 4) return false;
    if (params->pin_model[wheel_idx] < 0) return false;

    rv_vec3_t hub = wheel_hub_local(car, params, wheel_idx);
    rv_vec3_t p_bot = car_local_to_world(car, rv_v3_add(hub, params->pin_offset[wheel_idx]));
    rv_vec3_t top_local = (params->spring_model[wheel_idx] >= 0)
        ? params->spring_offset[wheel_idx]
        : rv_v3(hub.x, hub.y - 14.0f, hub.z);
    rv_vec3_t p_top = car_local_to_world(car, top_local);
    rv_vec3_t diff = rv_v3_sub(p_bot, p_top); /* +Y points from top -> bot */
    float dist = rv_v3_len(diff);
    if (dist < 1.0f) return false;

    float scale_y = RV_CLAMP(dist / 15.0f, 0.35f, 1.8f);
    rv_vec3_t ax_y = rv_v3_scale(diff, 1.0f / dist);
    rv_vec3_t ax_x = rv_v3_cross(ax_y, car->fwd);
    if (rv_v3_len_sq(ax_x) < 1e-5f) ax_x = car->right;
    ax_x = rv_v3_norm(ax_x);
    rv_vec3_t ax_z = rv_v3_norm(rv_v3_cross(ax_x, ax_y));

    rv_mat4_identity(out);
    out->m[0][0] = ax_x.x; out->m[0][1] = ax_y.x * scale_y; out->m[0][2] = ax_z.x; out->m[0][3] = p_bot.x;
    out->m[1][0] = ax_x.y; out->m[1][1] = ax_y.y * scale_y; out->m[1][2] = ax_z.y; out->m[1][3] = p_bot.y;
    out->m[2][0] = ax_x.z; out->m[2][1] = ax_y.z * scale_y; out->m[2][2] = ax_z.z; out->m[2][3] = p_bot.z;
    return true;
}

/* Spinner PRM (Sarge radar, Panga head, Clockwork wind-up key) */
bool rv_car_build_spinner_matrix(const rv_car_state_t *car,
                                 const rv_car_params_t *params,
                                 rv_mat4_t *out) {
    if (!car || !params || !out || params->spinner_model < 0) return false;
    rv_mat4_t body_m, local_t, spin_m, tmp;
    rv_car_build_body_matrix(car, &body_m);
    rv_mat4_translate(&local_t, params->spinner_offset.x, params->spinner_offset.y, params->spinner_offset.z);
    if (fabsf(params->spinner_axis.z) > 0.5f) {
        rv_mat4_rot_z(&spin_m, car->spinner_angle);
    } else if (fabsf(params->spinner_axis.x) > 0.5f) {
        rv_mat4_rot_x(&spin_m, car->spinner_angle);
    } else {
        rv_mat4_rot_y(&spin_m, car->spinner_angle);
    }
    rv_mat4_mul(&tmp, &local_t, &spin_m);
    rv_mat4_mul(out, &body_m, &tmp);
    return true;
}

/* Flexible 3-segment RC whip antenna (Aerial.m extends along -Y [0..-1]; Aerialt.m is tip cap!) */
bool rv_car_build_aerial_matrices(const rv_car_state_t *car,
                                  const rv_car_params_t *params,
                                  rv_mat4_t seg_out[3],
                                  rv_mat4_t *tip_out) {
    if (!car || !params || !params->has_aerial) return false;

    float seg_len = RV_CLAMP(params->aerial_length * 0.85f, 8.0f, 26.0f);
    rv_vec3_t base_dir = rv_v3_norm(params->aerial_dir);
    if (rv_v3_len_sq(base_dir) < 1e-4f) base_dir = rv_v3(0.0f, -1.0f, 0.0f);

    /* Quadratic flex profile across the 3 whip sections */
    static const float BEND_W[3] = { 0.18f, 0.55f, 1.00f };
    rv_vec3_t pts[4];
    pts[0] = car_local_to_world(car, params->aerial_offset);

    for (int s = 0; s < 3; ++s) {
        rv_vec3_t ldir = rv_v3(
            base_dir.x + car->aerial_bend_x * BEND_W[s],
            base_dir.y,
            base_dir.z + car->aerial_bend_z * BEND_W[s]
        );
        ldir = rv_v3_norm(ldir);
        rv_vec3_t wdir = rv_v3(
            car->right.x * ldir.x + car->down.x * ldir.y + car->fwd.x * ldir.z,
            car->right.y * ldir.x + car->down.y * ldir.y + car->fwd.y * ldir.z,
            car->right.z * ldir.x + car->down.z * ldir.y + car->fwd.z * ldir.z
        );
        pts[s + 1] = rv_v3_mad(pts[s], wdir, seg_len);

        /* Aerial.m runs from Y=0 to Y=-1, so local +Y = -wdir * seg_len */
        rv_vec3_t ax_y = rv_v3_scale(wdir, -1.0f);
        rv_vec3_t ax_x = rv_v3_cross(ax_y, car->fwd);
        if (rv_v3_len_sq(ax_x) < 1e-5f) ax_x = car->right;
        ax_x = rv_v3_norm(ax_x);
        rv_vec3_t ax_z = rv_v3_norm(rv_v3_cross(ax_x, ax_y));

        /* Tapered slender RC whip (crisp at 640x448 without looking chunky) */
        float thick = 1.15f - 0.18f * (float)s;
        rv_mat4_t *m = &seg_out[s];
        rv_mat4_identity(m);
        m->m[0][0] = ax_x.x * thick; m->m[0][1] = ax_y.x * seg_len; m->m[0][2] = ax_z.x * thick; m->m[0][3] = pts[s].x;
        m->m[1][0] = ax_x.y * thick; m->m[1][1] = ax_y.y * seg_len; m->m[1][2] = ax_z.y * thick; m->m[1][3] = pts[s].y;
        m->m[2][0] = ax_x.z * thick; m->m[2][1] = ax_y.z * seg_len; m->m[2][2] = ax_z.z * thick; m->m[2][3] = pts[s].z;

        if (s == 2 && tip_out) {
            float tip_s = 2.4f;
            rv_mat4_identity(tip_out);
            tip_out->m[0][0] = ax_x.x * tip_s; tip_out->m[0][1] = ax_y.x * tip_s; tip_out->m[0][2] = ax_z.x * tip_s; tip_out->m[0][3] = pts[3].x;
            tip_out->m[1][0] = ax_x.y * tip_s; tip_out->m[1][1] = ax_y.y * tip_s; tip_out->m[1][2] = ax_z.y * tip_s; tip_out->m[1][3] = pts[3].y;
            tip_out->m[2][0] = ax_x.z * tip_s; tip_out->m[2][1] = ax_y.z * tip_s; tip_out->m[2][2] = ax_z.z * tip_s; tip_out->m[2][3] = pts[3].z;
        }
    }
    return true;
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

/* Fast spatial-grid sphere collision query against track .ncp (for projectiles, balls & shockwaves) */
bool rv_ncp_sphere_query(const rv_ncp_t *ncp,
                         rv_vec3_t pos,
                         float radius,
                         rv_vec3_t *out_normal,
                         float *out_pen) {
    if (!ncp || !ncp->polys || ncp->poly_count == 0) return false;

    bool hit = false;
    float best_pen = 0.0f;
    rv_vec3_t best_n = rv_v3(0.0f, -1.0f, 0.0f);

    if (ncp->has_grid && ncp->cells) {
        int gx0 = (int)floorf((pos.x - radius - ncp->grid_x_start) / ncp->grid_cell_size);
        int gx1 = (int)floorf((pos.x + radius - ncp->grid_x_start) / ncp->grid_cell_size);
        int gz0 = (int)floorf((pos.z - radius - ncp->grid_z_start) / ncp->grid_cell_size);
        int gz1 = (int)floorf((pos.z + radius - ncp->grid_z_start) / ncp->grid_cell_size);
        gx0 = RV_CLAMP(gx0, 0, ncp->grid_x_size - 1);
        gx1 = RV_CLAMP(gx1, 0, ncp->grid_x_size - 1);
        gz0 = RV_CLAMP(gz0, 0, ncp->grid_z_size - 1);
        gz1 = RV_CLAMP(gz1, 0, ncp->grid_z_size - 1);

        for (int gz = gz0; gz <= gz1; ++gz) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                const rv_ncp_cell_t *cell = &ncp->cells[gz * ncp->grid_x_size + gx];
                for (uint32_t k = 0; k < cell->count; ++k) {
                    uint32_t idx = cell->indices[k];
                    if (idx >= ncp->poly_count) continue;
                    const rv_ncp_poly_t *p = &ncp->polys[idx];
                    if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;
                    if (pos.x + radius < p->bbox[0] || pos.x - radius > p->bbox[1] ||
                        pos.y + radius < p->bbox[2] || pos.y - radius > p->bbox[3] ||
                        pos.z + radius < p->bbox[4] || pos.z - radius > p->bbox[5]) {
                        continue;
                    }
                    const rv_plane_t *f = &p->planes[0];
                    float sd = f->nx * pos.x + f->ny * pos.y + f->nz * pos.z + f->d;
                    /* Front side penetration: sd in [-radius*0.8, +radius] where plane normal points OUT */
                    if (sd >= radius || sd <= -radius * 1.15f) continue;
                    rv_vec3_t proj = rv_v3(pos.x - f->nx * sd, pos.y - f->ny * sd, pos.z - f->nz * sd);
                    if (!point_inside_ncp_edges(p, proj, radius * 0.55f)) continue;
                    float pen = radius - sd;
                    if (pen > best_pen) {
                        best_pen = pen;
                        best_n   = rv_v3(f->nx, f->ny, f->nz);
                        hit      = true;
                    }
                }
            }
        }
    } else {
        for (uint16_t idx = 0; idx < ncp->poly_count; ++idx) {
            const rv_ncp_poly_t *p = &ncp->polys[idx];
            if (p->type & (RV_NCP_CAMERA_ONLY | RV_NCP_OBJECT_ONLY)) continue;
            const rv_plane_t *f = &p->planes[0];
            float sd = f->nx * pos.x + f->ny * pos.y + f->nz * pos.z + f->d;
            if (sd >= radius || sd <= -radius * 1.15f) continue;
            rv_vec3_t proj = rv_v3(pos.x - f->nx * sd, pos.y - f->ny * sd, pos.z - f->nz * sd);
            if (!point_inside_ncp_edges(p, proj, radius * 0.55f)) continue;
            float pen = radius - sd;
            if (pen > best_pen) {
                best_pen = pen;
                best_n   = rv_v3(f->nx, f->ny, f->nz);
                hit      = true;
            }
        }
    }

    if (hit) {
        if (out_normal) *out_normal = best_n;
        if (out_pen)    *out_pen    = best_pen;
    }
    return hit;
}

void rv_chase_cam_update(rv_chase_cam_t *cam,
                         const rv_car_state_t *car,
                         const rv_ncp_t *ncp,
                         const rv_inst_colliders_t *inst_cols,
                         int mode,
                         bool look_back,
                         float dt) {
    (void)inst_cols;
    /* Horizontal heading basis for comfortable horizon-stable Re-Volt PC chase camera */
    rv_vec3_t flat_fwd = rv_v3(car->fwd.x, 0.0f, car->fwd.z);
    if (rv_v3_len_sq(flat_fwd) < 1e-4f) {
        flat_fwd = rv_v3(sinf(car->yaw), 0.0f, cosf(car->yaw));
    } else {
        flat_fwd = rv_v3_norm(flat_fwd);
    }

    rv_vec3_t desired_eye;
    rv_vec3_t desired_tgt;

    if (look_back) {
        /* Rear-view camera (L1 held): look cleanly backward over the roof/tail */
        if (mode == 1) {
            desired_eye = rv_v3(car->pos.x - flat_fwd.x * 20.0f, car->pos.y - 28.0f, car->pos.z - flat_fwd.z * 20.0f);
            desired_tgt = rv_v3(car->pos.x - flat_fwd.x * 280.0f, car->pos.y - 16.0f, car->pos.z - flat_fwd.z * 280.0f);
        } else {
            desired_eye = rv_v3(car->pos.x + flat_fwd.x * 165.0f, car->pos.y - 68.0f, car->pos.z + flat_fwd.z * 165.0f);
            desired_tgt = rv_v3(car->pos.x - flat_fwd.x * 95.0f,  car->pos.y - 16.0f, car->pos.z - flat_fwd.z * 95.0f);
        }
    } else if (mode == 1) {
        desired_eye = rv_v3_add(car->pos, rv_v3_add(rv_v3_scale(car->fwd, 16.0f), rv_v3_scale(car->down, -26.0f)));
        desired_tgt = rv_v3_add(car->pos, rv_v3_add(rv_v3_scale(car->fwd, 260.0f), rv_v3_scale(car->down, -14.0f)));
    } else if (mode == 2) {
        desired_eye = rv_v3(car->pos.x - flat_fwd.x * 260.0f, car->pos.y - 125.0f, car->pos.z - flat_fwd.z * 260.0f);
        desired_tgt = rv_v3(car->pos.x + flat_fwd.x * 80.0f,  car->pos.y - 16.0f,  car->pos.z + flat_fwd.z * 80.0f);
    } else {
        desired_eye = rv_v3(car->pos.x - flat_fwd.x * 175.0f, car->pos.y - 72.0f, car->pos.z - flat_fwd.z * 175.0f);
        desired_tgt = rv_v3(car->pos.x + flat_fwd.x * 70.0f,  car->pos.y - 16.0f, car->pos.z + flat_fwd.z * 70.0f);
    }

    /* Subtle 15% roll hint when banking up curved pipes (Re-Volt PC horizon comfort) */
    rv_vec3_t desired_down = rv_v3_norm(rv_v3_lerp(rv_v3(0.0f, 1.0f, 0.0f),
                                                   (car->down.y > 0.1f) ? car->down : rv_v3(0.0f, 1.0f, 0.0f),
                                                   0.15f));

    /* Anti-wall camera pullback: keep chase cam inside walls/fences/pipes */
    if ((mode != 1 || look_back) && ncp) {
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

    if (!cam->initialized || look_back) {
        /* Instant snap when holding rear-view (L1) so look-back feels razor sharp! */
        cam->eye          = desired_eye;
        cam->target       = desired_tgt;
        cam->up_down_hint = desired_down;
        cam->initialized  = true;
    } else {
        float k_eye = RV_CLAMP(9.0f * dt, 0.0f, 1.0f);
        float k_tgt = RV_CLAMP(16.0f * dt, 0.0f, 1.0f);
        cam->eye          = rv_v3_lerp(cam->eye, desired_eye, k_eye);
        cam->target       = rv_v3_lerp(cam->target, desired_tgt, k_tgt);
        cam->up_down_hint = rv_v3_norm(rv_v3_lerp(cam->up_down_hint, desired_down, RV_CLAMP(6.0f * dt, 0.0f, 1.0f)));
    }
}
