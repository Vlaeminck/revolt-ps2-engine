#ifndef RV_PHYSICS_H
#define RV_PHYSICS_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"

typedef struct {
    const rv_fin_t *fin;
    const rv_ncp_t *ncps;
    int             ncp_count;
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
    int       grounded_count;

    uint32_t  surface_material;
    float     speed_units;       /* signed forward speed along car->fwd (units/s) */
    float     speed_mph;
    float     engine_rpm_norm;   /* [0.0f .. 1.0f] for audio & HUD */
    float     collision_impulse; /* peak collision hit this frame for SFX */
    rv_vec3_t ground_normal;     /* averaged contact normal (-Y = flat up) */
    rv_vec3_t safe_pos;
    float     safe_yaw;
    float     air_timer;
    rv_handling_mode_t handling_mode;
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

/* Build world transform matrices for body and each wheel [0..3] */
void rv_car_build_body_matrix(const rv_car_state_t *car, rv_mat4_t *out);
void rv_car_build_wheel_matrix(const rv_car_state_t *car,
                               const rv_car_params_t *params,
                               int wheel_idx,
                               rv_mat4_t *out);

/* Smooth third-person chase camera with anti-wall pullback, subtle pipe bank & rear-view */
void rv_chase_cam_update(rv_chase_cam_t *cam,
                         const rv_car_state_t *car,
                         const rv_ncp_t *ncp,
                         const rv_inst_colliders_t *inst_cols,
                         int mode,
                         bool look_back,
                         float dt);

const char *rv_material_name(uint32_t mat);

#endif /* RV_PHYSICS_H */
