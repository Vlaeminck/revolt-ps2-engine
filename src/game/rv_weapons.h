#ifndef RV_WEAPONS_H
#define RV_WEAPONS_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"
#include "physics/rv_physics.h"

#define RV_MAX_RACERS       8
#define RV_MAX_PICKUPS      64
#define RV_MAX_CLONES       12
#define RV_MAX_PROJECTILES  18
#define RV_MAX_BALLS        8
#define RV_MAX_OILS         10
#define RV_MAX_SHOCKWAVES   6
#define RV_MAX_FX_PARTICLES 48
#define RV_MAX_ELECTRO_ARCS 8

/* All 11 Official Re-Volt Race Pickups (revolt.fandom.com/wiki/Category:Pickups + Fxpage2.BMP) */
typedef enum {
    RV_PWR_NONE          = 0,
    RV_PWR_BATTERY       = 1,  /* Orange 3D body aura: +38% speed/grip, 6.0s, blocks Electro/Star */
    RV_PWR_FIREWORK      = 2,  /* 1x Homing rocket + lock-on + .ncp splash blast (1/Mass) */
    RV_PWR_FIREWORK_PACK = 3,  /* 3x Homing rockets */
    RV_PWR_WBALLOON      = 4,  /* 3x Water Balloons: parabolic + 1 .ncp bounce + splash slow */
    RV_PWR_SHOCKWAVE     = 5,  /* Traveling blue electrical pulse wave forward along track */
    RV_PWR_OIL           = 6,  /* Dark iridescent oil puddle behind car (forced spinout) */
    RV_PWR_ELECTRO       = 7,  /* Blue 3D body aura (10s): zaps nearby cars (3s motor cut) */
    RV_PWR_BALL          = 8,  /* Heavy rolling steel Ball Bearing (models/ball.m, .ncp physics) */
    RV_PWR_CLONE         = 9,  /* Decoy pickup trap (models/pickup.m) -> explodes like a Bomb! */
    RV_PWR_BOMB          = 10, /* Hot-Potato Bomb: auto-arms 10s, passable by bump, big blast! */
    RV_PWR_GLOBAL_STAR   = 11, /* Global Star Pulse: cuts motor (3s) of ALL other cars on track! */
    RV_PWR_COUNT         = 11
} rv_powerup_t;

typedef enum {
    RV_FX_EXPLOSION    = 0, /* Fiery orange blast (Firework / Bomb / Clone) */
    RV_FX_WATER_SPLASH = 1, /* Blue water burst (Water Balloon) */
    RV_FX_SPARK        = 2, /* Rocket flame trail / Bomb fuse sparks */
    RV_FX_ELECTRIC     = 3  /* Blue electric spark flash (Electro Pulse / Shockwave / Global Star) */
} rv_fx_kind_t;

typedef struct {
    rv_vec3_t pos;
    float     respawn_timer; /* <=0 means active & collectible */
    float     spin_phase;
} rv_pickup_node_t;

typedef struct {
    bool      active;
    int       owner;
    rv_vec3_t pos;
    float     arm_timer;     /* Brief grace period so dropper doesn't self-detonate */
    float     life;
    float     spin_phase;
} rv_clone_node_t;

typedef struct {
    bool         active;
    rv_powerup_t kind;       /* RV_PWR_FIREWORK or RV_PWR_WBALLOON */
    int          owner;
    rv_vec3_t    pos;
    rv_vec3_t    vel;
    float        life;
    int          bounces;    /* Water balloon bounces once off .ncp before bursting */
    float        trail_acc;  /* Accumulator for rocket spark trail */
} rv_projectile_t;

typedef struct {
    bool      active;
    int       owner;
    rv_vec3_t pos;
    rv_vec3_t vel;
    float     life;
    float     arm_timer;
    float     roll_angle;
} rv_ball_bearing_t;

typedef struct {
    bool      active;
    int       owner;
    rv_vec3_t pos;
    rv_vec3_t normal;
    float     life;
    float     arm_timer;
} rv_oil_slick_t;

typedef struct {
    bool      active;
    int       owner;
    rv_vec3_t pos;
    rv_vec3_t vel;           /* Travels forward along track & bounces off .ncp walls! */
    float     radius;        /* Pulsing blast/wave radius */
    float     life;
    bool      hit_car[RV_MAX_RACERS];
} rv_shockwave_t;

