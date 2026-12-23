#include "game/rv_weapons.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

static uint32_t wpn_rand(rv_weapons_world_t *ww) {
    ww->rng = ww->rng * 1664525u + 1013904223u;
    return (ww->rng >> 16) & 0x7FFFu;
}

const char *rv_powerup_name(rv_powerup_t p) {
    switch (p) {
        case RV_PWR_BATTERY:   return "BATTERY TURBO";
        case RV_PWR_FIREWORK:  return "FIREWORK";
        case RV_PWR_WBALLOON:  return "WATER BALLOON";
        case RV_PWR_OIL:       return "OIL SLICK";
        case RV_PWR_SHOCKWAVE: return "SHOCKWAVE";
        case RV_PWR_STAR:      return "STAR SHIELD";
        default:               return "NONE";
    }
}

void rv_weapons_init(rv_weapons_world_t *ww, const rv_fob_t *fob) {
    if (!ww) return;
    memset(ww, 0, sizeof(*ww));
    ww->rng = 0x52565032u;

    if (fob && fob->items && fob->count > 0) {
        for (int32_t i = 0; i < fob->count && ww->pickup_count < RV_MAX_PICKUPS; ++i) {
            if (fob->items[i].object_id == RV_FOB_PICKUP) {
                rv_pickup_node_t *pk = &ww->pickups[ww->pickup_count++];
                pk->pos           = fob->items[i].pos;
                pk->respawn_timer = 0.0f;
                pk->spin_phase    = (float)ww->pickup_count * 0.7f;
            }
        }
    }
}

static rv_powerup_t roll_random_powerup(rv_weapons_world_t *ww) {
    /* Weighted classic Re-Volt pickup distribution across all 6 power-ups */
    static const rv_powerup_t TABLE[8] = {
        RV_PWR_BATTERY, RV_PWR_FIREWORK, RV_PWR_FIREWORK, RV_PWR_WBALLOON,
        RV_PWR_OIL, RV_PWR_SHOCKWAVE, RV_PWR_BATTERY, RV_PWR_STAR
    };
    return TABLE[wpn_rand(ww) % 8u];
}

