#ifndef RV_PROFILER_H
#define RV_PROFILER_H

#include "common/rv_types.h"

/* Real-time PS2 Emotion Engine / GS / GIF DMA Hardware Telemetry Snapshot */
typedef struct {
    float    phys_ms;       /* 6-DOF physics + AI + weapons + car-vs-car collisions */
    float    render_ee_ms;  /* EE BigCubes/prop/car culling + 3D transform + clipping */
    float    audio_ms;      /* SPU2 audsrv synth */
    float    gs_exec_ms;    /* gsKit_queue_exec() DMA kick */
    float    vsync_wait_ms; /* gsKit_sync_flip() VBlank idle headroom */
    float    frame_ms;      /* Total frame wall time */
    float    ee_busy_pct;   /* (frame_ms - vsync_wait_ms) / 16.667ms * 100% */
    float    fps_min;       /* Lowest FPS in recent 2s sliding window */
    uint32_t gif_q_used;    /* Exact bytes used in gsKit Os_Queue this frame */
    uint32_t gif_q_peak;    /* Peak bytes ever used in Os_Queue this race */
    uint32_t gif_q_total;   /* Total Os_Queue capacity (2,097,152 bytes) */
} rv_hw_prof_t;

#endif /* RV_PROFILER_H */