typedef struct {
    bool         active;
    rv_fx_kind_t kind;
    rv_vec3_t    pos;
    rv_vec3_t    vel;
    float        size;
    float        age;
    float        max_age;
} rv_fx_particle_t;

typedef struct {
    bool      active;
    rv_vec3_t from;
    rv_vec3_t to;
    uint32_t  seed;
} rv_electro_arc_t;

typedef struct {
    rv_powerup_t held;
    int          ammo;           /* 1 for single-use, 3 for Firework Pack & Water Balloon Pack */
    rv_powerup_t roulette_target;
    rv_powerup_t roulette_show;
    float        roulette_timer;
} rv_racer_weapon_t;

/* SFX event bitmask returned from rv_weapons_fire / rv_weapons_update */
enum {
    RV_WPN_SFX_PICKUP    = (1u << 0),
    RV_WPN_SFX_FIRE      = (1u << 1),
    RV_WPN_SFX_HIT       = (1u << 2),
    RV_WPN_SFX_TURBO     = (1u << 3),
    RV_WPN_SFX_SHOCKWAVE = (1u << 4),
    RV_WPN_SFX_OIL       = (1u << 5),
    RV_WPN_SFX_ELECTRO   = (1u << 6),
    RV_WPN_SFX_BOMB_TICK = (1u << 7),
    RV_WPN_SFX_BOMB_BOOM = (1u << 8)
};

typedef struct {
    rv_pickup_node_t  pickups[RV_MAX_PICKUPS];
    int               pickup_count;
    rv_clone_node_t   clones[RV_MAX_CLONES];
    rv_racer_weapon_t slots[RV_MAX_RACERS];
    rv_projectile_t   projectiles[RV_MAX_PROJECTILES];
    rv_ball_bearing_t balls[RV_MAX_BALLS];
    rv_oil_slick_t    oils[RV_MAX_OILS];
    rv_shockwave_t    shockwaves[RV_MAX_SHOCKWAVES];
    rv_fx_particle_t  particles[RV_MAX_FX_PARTICLES];
    int               particle_cursor;
    rv_electro_arc_t  arcs[RV_MAX_ELECTRO_ARCS];
    int               arc_count;
    uint32_t          rng;
    float             anim_time;
    float             bomb_tick_acc;
} rv_weapons_world_t;

void rv_weapons_init(rv_weapons_world_t *ww, const rv_fob_t *fob);

/* Give a specific power-up immediately (used for deterministic tests & optional debug cycling) */
void rv_weapons_give_powerup(rv_weapons_world_t *ww,
                             int racer_idx,
                             rv_powerup_t pwr,
                             rv_car_state_t *cars);

/* Trigger held power-up for racer `racer_idx`. `fire_back` throws Water Balloon / Ball backward. */
uint32_t rv_weapons_fire(rv_weapons_world_t *ww,
                         int racer_idx,
                         rv_car_state_t *cars,
                         const rv_car_params_t *params,
                         int racer_count,
                         bool fire_back);

/* Handle Hot-Potato Bomb transfer when two cars collide! Returns RV_WPN_SFX_* if transferred. */
uint32_t rv_weapons_on_car_bump(rv_weapons_world_t *ww,
                                int car_a,
                                int car_b,
                                rv_car_state_t *cars);

/* Step all 11 pickups, roulette, projectiles, balls, clones, shockwaves, bombs & FX particles.
 * `racer_ranks` (optional, 1..racer_count) drives authentic position-weighted pickup odds. */
uint32_t rv_weapons_update(rv_weapons_world_t *ww,
                           rv_car_state_t *cars,
                           const rv_car_params_t *params,
                           const int *racer_ranks,
                           int racer_count,
                           const rv_ncp_t *ncp,
                           float dt);

/* Find best opponent ahead within Firework lock-on cone (returns racer idx or -1). */
int rv_weapons_find_lock_target(const rv_car_state_t *cars,
                                int owner_idx,
                                int racer_count);

/* Decide if an AI racer should fire its currently held power-up */
bool rv_weapons_ai_should_fire(const rv_weapons_world_t *ww,
                               int ai_idx,
                               const rv_car_state_t *cars,
                               int racer_count);

const char *rv_powerup_name(rv_powerup_t p);

#endif /* RV_WEAPONS_H */