uint32_t rv_weapons_fire(rv_weapons_world_t *ww,
                         int racer_idx,
                         rv_car_state_t *cars,
                         const rv_car_params_t *params,
                         int racer_count) {
    (void)params;
    (void)racer_count;
    if (!ww || !cars || racer_idx < 0 || racer_idx >= RV_MAX_RACERS) return 0;

    rv_racer_weapon_t *slot = &ww->slots[racer_idx];
    if (slot->roulette_timer > 0.0f || slot->held == RV_PWR_NONE) return 0;

    rv_powerup_t pwr = slot->held;
    slot->held = RV_PWR_NONE;
    rv_car_state_t *car = &cars[racer_idx];

    if (pwr == RV_PWR_BATTERY) {
        car->turbo_timer = 3.5f;
        /* Immediate snappy surge impulse */
        car->vel = rv_v3_mad(car->vel, car->fwd, 280.0f);
        return RV_WPN_SFX_TURBO;
    }

    if (pwr == RV_PWR_STAR) {
        car->shield_timer = 5.0f;
        car->oil_spin_timer = 0.0f;
        return RV_WPN_SFX_TURBO;
    }

    if (pwr == RV_PWR_OIL) {
        for (int i = 0; i < RV_MAX_OILS; ++i) {
            if (!ww->oils[i].active) {
                rv_oil_slick_t *oil = &ww->oils[i];
                oil->active    = true;
                oil->owner     = racer_idx;
                oil->pos       = rv_v3_mad(car->pos, car->fwd, -48.0f);
                oil->pos.y    += 10.0f;
                oil->normal    = car->ground_normal;
                oil->life      = 18.0f;
                oil->arm_timer = 0.65f;
                return RV_WPN_SFX_OIL;
            }
        }
        return RV_WPN_SFX_OIL;
    }

    if (pwr == RV_PWR_SHOCKWAVE) {
        for (int i = 0; i < RV_MAX_SHOCKWAVES; ++i) {
            if (!ww->shockwaves[i].active) {
                rv_shockwave_t *sw = &ww->shockwaves[i];
                memset(sw, 0, sizeof(*sw));
                sw->active     = true;
                sw->owner      = racer_idx;
                sw->pos        = car->pos;
                sw->radius     = 28.0f;
                sw->max_radius = 360.0f;
                sw->life       = 0.52f;
                sw->hit_car[racer_idx] = true;
                return RV_WPN_SFX_SHOCKWAVE;
            }
        }
        return RV_WPN_SFX_SHOCKWAVE;
    }

    if (pwr == RV_PWR_FIREWORK || pwr == RV_PWR_WBALLOON) {
        int dst = -1;
        for (int i = 0; i < RV_MAX_PROJECTILES; ++i) {
            if (!ww->projectiles[i].active) { dst = i; break; }
        }
        if (dst < 0) dst = 0;
        rv_projectile_t *pr = &ww->projectiles[dst];
        pr->active = true;
        pr->kind   = pwr;
        pr->owner  = racer_idx;
        pr->pos    = rv_v3_add(car->pos, rv_v3_add(rv_v3_scale(car->fwd, 52.0f), rv_v3_scale(car->down, -18.0f)));
        if (pwr == RV_PWR_FIREWORK) {
            float launch_spd = RV_MAX(rv_v3_len(car->vel) + 1250.0f, 1850.0f);
            pr->vel  = rv_v3_scale(car->fwd, launch_spd);
            pr->life = 3.2f;
        } else {
            /* Water Balloon: lively forward + upward parabolic arc! */
            float launch_spd = RV_MAX(rv_v3_len(car->vel) + 780.0f, 1180.0f);
            pr->vel  = rv_v3_add(rv_v3_scale(car->fwd, launch_spd), rv_v3(0.0f, -440.0f, 0.0f));
            pr->life = 2.6f;
        }
        return RV_WPN_SFX_FIRE;
    }

    return 0;
}

