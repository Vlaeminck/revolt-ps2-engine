#ifndef RV_PHYSICS_H
#define RV_PHYSICS_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"

typedef struct {
    const rv_fin_t *fin;
    const rv_ncp_t *ncps;
    int             ncp_count;
    const int32_t  *solid_indices; /* Pre-filtered .fin indices with valid .ncp (skips non-solid props!) */
    int             solid_count;
} rv_inst_colliders_t;

typedef enum {
    RV_HANDLING_ARCADE     = 0,
    RV_HANDLING_SIMULATION = 1
} rv_handling_mode_t;

typedef struct {
    float throttle;    /* [0.0f .. 1.0f] */
    float brake;       /* [0.0f .. 1.0f] (brakes then reverses) */
    float steer;       /* [-1.0f left .. +1.0f right] */
    bool  handbrake;
    bool  flip_car;    /* Manual flip upright in place (or recover to safe_pos) */
    bool  reset_car;   /* Hard reset to safe_pos */
} rv_car_input_t;

typedef struct {
    /* 6-DOF rigid-body state (Re-Volt convention: +X right, +Y down, +Z forward) */
    rv_vec3_t pos;
    rv_vec3_t vel;
    rv_vec3_t right;             /* Orthonormal 3x3 orientation basis column 0 (+X local) */
    rv_vec3_t down;              /* Orthonormal 3x3 orientation basis column 1 (+Y local) */
    rv_vec3_t fwd;               /* Orthonormal 3x3 orientation basis column 2 (+Z local) */
    rv_vec3_t ang_vel;           /* 3D angular velocity (rad/s) in world space */

    /* Derived Euler readouts (kept updated for HUD, camera, and regression tests) */
    float     yaw;               /* radians; 0 = +Z forward */
    float     pitch;             /* radians; >0 = nose up */
    float     roll;              /* radians; >0 = right side down */
    float     ang_vel_y;

    /* Per-wheel independent spring-damper state */
    float     steer_angle;       /* front wheel steer radians */
    float     wheel_spin;        /* cumulative wheel roll radians */
    float     wheel_comp[4];     /* current suspension compression [0..travel] */
    float     wheel_prev_comp[4];/* previous substep compression for damper */
    float     wheel_load[4];     /* current normal force F_susp on each wheel */
    bool      wheel_grounded[4];
    rv_vec3_t wheel_hit_pos[4];  /* exact 3D ground contact patch for skidmarks */
    rv_vec3_t wheel_hit_norm[4]; /* ground normal at each wheel */
    float     wheel_slip[4];     /* [0..1] dynamic tire slip intensity (cornering + braking + drift) */
    uint32_t  wheel_mat[4];      /* surface material under each wheel */
    int       grounded_count;

    uint32_t  surface_material;
    float     speed_units;       /* signed forward speed along car->fwd (units/s) */
    float     speed_mph;
    float     engine_rpm_norm;   /* [0.0f .. 1.0f] for audio & HUD */
    float     glow_rpm;          /* [0.0f .. 1.0f] nitro/glow spool state for Class 1 cars */
    float     collision_impulse; /* peak collision hit this frame for SFX */
    rv_vec3_t ground_normal;     /* averaged contact normal (-Y = flat up) */
    rv_vec3_t safe_pos;
    float     safe_yaw;
    float     air_timer;
    rv_handling_mode_t handling_mode;
    bool      is_ai_lod;         /* true for AI cars: 120 Hz (2x substeps) + lean hull (~4x faster!) */

    /* Animated manual flip (Triangle), power-up timers & visual sub-parts */
    float     flip_anim_timer;   /* >0 while executing physics-driven roll-righting hop */
    float     flip_anim_dir;     /* +1 or -1 roll direction */
    float     turbo_timer;       /* >0 Battery Turbo active (orange 3D body aura + speed + zap immune!) */
    float     oil_spin_timer;    /* >0 Oil Slick spinout active */
    float     shield_timer;      /* >0 brief invulnerability / legacy shield */
    float     electro_timer;     /* >0 Electro Pulse active (10s blue 3D body aura, zaps nearby cars!) */
    float     zapped_timer;      /* >0 Power cut / stalled by Electro Pulse or Global Star (3s) */
    float     water_slow_timer;  /* >0 Drenched by Water Balloon (reduced grip & top speed) */
    float     bomb_timer;        /* >0 Active Hot-Potato Bomb countdown (10s -> explodes at 0!) */
    float     bomb_grace_timer;  /* >0 Brief immunity after passing bomb so victim can't instant-return */
    float     star_flash_timer;  /* >0 Golden aura burst when firing Global Star */
    float     spinner_angle;     /* radians for SPINNER (Sarge radar, Clockwork key) */

    /* Flexible RC whip antenna pendulum-spring state (chassis local XZ deflection) */
    rv_vec3_t prev_vel;
    float     aerial_bend_x;
    float     aerial_bend_z;
    float     aerial_vel_x;
    float     aerial_vel_z;
} rv_car_state_t;

