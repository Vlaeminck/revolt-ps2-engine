#ifndef RV_PHYSICS_H
#define RV_PHYSICS_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"

typedef struct {
    const rv_fin_t *fin;
    const rv_ncp_t *ncps;
    int             ncp_count;
} rv_inst_colliders_t;

typedef struct {
    float throttle;    /* [0.0f .. 1.0f] */
    float brake;       /* [0.0f .. 1.0f] (brakes then reverses) */
    float steer;       /* [-1.0f left .. +1.0f right] */
    bool  handbrake;
    bool  reset_car;
} rv_car_input_t;

typedef struct {
    rv_vec3_t pos;
    rv_vec3_t vel;
    float     yaw;               /* radians; 0 = +Z forward */
    float     pitch;             /* radians; nose up/down */
    float     roll;              /* radians; terrain tilt + body roll in turns */
    float     ang_vel_y;
    float     steer_angle;       /* front wheel steer radians */
    float     wheel_spin;        /* cumulative wheel roll radians */
    float     wheel_comp[4];     /* suspension compression [0..max_pos] */
    bool      wheel_grounded[4];
    int       grounded_count;
    uint32_t  surface_material;
    float     speed_units;       /* signed forward speed in Re-Volt units/s */
    float     speed_mph;
    float     engine_rpm_norm;   /* [0.0f .. 1.0f] for audio & HUD */
    float     collision_impulse; /* peak collision hit this step for SFX */
    rv_vec3_t ground_normal;     /* smoothed surface normal (-Y = flat up) */
    rv_vec3_t safe_pos;
    float     safe_yaw;
    float     air_timer;
} rv_car_state_t;

typedef struct {
    rv_vec3_t eye;
    rv_vec3_t target;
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

/* Smooth third-person chase camera with anti-wall pullback */
void rv_chase_cam_update(rv_chase_cam_t *cam,
                         const rv_car_state_t *car,
                         const rv_ncp_t *ncp,
                         const rv_inst_colliders_t *inst_cols,
                         int mode,
                         float dt);

const char *rv_material_name(uint32_t mat);

#endif /* RV_PHYSICS_H */
