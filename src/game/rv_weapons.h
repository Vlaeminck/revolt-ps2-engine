#ifndef RV_WEAPONS_H
#define RV_WEAPONS_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"
#include "physics/rv_physics.h"

#define RV_MAX_RACERS      8
#define RV_MAX_PICKUPS     64
#define RV_MAX_PROJECTILES 12
#define RV_MAX_OILS        10
#define RV_MAX_SHOCKWAVES  6

typedef enum {
    RV_PWR_NONE      = 0,
    RV_PWR_BATTERY   = 1, /* Turbo boost (+38% speed, 3.5s) */
    RV_PWR_FIREWORK  = 2, /* Homing rocket (1/Mass blast + tumble) */
    RV_PWR_WBALLOON  = 3, /* Parabolic water balloon (heavy slow + spin) */
    RV_PWR_OIL       = 4, /* Oil slick trap behind car */
    RV_PWR_SHOCKWAVE = 5, /* Expanding 360 pulse (1/Mass launch) */
    RV_PWR_STAR      = 6  /* Star shield invulnerability (5.0s) */
} rv_powerup_t;

typedef struct {
    rv_vec3_t pos;
    float     respawn_timer; /* <=0 means active & collectible */
    float     spin_phase;
} rv_pickup_node_t;

typedef struct {
    bool         active;
    rv_powerup_t kind;     /* RV_PWR_FIREWORK or RV_PWR_WBALLOON */
    int          owner;    /* Racer index [0..RV_MAX_RACERS-1] */
    rv_vec3_t    pos;
    rv_vec3_t    vel;
    float        life;
} rv_projectile_t;

typedef struct {
    bool      active;
    int       owner;
    rv_vec3_t pos;
    rv_vec3_t normal;
    float     life;
    float     arm_timer;   /* Brief grace period so dropper doesn't self-hit */
} rv_oil_slick_t;

typedef struct {
    bool      active;
    int       owner;
    rv_vec3_t pos;
    float     radius;
    float     max_radius;
    float     life;
    bool      hit_car[RV_MAX_RACERS];
} rv_shockwave_t;

typedef struct {
    rv_powerup_t held;
    rv_powerup_t roulette_target;
    rv_powerup_t roulette_show;
    float        roulette_timer;
} rv_racer_weapon_t;

/* SFX event bitmask returned from rv_weapons_update() */
enum {
    RV_WPN_SFX_PICKUP    = (1u << 0),
    RV_WPN_SFX_FIRE      = (1u << 1),
    RV_WPN_SFX_HIT       = (1u << 2),
    RV_WPN_SFX_TURBO     = (1u << 3),
    RV_WPN_SFX_SHOCKWAVE = (1u << 4),
    RV_WPN_SFX_OIL       = (1u << 5)
};

typedef struct {
    rv_pickup_node_t  pickups[RV_MAX_PICKUPS];
    int               pickup_count;
    rv_racer_weapon_t slots[RV_MAX_RACERS];
    rv_projectile_t   projectiles[RV_MAX_PROJECTILES];
    rv_oil_slick_t    oils[RV_MAX_OILS];
    rv_shockwave_t    shockwaves[RV_MAX_SHOCKWAVES];
    uint32_t          rng;
    float             anim_time;
} rv_weapons_world_t;

void rv_weapons_init(rv_weapons_world_t *ww, const rv_fob_t *fob);

/* Trigger held power-up for racer `racer_idx`. Returns RV_WPN_SFX_* mask. */
uint32_t rv_weapons_fire(rv_weapons_world_t *ww,
                         int racer_idx,
                         rv_car_state_t *cars,
                         const rv_car_params_t *params,
                         int racer_count);

/* Step pickups, roulette, projectiles, oil slicks & shockwaves for all racers. */
uint32_t rv_weapons_update(rv_weapons_world_t *ww,
                           rv_car_state_t *cars,
                           const rv_car_params_t *params,
                           int racer_count,
                           const rv_ncp_t *ncp,
                           float dt);

/* Decide if an AI racer should fire its currently held power-up */
bool rv_weapons_ai_should_fire(const rv_weapons_world_t *ww,
                               int ai_idx,
                               const rv_car_state_t *cars,
                               int racer_count);

const char *rv_powerup_name(rv_powerup_t p);

#endif /* RV_WEAPONS_H */
