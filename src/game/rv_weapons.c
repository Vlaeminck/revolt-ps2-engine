#include "game/rv_weapons.h"
#include "common/rv_math.h"
#include <math.h>
#include <string.h>

static uint32_t wpn_rand(rv_weapons_world_t *ww) {
    ww->rng = ww->rng * 1664525u + 1013904223u;
    return (ww->rng >> 16) & 0x7FFFu;
}

static float wpn_randf(rv_weapons_world_t *ww) {
    return (float)wpn_rand(ww) * (1.0f / 32767.0f);
}

static void spawn_fx(rv_weapons_world_t *ww,
                     rv_fx_kind_t kind,
                     rv_vec3_t pos,
                     rv_vec3_t vel,
                     float size,
                     float max_age) {
    int idx = ww->particle_cursor % RV_MAX_FX_PARTICLES;
    ww->particle_cursor = (idx + 1) % RV_MAX_FX_PARTICLES;
    rv_fx_particle_t *p = &ww->particles[idx];
    p->active  = true;
    p->kind    = kind;
    p->pos     = pos;
    p->vel     = vel;
    p->size    = size;
    p->age     = 0.0f;
    p->max_age = max_age;
}

static void spawn_blast_fx(rv_weapons_world_t *ww, rv_fx_kind_t kind, rv_vec3_t center, int count, float base_size) {
    spawn_fx(ww, kind, center, rv_v3(0.0f, -60.0f, 0.0f), base_size, 0.42f);
    for (int i = 0; i < count; ++i) {
        float ang = wpn_randf(ww) * RV_TWO_PI;
        float spd = 120.0f + wpn_randf(ww) * 260.0f;
        float vy  = -120.0f - wpn_randf(ww) * 240.0f;
        rv_vec3_t vel = rv_v3(cosf(ang) * spd, vy, sinf(ang) * spd);
        rv_vec3_t off = rv_v3(cosf(ang) * 14.0f, -8.0f, sinf(ang) * 14.0f);
        spawn_fx(ww, kind, rv_v3_add(center, off), vel, base_size * (0.45f + 0.35f * wpn_randf(ww)),
                 0.28f + 0.22f * wpn_randf(ww));
    }
}

/* Radial 1/Mass 6-DOF blast used by Firework, Water Balloon, Clone, and Bomb! */
static uint32_t apply_radial_blast(rv_weapons_world_t *ww,
                                   rv_vec3_t center,
                                   float radius,
                                   float horiz_imp,
                                   float up_imp,
                                   int immune_owner,
                                   bool is_water,
                                   rv_car_state_t *cars,
                                   const rv_car_params_t *params,
                                   int racer_count) {
    uint32_t sfx = RV_WPN_SFX_HIT;
    spawn_blast_fx(ww, is_water ? RV_FX_WATER_SPLASH : RV_FX_EXPLOSION, center, 6, is_water ? 58.0f : 72.0f);

    for (int c = 0; c < racer_count; ++c) {
        if (c == immune_owner) continue;
        rv_vec3_t d = rv_v3_sub(cars[c].pos, center);
        float dist = sqrtf(d.x * d.x + d.z * d.z + d.y * d.y * 0.35f);
        if (dist > radius) continue;

        float falloff = RV_CLAMP(1.18f - (dist / radius) * 0.72f, 0.45f, 1.15f);
        rv_vec3_t dir = (dist > 2.0f)
            ? rv_v3_norm(rv_v3(d.x, 0.0f, d.z))
            : rv_v3(cars[c].fwd.x, 0.0f, cars[c].fwd.z);
        if (rv_v3_len_sq(dir) < 1e-4f) dir = rv_v3(0.0f, 0.0f, 1.0f);

        if (is_water) {
            cars[c].water_slow_timer = 2.4f;
            cars[c].vel = rv_v3_scale(cars[c].vel, 0.55f);
        }
        rv_vec3_t imp = rv_v3(dir.x * horiz_imp * falloff, -up_imp * falloff, dir.z * horiz_imp * falloff);
        rv_vec3_t off = rv_v3(cars[c].right.x * 20.0f - cars[c].fwd.x * 16.0f,
                              9.0f,
                              cars[c].right.z * 20.0f - cars[c].fwd.z * 16.0f);
        rv_car_apply_impulse(&cars[c], &params[c], imp, off);
    }
    return sfx;
}

const char *rv_powerup_name(rv_powerup_t p) {
    switch (p) {
        case RV_PWR_BATTERY:       return "BATTERY TURBO";
        case RV_PWR_FIREWORK:      return "FIREWORK";
        case RV_PWR_FIREWORK_PACK: return "FIREWORK PACK";
        case RV_PWR_WBALLOON:      return "WATER BALLOONS";
        case RV_PWR_SHOCKWAVE:     return "SHOCKWAVE";
        case RV_PWR_OIL:           return "OIL SLICK";
        case RV_PWR_ELECTRO:       return "ELECTRO PULSE";
        case RV_PWR_BALL:          return "BALL BEARING";
        case RV_PWR_CLONE:         return "CLONE PICKUP";
        case RV_PWR_BOMB:          return "BOMB!";
        case RV_PWR_GLOBAL_STAR:   return "GLOBAL STAR";
        default:                   return "NONE";
    }
}