typedef struct {
    rv_vec3_t eye;
    rv_vec3_t target;
    rv_vec3_t up_down_hint;      /* Smoothed down-hint for subtle pipe bank feel */
    bool      initialized;
} rv_chase_cam_t;

void rv_car_reset(rv_car_state_t *car, rv_vec3_t start_pos, float start_rot_turns);
void rv_car_step(rv_car_state_t *car,
                 const rv_car_params_t *params,
                 const rv_ncp_t *ncp,
                 const rv_inst_colliders_t *inst_cols,
                 const rv_car_input_t *in,
                 float dt);

/* Apply an external 6-DOF linear + angular impulse scaled by 1/Mass and I^-1 */
void rv_car_apply_impulse(rv_car_state_t *car,
                          const rv_car_params_t *params,
                          rv_vec3_t impulse_world,
                          rv_vec3_t hit_offset_world);

/* Build world transform matrices for body, wheels, axles, springs, pins, spinner & flexible aerial */
void rv_car_build_body_matrix(const rv_car_state_t *car, rv_mat4_t *out);
void rv_car_build_wheel_matrix(const rv_car_state_t *car,
                               const rv_car_params_t *params,
                               int wheel_idx,
                               rv_mat4_t *out);
bool rv_car_build_axle_matrix(const rv_car_state_t *car,
                              const rv_car_params_t *params,
                              int wheel_idx,
                              rv_mat4_t *out);
bool rv_car_build_spring_matrix(const rv_car_state_t *car,
                                const rv_car_params_t *params,
                                int wheel_idx,
                                rv_mat4_t *out);
bool rv_car_build_pin_matrix(const rv_car_state_t *car,
                             const rv_car_params_t *params,
                             int wheel_idx,
                             rv_mat4_t *out);
bool rv_car_build_spinner_matrix(const rv_car_state_t *car,
                                 const rv_car_params_t *params,
                                 rv_mat4_t *out);
bool rv_car_build_aerial_matrices(const rv_car_state_t *car,
                                  const rv_car_params_t *params,
                                  rv_mat4_t seg_out[3],
                                  rv_mat4_t *tip_out);

/* Smooth third-person chase camera with anti-wall pullback, subtle pipe bank & rear-view */
void rv_chase_cam_update(rv_chase_cam_t *cam,
                         const rv_car_state_t *car,
                         const rv_ncp_t *ncp,
                         const rv_inst_colliders_t *inst_cols,
                         int mode,
                         bool look_back,
                         float dt);

const char *rv_material_name(uint32_t mat);

/* Fast spatial-grid sphere collision test against track .ncp (for projectiles, balls & shockwaves) */
bool rv_ncp_sphere_query(const rv_ncp_t *ncp,
                         rv_vec3_t pos,
                         float radius,
                         rv_vec3_t *out_normal,
                         float *out_pen);

#endif /* RV_PHYSICS_H */