uint32_t rv_weapons_update(rv_weapons_world_t *ww,
                           rv_car_state_t *cars,
                           const rv_car_params_t *params,
                           int racer_count,
                           const rv_ncp_t *ncp,
                           float dt) {
    (void)ncp;
    if (!ww || !cars || !params || racer_count <= 0) return 0;
    if (racer_count > RV_MAX_RACERS) racer_count = RV_MAX_RACERS;

    uint32_t sfx = 0;
    ww->anim_time += dt;

    /* 1. Update pickup nodes & check collection by any racer */
    for (int i = 0; i < ww->pickup_count; ++i) {
        rv_pickup_node_t *pk = &ww->pickups[i];
        pk->spin_phase += 3.2f * dt;
        if (pk->spin_phase > RV_TWO_PI) pk->spin_phase -= RV_TWO_PI;

        if (pk->respawn_timer > 0.0f) {
            pk->respawn_timer -= dt;
            if (pk->respawn_timer < 0.0f) pk->respawn_timer = 0.0f;
            continue;
        }

        for (int c = 0; c < racer_count; ++c) {
            rv_vec3_t d = rv_v3_sub(cars[c].pos, pk->pos);
            float d2 = d.x * d.x + d.z * d.z + d.y * d.y * 0.5f;
            if (d2 < 68.0f * 68.0f) {
                pk->respawn_timer = 5.0f;
                rv_racer_weapon_t *sl = &ww->slots[c];
                if (sl->held == RV_PWR_NONE && sl->roulette_timer <= 0.0f) {
                    sl->roulette_target = roll_random_powerup(ww);
                    sl->roulette_show   = sl->roulette_target;
                    sl->roulette_timer  = 0.95f;
                }
                if (c == 0) sfx |= RV_WPN_SFX_PICKUP;
                break;
            }
        }
    }

    /* 2. Tick power-up roulette per racer */
    for (int c = 0; c < racer_count; ++c) {
        rv_racer_weapon_t *sl = &ww->slots[c];
        if (sl->roulette_timer > 0.0f) {
            sl->roulette_timer -= dt;
            int step = (int)(sl->roulette_timer * 14.0f);
            sl->roulette_show = (rv_powerup_t)(1 + (step % 6));
            if (sl->roulette_timer <= 0.0f) {
                sl->roulette_timer = 0.0f;
                sl->held           = sl->roulette_target;
                sl->roulette_show  = sl->held;
            }
        }
    }

    /* 3. Update active projectiles (Firework Rocket homing & Water Balloon parabola) */
    for (int i = 0; i < RV_MAX_PROJECTILES; ++i) {
        rv_projectile_t *pr = &ww->projectiles[i];
        if (!pr->active) continue;
        pr->life -= dt;
        if (pr->life <= 0.0f) {
            pr->active = false;
            continue;
        }

        if (pr->kind == RV_PWR_FIREWORK) {
            /* Soft homing toward closest opponent ahead within 1800u */
            int best_tgt = -1;
            float best_d2 = 1800.0f * 1800.0f;
            rv_vec3_t vdir = rv_v3_norm(pr->vel);
            for (int c = 0; c < racer_count; ++c) {
                if (c == pr->owner) continue;
                rv_vec3_t to_c = rv_v3_sub(cars[c].pos, pr->pos);
                float d2 = rv_v3_len_sq(to_c);
                if (d2 < best_d2 && rv_v3_dot(to_c, vdir) > 0.0f) {
                    best_d2  = d2;
                    best_tgt = c;
                }
            }
            if (best_tgt >= 0) {
                rv_vec3_t desired = rv_v3_norm(rv_v3_sub(cars[best_tgt].pos, pr->pos));
                float spd = rv_v3_len(pr->vel);
                rv_vec3_t new_dir = rv_v3_norm(rv_v3_lerp(vdir, desired, RV_CLAMP(4.8f * dt, 0.0f, 1.0f)));
                pr->vel = rv_v3_scale(new_dir, spd);
            }
        } else {
            /* Water Balloon gravity arc */
            pr->vel.y += 1450.0f * dt;
        }

        pr->pos = rv_v3_mad(pr->pos, pr->vel, dt);

        /* Check impact against any opponent car -> apply true 1/Mass 6-DOF impulse! */
        for (int c = 0; c < racer_count; ++c) {
            if (c == pr->owner) continue;
            rv_vec3_t d = rv_v3_sub(cars[c].pos, pr->pos);
            if (rv_v3_len_sq(d) < 58.0f * 58.0f) {
                pr->active = false;
                if (cars[c].shield_timer <= 0.0f) {
                    rv_vec3_t dir = rv_v3_norm(rv_v3(pr->vel.x, 0.0f, pr->vel.z));
                    if (pr->kind == RV_PWR_FIREWORK) {
                        /* Classic Firework Blast: launches car upward & forward + dramatic tumble scaled by 1/Mass! */
                        rv_vec3_t imp = rv_v3(dir.x * 860.0f, -940.0f, dir.z * 860.0f);
                        rv_vec3_t off = rv_v3(cars[c].right.x * 16.0f + cars[c].fwd.x * -18.0f,
                                              10.0f,
                                              cars[c].right.z * 16.0f + cars[c].fwd.z * -18.0f);
                        rv_car_apply_impulse(&cars[c], &params[c], imp, off);
                    } else {
                        /* Water Balloon Splash: sharp upward pop + spinout + heavy speed loss (scaled by 1/Mass) */
                        cars[c].vel = rv_v3_scale(cars[c].vel, 0.45f);
                        rv_vec3_t imp = rv_v3(dir.x * 460.0f, -620.0f, dir.z * 460.0f);
                        rv_vec3_t off = rv_v3(cars[c].right.x * 22.0f, 6.0f, cars[c].right.z * 22.0f);
                        rv_car_apply_impulse(&cars[c], &params[c], imp, off);
                    }
                }
                sfx |= RV_WPN_SFX_HIT;
                break;
            }
        }
    }

    /* 4. Update active oil slicks */
    for (int i = 0; i < RV_MAX_OILS; ++i) {
        rv_oil_slick_t *oil = &ww->oils[i];
        if (!oil->active) continue;
        oil->life -= dt;
        if (oil->arm_timer > 0.0f) oil->arm_timer -= dt;
        if (oil->life <= 0.0f) {
            oil->active = false;
            continue;
        }

        for (int c = 0; c < racer_count; ++c) {
            if (c == oil->owner && oil->arm_timer > 0.0f) continue;
            if (cars[c].shield_timer > 0.0f) continue;
            rv_vec3_t d = rv_v3_sub(cars[c].pos, oil->pos);
            if (fabsf(d.y) < 42.0f && (d.x * d.x + d.z * d.z) < 52.0f * 52.0f) {
                cars[c].oil_spin_timer = 1.65f;
                sfx |= RV_WPN_SFX_OIL;
            }
        }
    }

    /* 5. Update expanding shockwaves (360-deg 1/Mass radial blast!) */
    for (int i = 0; i < RV_MAX_SHOCKWAVES; ++i) {
        rv_shockwave_t *sw = &ww->shockwaves[i];
        if (!sw->active) continue;
        sw->life   -= dt;
        sw->radius += 660.0f * dt;
        if (sw->life <= 0.0f || sw->radius >= sw->max_radius) {
            sw->active = false;
            continue;
        }

        for (int c = 0; c < racer_count; ++c) {
            if (sw->hit_car[c]) continue;
            rv_vec3_t d = rv_v3_sub(cars[c].pos, sw->pos);
            float dist = sqrtf(d.x * d.x + d.z * d.z + d.y * d.y * 0.25f);
            if (dist <= sw->radius) {
                sw->hit_car[c] = true;
                if (cars[c].shield_timer <= 0.0f) {
                    rv_vec3_t rdir = (dist > 1.0f) ? rv_v3_norm(rv_v3(d.x, 0.0f, d.z)) : rv_v3(0.0f, 0.0f, 1.0f);
                    float falloff = RV_CLAMP(1.15f - dist / sw->max_radius, 0.45f, 1.0f);
                    rv_vec3_t imp = rv_v3(rdir.x * 780.0f * falloff, -820.0f * falloff, rdir.z * 780.0f * falloff);
                    rv_vec3_t off = rv_v3(rdir.z * 18.0f, 8.0f, -rdir.x * 18.0f);
                    rv_car_apply_impulse(&cars[c], &params[c], imp, off);
                    sfx |= RV_WPN_SFX_HIT;
                }
            }
        }
    }

    return sfx;
}

