#include "game/rv_ai.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

static int16_t fan_next_idx(const rv_fan_t *fan, int16_t idx) {
    if (!fan || fan->count <= 0) return 0;
    if (idx < 0 || idx >= fan->count) return 0;
    int32_t nl = fan->nodes[idx].next_link[0];
    if (nl >= 0 && nl < fan->count) return (int16_t)nl;
    int32_t nl1 = fan->nodes[idx].next_link[1];
    if (nl1 >= 0 && nl1 < fan->count) return (int16_t)nl1;
    return (int16_t)((idx + 1) % fan->count);
}

static int16_t fan_prev_idx(const rv_fan_t *fan, int16_t idx) {
    if (!fan || fan->count <= 0) return 0;
    if (idx < 0 || idx >= fan->count) return 0;
    int32_t pl = fan->nodes[idx].prev_link[0];
    if (pl >= 0 && pl < fan->count) return (int16_t)pl;
    return (int16_t)((idx + fan->count - 1) % fan->count);
}

static float dist2_xz_y(rv_vec3_t a, rv_vec3_t b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    /* Weight vertical delta heavily so upper/lower bridge decks never confuse nearest node */
    return dx * dx + dz * dz + dy * dy * 4.0f;
}

int16_t rv_fan_find_nearest(const rv_fan_t *fan, rv_vec3_t pos, int16_t hint_node) {
    if (!fan || !fan->nodes || fan->count <= 0) return 0;

    int16_t best = 0;
    float best_d2 = 1e30f;

    /* Fast local graph walk around hint (2 prev .. 10 next) prevents cross-wall jumps! */
    if (hint_node >= 0 && hint_node < fan->count) {
        int16_t cur = fan_prev_idx(fan, fan_prev_idx(fan, hint_node));
        for (int step = 0; step < 14; ++step) {
            float d2 = dist2_xz_y(fan->nodes[cur].center_pos, pos);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = cur;
            }
            /* Also check alternate branch at forks */
            int32_t alt = fan->nodes[cur].next_link[1];
            if (alt >= 0 && alt < fan->count) {
                float ad2 = dist2_xz_y(fan->nodes[alt].center_pos, pos);
                if (ad2 < best_d2) {
                    best_d2 = ad2;
                    best = (int16_t)alt;
                }
            }
            cur = fan_next_idx(fan, cur);
        }
        if (best_d2 < 1600.0f * 1600.0f) {
            return best;
        }
    }

    /* Global fallback if car was knocked very far off track: prefer nodes near hint's start_dist! */
    float hint_sd = (hint_node >= 0 && hint_node < fan->count) ? fan->nodes[hint_node].start_dist : -1.0f;
    for (int16_t i = 0; i < fan->count; ++i) {
        if (hint_sd > 1.0f && fan->nodes[i].start_dist > 1.0f) {
            float dsd = fabsf(fan->nodes[i].start_dist - hint_sd);
            if (dsd > 14000.0f && dsd < fan->total_dist - 14000.0f) continue;
        }
        float d2 = dist2_xz_y(fan->nodes[i].center_pos, pos);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

float rv_fan_node_progress(const rv_fan_t *fan, int16_t node_idx) {
    if (!fan || !fan->nodes || fan->count <= 0) return 0.0f;
    if (node_idx < 0 || node_idx >= fan->count) return 0.0f;
    float td = (fan->total_dist > 100.0f) ? fan->total_dist : 150000.0f;
    float sd = fan->nodes[node_idx].start_dist;
    /* In Re-Volt .fan, node 0 has start_dist == 0 (finish line), node 1 has ~total_dist,
     * and start_dist decreases monotonically toward 0 as cars advance around the lap! */
    if (sd <= 1.0f) return 0.0f;
    float prog = td - sd;
    return RV_CLAMP(prog, 0.0f, td);
}

void rv_ai_init(rv_ai_driver_t *ai,
                const rv_fan_t *fan,
                rv_vec3_t start_pos,
                float lane_bias,
                float skill_scale) {
    if (!ai) return;
    memset(ai, 0, sizeof(*ai));
    ai->lane_bias   = RV_CLAMP(lane_bias, -0.18f, 0.18f);
    ai->skill_scale = RV_CLAMP(skill_scale, 0.80f, 1.04f);
    ai->lap_num     = 1;
    if (fan && fan->count > 0) {
        /* Global search from start_pos (note: .fan start_node header is NOT always node 0!) */
        ai->cur_node        = rv_fan_find_nearest(fan, start_pos, -1);
        ai->prev_start_dist = fan->nodes[ai->cur_node].start_dist;
    }
}

static rv_vec3_t fan_safe_point(const rv_fan_node_t *n, float lane_bias) {
    /* Blend authentic racing_line with a clean 22%..78% corridor margin so AI never hooks curbs! */
    float base = RV_CLAMP(n->racing_line, 0.24f, 0.76f);
    float t    = RV_CLAMP(base + lane_bias, 0.22f, 0.78f);
    return rv_v3_lerp(n->red_pos, n->green_pos, t);
}

void rv_ai_update(rv_ai_driver_t *ai,
                  rv_car_state_t *car,
                  const rv_fan_t *fan,
                  float dt,
                  rv_car_input_t *out_in) {
    if (!ai || !car || !out_in) return;
    memset(out_in, 0, sizeof(*out_in));
    if (!fan || !fan->nodes || fan->count < 2) {
        out_in->throttle = 0.55f;
        out_in->steer    = 0.35f;
        return;
    }

    /* 1. Animated flip recovery if rolled upside-down */
    if (car->down.y < 0.25f) {
        ai->flipped_timer += dt;
        if (ai->flipped_timer > 1.15f) {
            out_in->flip_car  = true;
            ai->flipped_timer = 0.0f;
            return;
        }
    } else {
        ai->flipped_timer = 0.0f;
    }

    /* 2. Advance .fan racing node cleanly along the directed graph */
    int16_t prev_node = ai->cur_node;
    int16_t nearest   = rv_fan_find_nearest(fan, car->pos, ai->cur_node);
    int16_t next0     = fan_next_idx(fan, nearest);

    /* Project car onto segment [nearest -> next0]; advance once past 55% of segment */
    rv_vec3_t p_cur = fan_safe_point(&fan->nodes[nearest], 0.0f);
    rv_vec3_t p_nxt = fan_safe_point(&fan->nodes[next0], 0.0f);
    rv_vec3_t seg   = rv_v3_sub(p_nxt, p_cur);
    float seg_len2  = seg.x * seg.x + seg.z * seg.z;
    if (seg_len2 > 1.0f) {
        rv_vec3_t rel = rv_v3_sub(car->pos, p_cur);
        float proj = (rel.x * seg.x + rel.z * seg.z) / seg_len2;
        if (proj > 0.55f) {
            nearest = next0;
        }
    }

    if (nearest != prev_node) {
        float new_sd = fan->nodes[nearest].start_dist;
        /* Detect lap wrap: start_dist jumps from low (<15% track) to high (>80% track) */
        if (fan->total_dist > 1000.0f &&
            ai->prev_start_dist > 1.0f && ai->prev_start_dist < fan->total_dist * 0.20f &&
            new_sd > fan->total_dist * 0.75f && ai->nodes_passed > fan->count / 2) {
            ai->lap_num++;
            ai->nodes_passed = 0;
        }
        ai->prev_start_dist = new_sd;
        ai->nodes_passed++;
        ai->cur_node = nearest;
        ai->stuck_strikes = 0;
    }

    /* 3. Speed-adaptive lookahead: 1 node in slow/tight turns (never cuts through walls!),
     *    2 nodes at medium/fast speeds for smooth sweeping arcs! */
    int16_t n1 = fan_next_idx(fan, ai->cur_node);
    int16_t n2 = fan_next_idx(fan, n1);
    int16_t n3 = fan_next_idx(fan, n2);

    /* Measure upcoming corner sharpness from n0 -> n1 -> n2 -> n3 */
    rv_vec3_t pt0 = fan_safe_point(&fan->nodes[ai->cur_node], ai->lane_bias);
    rv_vec3_t pt1 = fan_safe_point(&fan->nodes[n1], ai->lane_bias);
    rv_vec3_t pt2 = fan_safe_point(&fan->nodes[n2], ai->lane_bias);
    rv_vec3_t pt3 = fan_safe_point(&fan->nodes[n3], ai->lane_bias);

    rv_vec3_t d01 = rv_v3_norm(rv_v3(pt1.x - pt0.x, 0.0f, pt1.z - pt0.z));
    rv_vec3_t d12 = rv_v3_norm(rv_v3(pt2.x - pt1.x, 0.0f, pt2.z - pt1.z));
    rv_vec3_t d23 = rv_v3_norm(rv_v3(pt3.x - pt2.x, 0.0f, pt3.z - pt2.z));
    float turn_near = RV_CLAMP(rv_v3_dot(d01, d12), -1.0f, 1.0f);
    float turn_far  = RV_CLAMP(rv_v3_dot(d12, d23), -1.0f, 1.0f);
    float bend      = RV_MIN(turn_near, turn_far);

    /* Choose target point: tighter bends stay locked to n1 so AI hugs the real road! */
    rv_vec3_t tgt_pt = (car->speed_mph > 22.0f && turn_near > 0.78f) ? pt2 : pt1;

    /* 4. Unstuck reverse + last-resort gentle road-center recovery (never stays parked forever!) */
    if (car->speed_mph < 3.5f && car->grounded_count >= 2 && car->flip_anim_timer <= 0.0f) {
        ai->stuck_timer += dt;
        if (ai->stuck_timer > 1.20f) {
            ai->stuck_timer = 0.0f;
            ai->stuck_strikes++;
            if (ai->stuck_strikes >= 2) {
                /* Gently hop back onto road center facing next node if deeply wedged in geometry */
                rv_vec3_t road_c = rv_v3_lerp(fan->nodes[ai->cur_node].red_pos,
                                              fan->nodes[ai->cur_node].green_pos, 0.50f);
                rv_vec3_t next_c = rv_v3_lerp(fan->nodes[n1].red_pos, fan->nodes[n1].green_pos, 0.50f);
                float yaw = atan2f(next_c.x - road_c.x, next_c.z - road_c.z);
                rv_car_reset(car, rv_v3(road_c.x, road_c.y - 24.0f, road_c.z), yaw / RV_TWO_PI);
                ai->stuck_strikes = 0;
                return;
            }
            ai->reverse_timer = 0.72f;
        }
    } else if (car->speed_mph > 7.0f) {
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
        out_in->steer    = (heading_err >= 0.0f) ? -0.95f : 0.95f;
        return;
    }

    /* 5. Crisp proportional steering + corner speed modulation */
    out_in->steer = RV_CLAMP(heading_err * 1.65f, -1.0f, 1.0f);

    float abs_err = fabsf(heading_err);
    if (abs_err > 1.20f && car->speed_mph > 12.0f) {
        /* Sharp hairpin / wrong heading: brake + pivot cleanly */
        out_in->throttle  = 0.15f;
        out_in->brake     = 0.65f;
        out_in->handbrake = true;
    } else if (bend < 0.55f && car->speed_mph > 22.0f) {
        /* Tight 90-deg corner approaching: slow to safe apex speed */
        out_in->throttle = 0.38f * ai->skill_scale;
        out_in->brake    = (bend < 0.25f) ? 0.45f : 0.15f;
    } else if (abs_err > 0.42f && car->speed_mph > 20.0f) {
        out_in->throttle = 0.68f * ai->skill_scale;
    } else {
        out_in->throttle = RV_CLAMP(0.93f * ai->skill_scale, 0.72f, 1.0f);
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

        rv_vec3_t off_a = rv_v3_scale(n,  24.0f);
        rv_vec3_t off_b = rv_v3_scale(n, -24.0f);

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