static int default_ammo_for(rv_powerup_t p) {
    if (p == RV_PWR_FIREWORK_PACK || p == RV_PWR_WBALLOON) return 3;
    return (p == RV_PWR_NONE) ? 0 : 1;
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

/* Authentic Re-Volt position-weighted pickup odds (revolt.fandom.com/wiki/Category:Pickups):
 * - 1st place: defensive traps (Oil, Clone, Ball Bearing, Water Balloon) + Bomb risk!
 * - Mid pack : balanced mix (Fireworks, Water Balloons, Electro, Battery, Oil, Shockwave)
 * - Back pack: comeback power (Battery, Shockwave, Firework Pack x3, Electro, Global Star!) */
static rv_powerup_t roll_powerup_for_rank(rv_weapons_world_t *ww, int rank, int racer_count) {
    static const rv_powerup_t FRONT_TBL[12] = {
        RV_PWR_OIL, RV_PWR_OIL, RV_PWR_CLONE, RV_PWR_CLONE,
        RV_PWR_BALL, RV_PWR_BALL, RV_PWR_WBALLOON, RV_PWR_BOMB,
        RV_PWR_BOMB, RV_PWR_ELECTRO, RV_PWR_FIREWORK, RV_PWR_BATTERY
    };
    static const rv_powerup_t MID_TBL[12] = {
        RV_PWR_FIREWORK, RV_PWR_FIREWORK_PACK, RV_PWR_WBALLOON, RV_PWR_WBALLOON,
        RV_PWR_BATTERY, RV_PWR_BATTERY, RV_PWR_ELECTRO, RV_PWR_SHOCKWAVE,
        RV_PWR_OIL, RV_PWR_BALL, RV_PWR_CLONE, RV_PWR_BOMB
    };
    static const rv_powerup_t BACK_TBL[12] = {
        RV_PWR_BATTERY, RV_PWR_BATTERY, RV_PWR_SHOCKWAVE, RV_PWR_SHOCKWAVE,
        RV_PWR_FIREWORK_PACK, RV_PWR_FIREWORK_PACK, RV_PWR_ELECTRO, RV_PWR_ELECTRO,
        RV_PWR_GLOBAL_STAR, RV_PWR_GLOBAL_STAR, RV_PWR_WBALLOON, RV_PWR_FIREWORK
    };

    uint32_t r = wpn_rand(ww) % 12u;
    if (racer_count <= 1) return MID_TBL[r];
    if (rank <= 1) return FRONT_TBL[r];
    if (rank >= racer_count - 1 && racer_count >= 3) return BACK_TBL[r];
    return MID_TBL[r];
}

void rv_weapons_give_powerup(rv_weapons_world_t *ww,
                             int racer_idx,
                             rv_powerup_t pwr,
                             rv_car_state_t *cars) {
    if (!ww || racer_idx < 0 || racer_idx >= RV_MAX_RACERS) return;
    rv_racer_weapon_t *sl = &ww->slots[racer_idx];
    sl->roulette_timer = 0.0f;

    if (pwr == RV_PWR_BOMB && cars) {
        /* Authentic Hot-Potato Bomb: auto-activates on receipt! */
        sl->held = RV_PWR_NONE;
        sl->ammo = 0;
        if (cars[racer_idx].bomb_timer <= 0.0f) {
            cars[racer_idx].bomb_timer = 10.0f;
            cars[racer_idx].bomb_grace_timer = 0.0f;
        }
        return;
    }

    sl->held          = pwr;
    sl->roulette_show = pwr;
    sl->ammo          = default_ammo_for(pwr);
}

int rv_weapons_find_lock_target(const rv_car_state_t *cars,
                                int owner_idx,
                                int racer_count) {
    if (!cars || owner_idx < 0 || owner_idx >= racer_count) return -1;
    const rv_car_state_t *me = &cars[owner_idx];
    int best = -1;
    float best_score = 1e9f;

    for (int c = 0; c < racer_count; ++c) {
        if (c == owner_idx) continue;
        rv_vec3_t to_c = rv_v3_sub(cars[c].pos, me->pos);
        float dist = rv_v3_len(to_c);
        if (dist < 40.0f || dist > 2600.0f) continue;
        rv_vec3_t dir = rv_v3_scale(to_c, 1.0f / dist);
        float align = rv_v3_dot(dir, me->fwd);
        if (align < 0.62f) continue; /* Within ~51 deg forward lock-on cone */
        float score = dist * (1.35f - align);
        if (score < best_score) {
            best_score = score;
            best = c;
        }
    }
    return best;
}

uint32_t rv_weapons_fire(rv_weapons_world_t *ww,
                         int racer_idx,
                         rv_car_state_t *cars,
                         const rv_car_params_t *params,
                         int racer_count,
                         bool fire_back) {
    (void)params;
    if (!ww || !cars || racer_idx < 0 || racer_idx >= RV_MAX_RACERS) return 0;

    rv_racer_weapon_t *slot = &ww->slots[racer_idx];
    if (slot->roulette_timer > 0.0f || slot->held == RV_PWR_NONE || slot->ammo <= 0) return 0;

    rv_powerup_t pwr = slot->held;
    slot->ammo--;
    if (slot->ammo <= 0) {
        slot->held = RV_PWR_NONE;
        slot->ammo = 0;
    }

    rv_car_state_t *car = &cars[racer_idx];

    /* 1. BATTERY TURBO (Orange 3D env aura, 6.0s speed+grip, cancels & blocks Electro/Star!) */
    if (pwr == RV_PWR_BATTERY) {
        car->turbo_timer  = 6.0f;
        car->zapped_timer = 0.0f;
        car->vel = rv_v3_mad(car->vel, car->fwd, 460.0f);
        return RV_WPN_SFX_TURBO;
    }

    /* 2. ELECTRO PULSE (Blue 3D body aura, 10.0s, zaps nearby cars with 3D lightning bolts!) */
    if (pwr == RV_PWR_ELECTRO) {
        car->electro_timer = 10.0f;
        return RV_WPN_SFX_ELECTRO;
    }

    /* 3. GLOBAL STAR (Global electromagnetic pulse: cuts power for 3.0s on ALL other cars!) */
    if (pwr == RV_PWR_GLOBAL_STAR) {
        car->star_flash_timer = 1.4f;
        spawn_blast_fx(ww, RV_FX_ELECTRIC, rv_v3(car->pos.x, car->pos.y - 24.0f, car->pos.z), 6, 65.0f);
        for (int c = 0; c < racer_count; ++c) {
            if (c == racer_idx) continue;
            if (cars[c].turbo_timer > 0.0f) continue; /* Battery protects against Global Star! */
            cars[c].zapped_timer = 3.0f;
            spawn_blast_fx(ww, RV_FX_ELECTRIC, rv_v3(cars[c].pos.x, cars[c].pos.y - 18.0f, cars[c].pos.z), 3, 42.0f);
        }
        return RV_WPN_SFX_ELECTRO | RV_WPN_SFX_SHOCKWAVE;
    }

    /* 4. OIL SLICK (Dark glossy trap behind car) */
    if (pwr == RV_PWR_OIL) {
        int dst = 0;
        for (int i = 0; i < RV_MAX_OILS; ++i) {
            if (!ww->oils[i].active) { dst = i; break; }
        }
        rv_oil_slick_t *oil = &ww->oils[dst];
        oil->active    = true;
        oil->owner     = racer_idx;
        oil->pos       = rv_v3_mad(car->pos, car->fwd, -54.0f);
        oil->pos.y    += 8.0f;
        oil->normal    = car->ground_normal;
        oil->life      = 22.0f;
        oil->arm_timer = 0.70f;
        return RV_WPN_SFX_OIL;
    }

    /* 5. CLONE PICK UP (Decoy rotating lightning bolt -> explodes like a Bomb on rival contact!) */
    if (pwr == RV_PWR_CLONE) {
        int dst = 0;
        for (int i = 0; i < RV_MAX_CLONES; ++i) {
            if (!ww->clones[i].active) { dst = i; break; }
        }
        rv_clone_node_t *cl = &ww->clones[dst];
        cl->active     = true;
        cl->owner      = racer_idx;
        cl->pos        = rv_v3_mad(car->pos, car->fwd, -62.0f);
        cl->arm_timer  = 0.90f;
        cl->life       = 35.0f;
        cl->spin_phase = 0.0f;
        return RV_WPN_SFX_OIL;
    }

    /* 6. BALL BEARING (Heavy steel sphere dropped behind or thrown forward with L1+L2, real .ncp physics!) */
    if (pwr == RV_PWR_BALL) {
        int dst = 0;
        for (int i = 0; i < RV_MAX_BALLS; ++i) {
            if (!ww->balls[i].active) { dst = i; break; }
        }
        rv_ball_bearing_t *b = &ww->balls[dst];
        b->active     = true;
        b->owner      = racer_idx;
        b->life       = 16.0f;
        b->arm_timer  = 0.45f;
        b->roll_angle = 0.0f;
        if (fire_back) {
            /* Drop right behind car rolling backward into pursuing rivals */
            b->pos = rv_v3_add(rv_v3_mad(car->pos, car->fwd, -60.0f), rv_v3(0.0f, -14.0f, 0.0f));
            b->vel = rv_v3_scale(car->fwd, -340.0f);
        } else {
            /* Default Re-Volt style: heavy steel ball drops out the back & rolls into traffic */
            b->pos = rv_v3_add(rv_v3_mad(car->pos, car->fwd, -60.0f), rv_v3(0.0f, -14.0f, 0.0f));
            b->vel = rv_v3_scale(car->fwd, -260.0f);
        }
        return RV_WPN_SFX_FIRE;
    }

    /* 7. SHOCKWAVE (Traveling glowing blue electric pulse wave shooting forward along track!) */
    if (pwr == RV_PWR_SHOCKWAVE) {
        int dst = 0;
        for (int i = 0; i < RV_MAX_SHOCKWAVES; ++i) {
            if (!ww->shockwaves[i].active) { dst = i; break; }
        }
        rv_shockwave_t *sw = &ww->shockwaves[dst];
        memset(sw, 0, sizeof(*sw));
        sw->active = true;
        sw->owner  = racer_idx;
        sw->pos    = rv_v3_add(rv_v3_mad(car->pos, car->fwd, 58.0f), rv_v3(0.0f, -16.0f, 0.0f));
        float spd  = RV_MAX(rv_v3_len(car->vel) + 1700.0f, 3200.0f);
        rv_vec3_t fdir = rv_v3_norm(rv_v3(car->fwd.x, 0.0f, car->fwd.z));
        if (rv_v3_len_sq(fdir) < 1e-4f) fdir = car->fwd;
        sw->vel    = rv_v3_scale(fdir, spd);
        sw->radius = 185.0f;
        sw->life   = 2.6f;
        sw->hit_car[racer_idx] = true;
        return RV_WPN_SFX_SHOCKWAVE;
    }

    /* 8. FIREWORK / FIREWORK PACK (x3) / WATER BALLOON (x3) */
    if (pwr == RV_PWR_FIREWORK || pwr == RV_PWR_FIREWORK_PACK || pwr == RV_PWR_WBALLOON) {
        int dst = 0;
        for (int i = 0; i < RV_MAX_PROJECTILES; ++i) {
            if (!ww->projectiles[i].active) { dst = i; break; }
        }
        rv_projectile_t *pr = &ww->projectiles[dst];
        memset(pr, 0, sizeof(*pr));
        pr->active = true;
        pr->kind   = (pwr == RV_PWR_WBALLOON) ? RV_PWR_WBALLOON : RV_PWR_FIREWORK;
        pr->owner  = racer_idx;

        if (pr->kind == RV_PWR_FIREWORK) {
            pr->pos = rv_v3_add(car->pos, rv_v3_add(rv_v3_scale(car->fwd, 56.0f), rv_v3(0.0f, -20.0f, 0.0f)));
            float launch_spd = RV_MAX(rv_v3_len(car->vel) + 1850.0f, 3600.0f);
            pr->vel  = rv_v3_scale(car->fwd, launch_spd);
            pr->life = 3.4f;
        } else {
            /* Water Balloon: throw forward (or backward if holding L1 rear-view!) in a bouncy arc */
            rv_vec3_t dir = fire_back ? rv_v3_scale(car->fwd, -1.0f) : car->fwd;
            pr->pos = rv_v3_add(car->pos, rv_v3_add(rv_v3_scale(dir, 52.0f), rv_v3(0.0f, -24.0f, 0.0f)));
            float base_spd = fire_back ? 1050.0f : RV_MAX(rv_v3_len(car->vel) + 1150.0f, 2200.0f);
            pr->vel  = rv_v3_add(rv_v3_scale(dir, base_spd), rv_v3(0.0f, -520.0f, 0.0f));
            pr->life = 3.0f;
            pr->bounces = 0;
        }
        return RV_WPN_SFX_FIRE;
    }

    return 0;
}

uint32_t rv_weapons_on_car_bump(rv_weapons_world_t *ww,
                                int car_a,
                                int car_b,
                                rv_car_state_t *cars) {
    if (!ww || !cars || car_a < 0 || car_b < 0 || car_a == car_b) return 0;

    /* Hot-Potato Bomb pass! Carrier transfers remaining fuse to victim & gets 0.8s grace */
    if (cars[car_a].bomb_timer > 0.0f && cars[car_b].bomb_timer <= 0.0f && cars[car_b].bomb_grace_timer <= 0.0f) {
        cars[car_b].bomb_timer       = cars[car_a].bomb_timer;
        cars[car_a].bomb_timer       = 0.0f;
        cars[car_a].bomb_grace_timer = 0.85f;
        spawn_blast_fx(ww, RV_FX_SPARK, rv_v3_lerp(cars[car_a].pos, cars[car_b].pos, 0.5f), 4, 34.0f);
        return RV_WPN_SFX_BOMB_TICK;
    }
    if (cars[car_b].bomb_timer > 0.0f && cars[car_a].bomb_timer <= 0.0f && cars[car_a].bomb_grace_timer <= 0.0f) {
        cars[car_a].bomb_timer       = cars[car_b].bomb_timer;
        cars[car_b].bomb_timer       = 0.0f;
        cars[car_b].bomb_grace_timer = 0.85f;
        spawn_blast_fx(ww, RV_FX_SPARK, rv_v3_lerp(cars[car_a].pos, cars[car_b].pos, 0.5f), 4, 34.0f);
        return RV_WPN_SFX_BOMB_TICK;
    }
    return 0;
}

uint32_t rv_weapons_update(rv_weapons_world_t *ww,
                           rv_car_state_t *cars,
                           const rv_car_params_t *params,
                           const int *racer_ranks,
                           int racer_count,
                           const rv_ncp_t *ncp,
                           float dt) {
    if (!ww || !cars || !params || racer_count <= 0) return 0;
    if (racer_count > RV_MAX_RACERS) racer_count = RV_MAX_RACERS;

    uint32_t sfx = 0;
    ww->anim_time += dt;
    ww->arc_count  = 0;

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
            if (d2 < 72.0f * 72.0f) {
                pk->respawn_timer = 5.0f;
                rv_racer_weapon_t *sl = &ww->slots[c];
                if (sl->held == RV_PWR_NONE && sl->roulette_timer <= 0.0f && cars[c].bomb_timer <= 0.0f) {
                    int rank = racer_ranks ? racer_ranks[c] : (c + 1);
                    sl->roulette_target = roll_powerup_for_rank(ww, rank, racer_count);
                    sl->roulette_show   = sl->roulette_target;
                    sl->roulette_timer  = 0.90f;
                }
                if (c == 0) sfx |= RV_WPN_SFX_PICKUP;
                break;
            }
        }
    }

    /* 2. Tick power-up roulette per racer (auto-arms Bomb upon finish!) */
    for (int c = 0; c < racer_count; ++c) {
        rv_racer_weapon_t *sl = &ww->slots[c];
        if (sl->roulette_timer > 0.0f) {
            sl->roulette_timer -= dt;
            int step = (int)(sl->roulette_timer * 15.0f);
            sl->roulette_show = (rv_powerup_t)(1 + (step % RV_PWR_COUNT));
            if (sl->roulette_timer <= 0.0f) {
                sl->roulette_timer = 0.0f;
                rv_weapons_give_powerup(ww, c, sl->roulette_target, cars);
                if (sl->roulette_target == RV_PWR_BOMB && c == 0) {
                    sfx |= RV_WPN_SFX_BOMB_TICK;
                }
            }
        }
    }

    /* 3. Tick Hot-Potato Bombs (fuse sparks on antenna + countdown + massive detonation!) */
    bool any_bomb = false;
    for (int c = 0; c < racer_count; ++c) {
        if (cars[c].bomb_timer <= 0.0f) continue;
        any_bomb = true;
        cars[c].bomb_timer -= dt;

        /* Fuse sparks streaming off the top of the burning antenna */
        if (wpn_randf(ww) < 0.45f) {
            float frac = RV_CLAMP(cars[c].bomb_timer * 0.1f, 0.0f, 1.0f);
            rv_vec3_t tip = rv_v3_add(cars[c].pos, rv_v3_scale(cars[c].down, -(16.0f + 36.0f * frac)));
            spawn_fx(ww, RV_FX_SPARK, tip,
                     rv_v3((wpn_randf(ww) - 0.5f) * 140.0f, -140.0f, (wpn_randf(ww) - 0.5f) * 140.0f),
                     16.0f, 0.22f);
        }

        if (cars[c].bomb_timer <= 0.0f) {
            cars[c].bomb_timer = 0.0f;
            /* DETONATE! Blasts carrier + any nearby bystander with huge 1/Mass impulse! */
            sfx |= apply_radial_blast(ww, cars[c].pos, 250.0f, 920.0f, 1180.0f, -1, false,
                                      cars, params, racer_count);
            sfx |= RV_WPN_SFX_BOMB_BOOM;
        }
    }
    if (any_bomb) {
        ww->bomb_tick_acc += dt;
        float interval = (cars[0].bomb_timer > 0.0f && cars[0].bomb_timer < 3.0f) ? 0.18f : 0.48f;
        if (ww->bomb_tick_acc >= interval) {
            ww->bomb_tick_acc = 0.0f;
            sfx |= RV_WPN_SFX_BOMB_TICK;
        }
    }

    /* 4. Update Electro Pulse aura -> continuous lightning zaps against nearby rivals! */
    for (int a = 0; a < racer_count; ++a) {
        if (cars[a].electro_timer <= 0.0f) continue;
        for (int b = 0; b < racer_count; ++b) {
            if (a == b) continue;
            rv_vec3_t d = rv_v3_sub(cars[b].pos, cars[a].pos);
            float d2 = d.x * d.x + d.z * d.z + d.y * d.y * 0.4f;
            if (d2 < 350.0f * 350.0f) {
                if (ww->arc_count < RV_MAX_ELECTRO_ARCS) {
                    rv_electro_arc_t *arc = &ww->arcs[ww->arc_count++];
                    arc->active = true;
                    arc->from   = rv_v3(cars[a].pos.x, cars[a].pos.y - 16.0f, cars[a].pos.z);
                    arc->to     = rv_v3(cars[b].pos.x, cars[b].pos.y - 16.0f, cars[b].pos.z);
                    arc->seed   = wpn_rand(ww) + (uint32_t)(ww->anim_time * 60.0f);
                }
                if (cars[b].turbo_timer <= 0.0f) { /* Battery gives immunity! */
                    if (cars[b].zapped_timer < 2.2f) {
                        sfx |= RV_WPN_SFX_ELECTRO;
                    }
                    cars[b].zapped_timer = 3.0f;
                }
            }
        }
    }

    /* 5. Update active Projectiles (Firework homing + .ncp collision/splash; Water Balloon .ncp bounce + splash!) */
    for (int i = 0; i < RV_MAX_PROJECTILES; ++i) {
        rv_projectile_t *pr = &ww->projectiles[i];
        if (!pr->active) continue;
        pr->life -= dt;
        if (pr->life <= 0.0f) {
            pr->active = false;
            continue;
        }

        if (pr->kind == RV_PWR_FIREWORK) {
            /* Homing toward closest opponent in forward cone within 2400u */
            int best_tgt = -1;
            float best_d2 = 2400.0f * 2400.0f;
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
                rv_vec3_t tgt_pos = rv_v3(cars[best_tgt].pos.x, cars[best_tgt].pos.y - 14.0f, cars[best_tgt].pos.z);
                rv_vec3_t desired = rv_v3_norm(rv_v3_sub(tgt_pos, pr->pos));
                float spd = rv_v3_len(pr->vel);
                rv_vec3_t new_dir = rv_v3_norm(rv_v3_lerp(vdir, desired, RV_CLAMP(6.2f * dt, 0.0f, 1.0f)));
                pr->vel = rv_v3_scale(new_dir, spd);
            }
            /* Bright rocket spark trail */
            pr->trail_acc += dt;
            if (pr->trail_acc >= 0.032f) {
                pr->trail_acc = 0.0f;
                spawn_fx(ww, RV_FX_SPARK, pr->pos, rv_v3_scale(pr->vel, -0.08f), 20.0f, 0.22f);
            }
        } else {
            /* Water Balloon gravity parabola */
            pr->vel.y += 1500.0f * dt;
        }

        /* 3-substep motion prevents high-speed 3600+ u/s rockets tunneling through cars or thin walls! */
        float sub_dt = dt * (1.0f / 3.0f);
        bool exploded = false;
        for (int sub = 0; sub < 3 && !exploded; ++sub) {
            pr->pos = rv_v3_mad(pr->pos, pr->vel, sub_dt);

            /* Check .ncp track floor/wall collision */
            rv_vec3_t hit_n;
            float hit_pen = 0.0f;
            float pr_rad = (pr->kind == RV_PWR_WBALLOON) ? 16.0f : 12.0f;
            if (ncp && rv_ncp_sphere_query(ncp, pr->pos, pr_rad, &hit_n, &hit_pen)) {
                pr->pos = rv_v3_mad(pr->pos, hit_n, hit_pen + 1.0f);
                float vn = rv_v3_dot(pr->vel, hit_n);
                if (pr->kind == RV_PWR_WBALLOON) {
                    if (pr->bounces < 1 && vn < 0.0f) {
                        /* Authentic Re-Volt Water Balloon: bounces ONCE off road/wall, bursts on 2nd hit! */
                        pr->vel = rv_v3_mad(pr->vel, hit_n, -1.68f * vn);
                        pr->vel.x *= 0.85f;
                        pr->vel.z *= 0.85f;
                        pr->bounces++;
                        spawn_fx(ww, RV_FX_WATER_SPLASH, pr->pos, rv_v3(0.0f, -90.0f, 0.0f), 28.0f, 0.20f);
                    } else {
                        exploded = true;
                        sfx |= apply_radial_blast(ww, pr->pos, 185.0f, 480.0f, 640.0f, pr->owner, true,
                                                  cars, params, racer_count);
                    }
                } else {
                    /* Firework hits floor or steep wall: glance off shallow ground, detonate on steep wall! */
                    if (hit_n.y < -0.55f && vn < 0.0f) {
                        /* Skim along road/ramp slope so fireworks climb hills! */
                        pr->vel = rv_v3_mad(pr->vel, hit_n, -1.05f * vn);
                    } else {
                        exploded = true;
                        sfx |= apply_radial_blast(ww, pr->pos, 195.0f, 880.0f, 980.0f, pr->owner, false,
                                                  cars, params, racer_count);
                    }
                }
            }
            if (exploded) break;

            /* Check direct hit against any opponent car */
            for (int c = 0; c < racer_count; ++c) {
                if (c == pr->owner) continue;
                rv_vec3_t d = rv_v3_sub(cars[c].pos, pr->pos);
                if (rv_v3_len_sq(d) < 66.0f * 66.0f) {
                    exploded = true;
                    if (pr->kind == RV_PWR_FIREWORK) {
                        sfx |= apply_radial_blast(ww, pr->pos, 195.0f, 920.0f, 1020.0f, pr->owner, false,
                                                  cars, params, racer_count);
                    } else {
                        sfx |= apply_radial_blast(ww, pr->pos, 185.0f, 520.0f, 680.0f, pr->owner, true,
                                                  cars, params, racer_count);
                    }
                    break;
                }
            }
        }
        if (exploded) {
            pr->active = false;
        }
    }

    /* 6. Update traveling Shockwaves (ground-hugging blue pulse wave bouncing off .ncp walls!) */
    for (int i = 0; i < RV_MAX_SHOCKWAVES; ++i) {
        rv_shockwave_t *sw = &ww->shockwaves[i];
        if (!sw->active) continue;
        sw->life -= dt;
        if (sw->life <= 0.0f) {
            sw->active = false;
            continue;
        }

        /* Gravity keeps wave hugging downhill/uphill road + bounces off walls */
        sw->vel.y += 1400.0f * dt;
        sw->pos = rv_v3_mad(sw->pos, sw->vel, dt);

        rv_vec3_t hit_n;
        float hit_pen = 0.0f;
        if (ncp && rv_ncp_sphere_query(ncp, sw->pos, 26.0f, &hit_n, &hit_pen)) {
            sw->pos = rv_v3_mad(sw->pos, hit_n, hit_pen);
            float vn = rv_v3_dot(sw->vel, hit_n);
            if (vn < 0.0f) {
                if (hit_n.y < -0.5f) {
                    /* Glide smoothly over road/ramps */
                    sw->vel = rv_v3_mad(sw->vel, hit_n, -1.0f * vn);
                } else {
                    /* Ricochet cleanly off walls to follow corridors! */
                    sw->vel = rv_v3_mad(sw->vel, hit_n, -2.0f * vn);
                }
            }
        }

        if (wpn_randf(ww) < 0.45f) {
            spawn_fx(ww, RV_FX_ELECTRIC, sw->pos, rv_v3(0.0f, -80.0f, 0.0f), 32.0f, 0.18f);
        }

        for (int c = 0; c < racer_count; ++c) {
            if (sw->hit_car[c]) continue;
            rv_vec3_t d = rv_v3_sub(cars[c].pos, sw->pos);
            float dist = sqrtf(d.x * d.x + d.z * d.z + d.y * d.y * 0.35f);
            if (dist <= sw->radius) {
                sw->hit_car[c] = true;
                rv_vec3_t rdir = (dist > 2.0f) ? rv_v3_norm(rv_v3(d.x, 0.0f, d.z)) : rv_v3(0.0f, 0.0f, 1.0f);
                rv_vec3_t imp  = rv_v3(rdir.x * 680.0f, -1040.0f, rdir.z * 680.0f);
                rv_vec3_t off  = rv_v3(rdir.z * 24.0f, 12.0f, -rdir.x * 24.0f);
                rv_car_apply_impulse(&cars[c], &params[c], imp, off);
                spawn_blast_fx(ww, RV_FX_ELECTRIC, cars[c].pos, 4, 48.0f);
                sfx |= RV_WPN_SFX_HIT;
            }
        }
    }

    /* 7. Update rolling steel Ball Bearings (real .ncp gravity, rolling & heavy car knockouts!) */
    for (int i = 0; i < RV_MAX_BALLS; ++i) {
        rv_ball_bearing_t *b = &ww->balls[i];
        if (!b->active) continue;
        b->life -= dt;
        if (b->arm_timer > 0.0f) b->arm_timer -= dt;
        if (b->life <= 0.0f) {
            b->active = false;
            continue;
        }

        b->vel.y += 2200.0f * dt;
        b->pos = rv_v3_mad(b->pos, b->vel, dt);
        b->roll_angle += rv_v3_len(rv_v3(b->vel.x, 0.0f, b->vel.z)) * dt * 0.035f;

        rv_vec3_t hit_n;
        float hit_pen = 0.0f;
        if (ncp && rv_ncp_sphere_query(ncp, b->pos, 26.0f, &hit_n, &hit_pen)) {
            b->pos = rv_v3_mad(b->pos, hit_n, hit_pen);
            float vn = rv_v3_dot(b->vel, hit_n);
            if (vn < 0.0f) {
                float bounce = (hit_n.y < -0.5f) ? 1.25f : 1.75f;
                b->vel = rv_v3_mad(b->vel, hit_n, -bounce * vn);
            }
            /* Gentle rolling friction */
            b->vel.x *= (1.0f - 0.18f * dt);
            b->vel.z *= (1.0f - 0.18f * dt);
        }

        for (int c = 0; c < racer_count; ++c) {
            if (c == b->owner && b->arm_timer > 0.0f) continue;
            rv_vec3_t d = rv_v3_sub(cars[c].pos, b->pos);
            float d2 = d.x * d.x + d.z * d.z + d.y * d.y * 0.5f;
            if (d2 < 68.0f * 68.0f) {
                rv_vec3_t dir = (d2 > 1.0f) ? rv_v3_norm(rv_v3(d.x, 0.0f, d.z)) : rv_v3(1.0f, 0.0f, 0.0f);
                rv_vec3_t imp = rv_v3(dir.x * 940.0f, -520.0f, dir.z * 940.0f);
                rv_vec3_t off = rv_v3(dir.z * 16.0f, 6.0f, -dir.x * 16.0f);
                rv_car_apply_impulse(&cars[c], &params[c], imp, off);
                /* Steel ball recoils slightly */
                b->vel = rv_v3_mad(b->vel, dir, -280.0f);
                b->arm_timer = 0.25f;
                spawn_blast_fx(ww, RV_FX_SPARK, b->pos, 4, 30.0f);
                sfx |= RV_WPN_SFX_HIT;
            }
        }
    }

    /* 8. Update Clone Pick Ups (decoy lightning bolt -> explodes like a Bomb!) */
    for (int i = 0; i < RV_MAX_CLONES; ++i) {
        rv_clone_node_t *cl = &ww->clones[i];
        if (!cl->active) continue;
        cl->life -= dt;
        cl->spin_phase += 3.2f * dt;
        if (cl->spin_phase > RV_TWO_PI) cl->spin_phase -= RV_TWO_PI;
        if (cl->arm_timer > 0.0f) cl->arm_timer -= dt;
        if (cl->life <= 0.0f) {
            cl->active = false;
            continue;
        }

        for (int c = 0; c < racer_count; ++c) {
            if (c == cl->owner && cl->arm_timer > 0.0f) continue;
            rv_vec3_t d = rv_v3_sub(cars[c].pos, cl->pos);
            float d2 = d.x * d.x + d.z * d.z + d.y * d.y * 0.5f;
            if (d2 < 68.0f * 68.0f) {
                cl->active = false;
                if (cars[c].bomb_timer > 0.0f) {
                    cars[c].bomb_timer = 0.0f; /* Hitting a Clone while carrying Bomb = instant boom! */
                }
                sfx |= apply_radial_blast(ww, cl->pos, 220.0f, 880.0f, 1080.0f, -1, false,
                                          cars, params, racer_count);
                sfx |= RV_WPN_SFX_BOMB_BOOM;
                break;
            }
        }
    }

    /* 9. Update active Oil Slicks */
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
            rv_vec3_t d = rv_v3_sub(cars[c].pos, oil->pos);
            if (fabsf(d.y) < 42.0f && (d.x * d.x + d.z * d.z) < 56.0f * 56.0f) {
                cars[c].oil_spin_timer = 1.70f;
                sfx |= RV_WPN_SFX_OIL;
            }
        }
    }

    /* 10. Tick lightweight FX particles (explosions, water splashes, spark trails) */
    for (int i = 0; i < RV_MAX_FX_PARTICLES; ++i) {
        rv_fx_particle_t *p = &ww->particles[i];
        if (!p->active) continue;
        p->age += dt;
        if (p->age >= p->max_age) {
            p->active = false;
            continue;
        }
        if (p->kind == RV_FX_WATER_SPLASH || p->kind == RV_FX_SPARK) {
            p->vel.y += 950.0f * dt;
        }
        p->pos = rv_v3_mad(p->pos, p->vel, dt);
    }

    return sfx;
}

