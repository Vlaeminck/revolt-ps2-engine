#ifndef RV_RENDER_H
#define RV_RENDER_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"

typedef struct {
    rv_vec3_t eye;
    rv_vec3_t target;
    rv_vec3_t down_hint; /* (0,1,0) for level horizon; slight bank hint in curved pipes */
    float     fov_y_deg;
    float     z_near;
    float     z_far;
} rv_camera_t;

typedef struct {
    uint32_t meshes_tested;
    uint32_t meshes_visible;
    uint32_t tris_submitted;
    uint32_t tris_clipped;
} rv_render_stats_t;

void rv_render_begin(const rv_camera_t *cam);
void rv_render_skybox(const rv_camera_t *cam);
void rv_render_world(const rv_world_t *world);
void rv_render_mesh_transformed(const rv_mesh_t *mesh, const rv_mat4_t *model_mtx, int forced_tpage);
bool rv_render_sphere_visible(rv_vec3_t center_world, float radius);
void rv_render_flush(void);

const rv_render_stats_t *rv_render_get_stats(void);

#endif /* RV_RENDER_H */
