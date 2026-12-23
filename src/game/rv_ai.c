#include "game/rv_ai.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

static int16_t fan_next_idx(const rv_fan_t *fan, int16_t idx) {
    if (!fan || fan->count <= 0) return 0;
    if (idx < 0 || idx >= fan->count) return 0;
    int32_t nl = fan->nodes[idx].next_link[0];
    if (nl >= 0 && nl < fan->count) return (int16_t)nl;
    return (int16_t)((idx + 1) % fan->count);
}

int16_t rv_fan_find_nearest(const rv_fan_t *fan, rv_vec3_t pos, int16_t hint_node) {
    if (!fan || !fan->nodes || fan->count <= 0) return 0;

    int16_t best = 0;
    float best_d2 = 1e30f;

    /* Fast local search around hint first; fallback to full scan if far (>900u) */
    if (hint_node >= 0 && hint_node < fan->count) {
        int16_t cur = hint_node;
        for (int step = 0; step < 12; ++step) {
            rv_vec3_t d = rv_v3_sub(fan->nodes[cur].center_pos, pos);
            float d2 = d.x * d.x + d.z * d.z + d.y * d.y * 0.25f;
            if (d2 < best_d2) {
                best_d2 = d2;
                best = cur;
            }
            cur = fan_next_idx(fan, cur);
        }
        if (best_d2 < 900.0f * 900.0f) {
            return best;
        }
    }

    for (int16_t i = 0; i < fan->count; ++i) {
        rv_vec3_t d = rv_v3_sub(fan->nodes[i].center_pos, pos);
        float d2 = d.x * d.x + d.z * d.z + d.y * d.y * 0.25f;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

void rv_ai_init(rv_ai_driver_t *ai,
                const rv_fan_t *fan,
                rv_vec3_t start_pos,
                float lane_bias,
                float skill_scale) {
    if (!ai) return;
    memset(ai, 0, sizeof(*ai));
    ai->lane_bias   = RV_CLAMP(lane_bias, -0.25f, 0.25f);
    ai->skill_scale = RV_CLAMP(skill_scale, 0.78f, 1.05f);
    ai->lap_num     = 1;
    if (fan && fan->count > 0) {
        ai->cur_node = rv_fan_find_nearest(fan, start_pos, fan->start_node);
    }
}

static rv_vec3_t fan_lane_point(const rv_fan_node_t *n, float lane_bias) {
    float t = RV_CLAMP(n->racing_line + lane_bias, 0.20f, 0.80f);
    return rv_v3_lerp(n->red_pos, n->green_pos, t);
}

void rv_ai_update(rv_ai_driver_t *ai,
                  const rv_car_state_t *car,
                  const rv_fan_t *fan,
                  float dt,
                  rv_car_input_t *out_in) {
    if (!ai || !car || !out_in) return;
    memset(out_in, 0, sizeof(*out_in));
    if (!fan || !fan->nodes || fan->count < 2) {
        /* Fallback for arenas without .fan: gentle cruising circle */
        out_in->throttle = 0.55f;
        out_in->steer    = 0.35f;
        return;
    }

    /* 1. Animated flip recovery if rolled upside-down (e.g. after firework hit!) */
    if (car->down.y < 0.25f) {
        ai->flipped_timer += dt;
        if (ai->flipped_timer > 1.25f) {
            out_in->flip_car = true;
            ai->flipped_timer = 0.0f;
            return;
        }
    } else {
        ai->flipped_timer = 0.0f;
    }

    /* 2. Advance .fan racing node */
    int16_t prev_node = ai->cur_node;
    int16_t nearest   = rv_fan_find_nearest(fan, car->pos, ai->cur_node);
    int16_t next0     = fan_next_idx(fan, nearest);
    rv_vec3_t p_cur   = fan->nodes[nearest].center_pos;
    rv_vec3_t p_nxt   = fan->nodes[next0].center_pos;
    rv_vec3_t seg     = rv_v3_sub(p_nxt, p_cur);
    float seg_len2    = seg.x * seg.x + seg.z * seg.z;
    if (seg_len2 > 1.0f) {
        rv_vec3_t rel = rv_v3_sub(car->pos, p_cur);
        float proj = (rel.x * seg.x + rel.z * seg.z) / seg_len2;
        if (proj > 0.65f) {
            nearest = next0;
        }
    }
    if (nearest != prev_node) {
        ai->nodes_passed++;
        if (nearest == fan->start_node && ai->nodes_passed > (fan->count * 2) / 3) {
            ai->lap_num++;
            ai->nodes_passed = 0;
        }
        ai->cur_node = nearest;
    }

    /* 3. Dynamic lookahead (2 nodes slow -> 4 nodes fast) + corner sharpness anticipation */
    int look_steps = (car->speed_mph > 26.0f) ? 3 : 2;
    int16_t tgt_idx = ai->cur_node;
    for (int k = 0; k < look_steps; ++k) {
        tgt_idx = fan_next_idx(fan, tgt_idx);
    }
    int16_t far_idx = fan_next_idx(fan, fan_next_idx(fan, tgt_idx));

    rv_vec3_t tgt_pt = fan_lane_point(&fan->nodes[tgt_idx], ai->lane_bias);
    rv_vec3_t far_pt = fan_lane_point(&fan->nodes[far_idx], ai->lane_bias);

    /* 4. Unstuck reverse maneuver if pinned against a wall */
    if (car->speed_mph < 3.0f && car->grounded_count >= 2 && car->flip_anim_timer <= 0.0f) {
        ai->stuck_timer += dt;
        if (ai->stuck_timer > 1.45f) {
            ai->reverse_timer = 0.85f;
            ai->stuck_timer   = 0.0f;
        }
    } else if (car->speed_mph > 6.0f) {
        ai->stuck_timer = 0.0f;
    }

    rv_vec3_t to_tgt = rv_v3_sub(tgt_pt, car->pos);
    float lx = to_tgt.x * car->right.x + to_tgt.z * car->right.z;
    float lz = to_tgt.x * car->fwd.x   + to_tgt.z * car->fwd.z;
    float heading_err = atan2f(lx, lz); /* >0 target is to the right, <0 left */

    if (ai->reverse_timer > 0.0f) {
        ai->reverse_timer -= dt;
        out_in->brake    = 1.0f;
        out_in->throttle = 0.0f;
        out_in->steer    = (heading_err >= 0.0f) ? -0.90f : 0.90f;
        return;
    }

    /* 5. Smooth proportional steering + corner speed control */
    out_in->steer = RV_CLAMP(heading_err * 1.45f, -1.0f, 1.0f);

    /* Measure upcoming bend between near target and far target */
    rv_vec3_t d1 = rv_v3_norm(rv_v3(to_tgt.x, 0.0f, to_tgt.z));
    rv_vec3_t d2 = rv_v3_norm(rv_v3(far_pt.x - tgt_pt.x, 0.0f, far_pt.z - tgt_pt.z));
    float straightness = RV_CLAMP(rv_v3_dot(d1, d2), -1.0f, 1.0f);

    float abs_err = fabsf(heading_err);
    if (abs_err > 1.15f && car->speed_mph > 14.0f) {
        /* Hairpin: brief brake + handbrake pivot */
        out_in->throttle  = 0.25f;
        out_in->brake     = 0.55f;
        out_in->handbrake = true;
    } else if (straightness < 0.55f && car->speed_mph > 24.0f) {
        /* Tight corner ahead: lift throttle smoothly */
        out_in->throttle = 0.52f * ai->skill_scale;
        out_in->brake    = (straightness < 0.25f) ? 0.35f : 0.0f;
    } else if (abs_err > 0.45f && car->speed_mph > 22.0f) {
        out_in->throttle = 0.72f * ai->skill_scale;
    } else {
        out_in->throttle = RV_CLAMP(0.92f * ai->skill_scale, 0.70f, 1.0f);
    }
}

bool rv_cars_resolve_collision(rv_car_state_t *a, const rv_car_params_t *pa,
                               rv_car_state_t *b, const rv_car_params_t *pb) {
    if (!a || !pa || !b || !pb) return false;

    rv_vec3_t diff = rv_v3_sub(b->pos, a->pos);
    if (fabsf(diff.y) > 38.0f) return false;

    float d2 = diff.x * diff.x + diff.z * diff.z + diff.y * diff.y * 0.5f;
    const float min_dist = 56.0f;
    if (d2 >= min_dist * min_dist || d2 < 1e-4f) return false;

    float dist = sqrtf(d2);
    rv_vec3_t n = rv_v3_scale(diff, 1.0f / dist); /* points A -> B */
    float pen = min_dist - dist;

    float ma = RV_CLAMP(pa->mass, 0.70f, 4.50f);
    float mb = RV_CLAMP(pb->mass, 0.70f, 4.50f);
    float inv_a = 1.0f / ma;
    float inv_b = 1.0f / mb;
    float inv_sum = inv_a + inv_b;

    /* Positional separation inversely proportional to mass */
    float sep = RV_MIN(pen, 24.0f);
    a->pos = rv_v3_mad(a->pos, n, -sep * (inv_a / inv_sum));
    b->pos = rv_v3_mad(b->pos, n,  sep * (inv_b / inv_sum));

    /* Relative velocity along collision normal */
    rv_vec3_t rv = rv_v3_sub(b->vel, a->vel);
    float vn = rv_v3_dot(rv, n);
    if (vn < 0.0f) {
        float restitution = 0.45f;
        float j = -(1.0f + restitution) * vn / inv_sum;
        rv_vec3_t imp = rv_v3_scale(n, j);

        /* Contact offset gives natural side-swipe yaw spin! */
        rv_vec3_t off_a = rv_v3_scale(n,  24.0f);
        rv_vec3_t off_b = rv_v3_scale(n, -24.0f);

        /* Star Shield makes shielded car an unstoppable bowling ball */
        if (a->shield_timer > 0.0f && b->shield_timer <= 0.0f) {
            rv_vec3_t bash = rv_v3(n.x * 920.0f, -520.0f, n.z * 920.0f);
            rv_car_apply_impulse(b, pb, bash, rv_v3(off_b.x, 8.0f, off_b.z));
        } else if (b->shield_timer > 0.0f && a->shield_timer <= 0.0f) {
            rv_vec3_t bash = rv_v3(-n.x * 920.0f, -520.0f, -n.z * 920.0f);
            rv_car_apply_impulse(a, pa, bash, rv_v3(off_a.x, 8.0f, off_a.z));
        } else {
            rv_car_apply_impulse(a, pa, rv_v3_scale(imp, -1.0f), off_a);
            rv_car_apply_impulse(b, pb, imp, off_b);
        }
    }
    return true;
}