bool rv_weapons_ai_should_fire(const rv_weapons_world_t *ww,
                               int ai_idx,
                               const rv_car_state_t *cars,
                               int racer_count) {
    if (!ww || !cars || ai_idx < 0 || ai_idx >= racer_count) return false;
    const rv_racer_weapon_t *sl = &ww->slots[ai_idx];
    if (sl->roulette_timer > 0.0f || sl->held == RV_PWR_NONE || sl->ammo <= 0) return false;

    /* Use instant self-buffs & Global Star immediately! */
    if (sl->held == RV_PWR_BATTERY || sl->held == RV_PWR_GLOBAL_STAR) return true;

    const rv_car_state_t *me = &cars[ai_idx];
    for (int c = 0; c < racer_count; ++c) {
        if (c == ai_idx) continue;
        rv_vec3_t to_c = rv_v3_sub(cars[c].pos, me->pos);
        float dist  = rv_v3_len(to_c);
        float fwd_d = rv_v3_dot(to_c, me->fwd);

        if (sl->held == RV_PWR_ELECTRO && dist < 420.0f) return true;
        if ((sl->held == RV_PWR_OIL || sl->held == RV_PWR_CLONE || sl->held == RV_PWR_BALL) &&
            fwd_d < -50.0f && dist < 520.0f) {
            return true;
        }
        if (sl->held == RV_PWR_SHOCKWAVE && fwd_d > 60.0f && dist < 950.0f) return true;
        if ((sl->held == RV_PWR_FIREWORK || sl->held == RV_PWR_FIREWORK_PACK || sl->held == RV_PWR_WBALLOON) &&
            fwd_d > 80.0f && dist < 1100.0f) {
            return true;
        }
    }
    return false;
}