bool rv_weapons_ai_should_fire(const rv_weapons_world_t *ww,
                               int ai_idx,
                               const rv_car_state_t *cars,
                               int racer_count) {
    if (!ww || !cars || ai_idx < 0 || ai_idx >= racer_count) return false;
    const rv_racer_weapon_t *sl = &ww->slots[ai_idx];
    if (sl->roulette_timer > 0.0f || sl->held == RV_PWR_NONE) return false;

    /* Use self-buffs immediately! */
    if (sl->held == RV_PWR_BATTERY || sl->held == RV_PWR_STAR) return true;

    const rv_car_state_t *me = &cars[ai_idx];
    for (int c = 0; c < racer_count; ++c) {
        if (c == ai_idx) continue;
        rv_vec3_t to_c = rv_v3_sub(cars[c].pos, me->pos);
        float dist = rv_v3_len(to_c);
        float fwd_d = rv_v3_dot(to_c, me->fwd);

        if (sl->held == RV_PWR_SHOCKWAVE && dist < 240.0f) return true;
        if (sl->held == RV_PWR_OIL && fwd_d < -60.0f && dist < 420.0f) return true;
        if ((sl->held == RV_PWR_FIREWORK || sl->held == RV_PWR_WBALLOON) &&
            fwd_d > 80.0f && dist < 900.0f) {
            return true;
        }
    }
    return false;
}
