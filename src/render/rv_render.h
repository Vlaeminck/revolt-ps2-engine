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
    bool      fog_enable;
    float     fog_start;
    float     fog_end;
    uint8_t   fog_r, fog_g, fog_b;
} rv_camera_t;

typedef struct {
    uint32_t meshes_tested;
    uint32_t meshes_visible;
    uint32_t tris_submitted;
    uint32_t tris_clipped;
    uint32_t sky_faces_drawn;
} rv_render_stats_t;

/* Special forced_tpage values for rv_render_mesh_transformed() */
#define RV_TPAGE_USE_MESH   (-1)
#define RV_TPAGE_UNTEXTURED (-2)

void rv_render_begin(const rv_camera_t *cam);
void rv_render_skybox(const rv_camera_t *cam);
void rv_render_world(const rv_world_t *world);
void rv_render_mesh_transformed(const rv_mesh_t *mesh, const rv_mat4_t *model_mtx, int forced_tpage);
void rv_render_quad_3d_flat(rv_vec3_t p0, rv_vec3_t p1, rv_vec3_t p2, rv_vec3_t p3, uint32_t rgba);
bool rv_render_sphere_visible(rv_vec3_t center_world, float radius);
bool rv_render_sphere_visible_dist(rv_vec3_t center_world, float radius, float max_dist, float *out_dist);
void rv_render_flush(void);
void rv_render_end(void);

const rv_render_stats_t *rv_render_get_stats(void);

#endif /* RV_RENDER_H */
