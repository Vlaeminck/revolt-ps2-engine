#ifndef RV_AI_H
#define RV_AI_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"
#include "physics/rv_physics.h"

typedef struct {
    int16_t cur_node;
    float   lane_bias;      /* Lateral offset from racing_line [-0.18..+0.18] */
    float   stuck_timer;
    float   reverse_timer;
    float   flipped_timer;
    float   skill_scale;    /* [0.85..1.02] slight personality variation */
    int     stuck_strikes;  /* If stuck repeatedly, gently recover onto racing line */
    int     lap_num;
    int     nodes_passed;
    float   prev_start_dist;
} rv_ai_driver_t;

void rv_ai_init(rv_ai_driver_t *ai,
                const rv_fan_t *fan,
                rv_vec3_t start_pos,
                float lane_bias,
                float skill_scale);

/* Generates standard rv_car_input_t fed into the exact same 6-DOF rv_car_step()! */
void rv_ai_update(rv_ai_driver_t *ai,
                  rv_car_state_t *car,
                  const rv_fan_t *fan,
                  float dt,
                  rv_car_input_t *out_in);

/* Nearest .fan node index for any car (used for live race position 1/8) */
int16_t rv_fan_find_nearest(const rv_fan_t *fan, rv_vec3_t pos, int16_t hint_node);

/* Progress along track [0..total_dist] using exact start_dist (handles non-sequential .fan IDs!) */
float rv_fan_node_progress(const rv_fan_t *fan, int16_t node_idx);

/* Elastic 6-DOF car-vs-car collision using rv_car_apply_impulse (1/m_A + 1/m_B) */
bool rv_cars_resolve_collision(rv_car_state_t *a, const rv_car_params_t *pa,
                               rv_car_state_t *b, const rv_car_params_t *pb);

#endif /* RV_AI_H */
