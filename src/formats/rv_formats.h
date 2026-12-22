#ifndef RV_FORMATS_H
#define RV_FORMATS_H

#include "common/rv_types.h"
#include "common/rv_arena.h"

/* ---- Polygon flags (public Re-Volt .w / .prm bitfield) ---- */
enum {
    RV_POLY_QUAD         = (1u << 0),
    RV_POLY_DOUBLE_SIDED = (1u << 1),
    RV_POLY_TRANSLUCENT  = (1u << 2),
    RV_POLY_MIRROR       = (1u << 7),
    RV_POLY_ADDITIVE     = (1u << 8),
    RV_POLY_TEXANIM      = (1u << 9),
    RV_POLY_NO_ENV       = (1u << 11)
};

/* ---- NCP collision flags & common surface materials ---- */
enum {
    RV_NCP_QUAD         = (1u << 0),
    RV_NCP_DOUBLE_SIDED = (1u << 1),
    RV_NCP_OBJECT_ONLY  = (1u << 2),
    RV_NCP_CAMERA_ONLY  = (1u << 3)
};

enum {
    RV_MAT_DEFAULT  = 0,
    RV_MAT_MARBLE   = 1,
    RV_MAT_STONE    = 2,
    RV_MAT_WOOD     = 3,
    RV_MAT_SAND     = 4,
    RV_MAT_PLASTIC  = 5,
    RV_MAT_CARPET   = 6,
    RV_MAT_CARPET2  = 7,
    RV_MAT_DIRT1    = 8,
    RV_MAT_DIRT2    = 9,
    RV_MAT_DIRT3    = 10,
    RV_MAT_ICE1     = 11,
    RV_MAT_ICE2     = 12,
    RV_MAT_ICE3     = 13,
    RV_MAT_WOOD2    = 14,
    RV_MAT_CONVEYOR = 15,
    RV_MAT_GRASS    = 20
};

/* ---- Geometry structures (.w and .prm) ---- */
typedef struct {
    int16_t  type;
    int16_t  tpage;
    uint16_t vi[4];
    uint32_t color[4]; /* Packed ARGB/BGRA from file -> converted to RGBA8888 on load */
    float    u[4];
    float    v[4];
} rv_poly_t;

typedef struct {
    rv_vec3_t pos;
    rv_vec3_t normal;
} rv_vert_t;

typedef struct {
    rv_vec3_t  bound_center;
    float      bound_radius;
    float      bbox[6]; /* xmin, xmax, ymin, ymax, zmin, zmax */
    int16_t    poly_count;
    int16_t    vert_count;
    rv_poly_t *polys;
    rv_vert_t *verts;
} rv_mesh_t;

typedef struct {
    rv_vec3_t center;
    float     size;
    uint32_t  cube_count;
    uint32_t *cube_indices;
} rv_bigcube_t;

typedef struct {
    int32_t       mesh_count;
    rv_mesh_t    *meshes;
    int32_t       bigcube_count;
    rv_bigcube_t *bigcubes;
    uint32_t      total_polys;
    uint32_t      total_verts;
} rv_world_t;

typedef struct {
    rv_mesh_t mesh;
} rv_prm_t;

/* ---- Collision structures (.ncp) ---- */
typedef struct {
    uint32_t   type;
    uint32_t   material;
    rv_plane_t planes[5]; /* plane[0] = face plane, plane[1..3/4] = edge planes */
    float      bbox[6];   /* xmin, xmax, ymin, ymax, zmin, zmax */
} rv_ncp_poly_t;

typedef struct {
    uint32_t  count;
    uint32_t *indices;
} rv_ncp_cell_t;

typedef struct {
    uint16_t       poly_count;
    rv_ncp_poly_t *polys;
    float          total_bbox[6]; /* xmin, xmax, ymin, ymax, zmin, zmax */
    float          bound_radius;  /* max distance from local origin for fast broad-phase */
    bool           has_grid;
    float          grid_x_start;
    float          grid_z_start;
    int32_t        grid_x_size;
    int32_t        grid_z_size;
    float          grid_cell_size;
    rv_ncp_cell_t *cells; /* grid_x_size * grid_z_size */
} rv_ncp_t;

/* ---- Car parameters (parameters.txt) ---- */
typedef struct {
    int       model_num;
    rv_vec3_t offset1;
    rv_vec3_t offset2;
    bool      is_present;
    bool      is_powered;
    bool      is_turnable;
    float     steer_ratio;
    float     engine_ratio;
    float     radius;
    float     mass;
    float     max_pos;
    float     grip;
    float     static_friction;
    float     kinetic_friction;
} rv_wheel_param_t;

typedef struct {
    char             name[64];
    char             models[19][64];
    char             tpage_path[64];
    float            top_end;
    float            acc;
    int              trans;      /* 0 = 4WD, 1 = FWD, 2 = RWD (hint; IsPowered is authoritative) */
    float            top_speed;
    float            steer_rate;
    float            steer_mod;
    float            engine_rate;
    float            downforce_mod;
    rv_vec3_t        com;
    float            mass;
    float            body_grip;
    float            resistance;
    float            spring_stiffness[4];
    float            spring_damping[4];
    rv_wheel_param_t wheels[4];
} rv_car_params_t;

/* ---- Track metadata (<track>.inf) ---- */
typedef struct {
    char      name[64];
    rv_vec3_t start_pos;
    float     start_rot; /* 0.0f .. 1.0f (turns around Y axis) */
    float     far_clip;
    float     fog_start;
    uint8_t   fog_color[3];
    int       world_rgb_per;
    int       model_rgb_per;
} rv_track_inf_t;

/* ---- Texture representation (BMP 24-bit or PS2-ready .r2t PSMT8 CLUT) ---- */
#define RV_R2T_MAGIC 0x31543252u /* "R2T1" */

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t  is_indexed; /* 1 = PSMT8 (8-bit indices + 256 RGBA32 CLUT), 0 = RGBA32 */
    uint8_t  has_colorkey;
    uint8_t *pixels;     /* 16-byte aligned pixel data */
    uint32_t *clut;      /* 256 RGBA32 entries (GS alpha 0..128, CSM1 swizzled) if indexed */
} rv_tex_t;

/* ---- Track instances (.fin) ---- */
typedef struct {
    char      name[12];  /* Uppercase model basename (without .prm) */
    uint8_t   rgb[3];
    uint8_t   flags;
    rv_vec3_t pos;
    float     rot[9];    /* 3x3 orientation matrix */
    int       model_idx; /* Resolved unique PRM index (-1 if unavailable) */
    int       ncp_idx;   /* Resolved unique NCP collider index (-1 if none) */
} rv_instance_t;

typedef struct {
    int32_t        count;
    rv_instance_t *items;
} rv_fin_t;

/* ---- Track zones / checkpoints (.taz) ---- */
typedef struct {
    int32_t   id;
    rv_vec3_t pos;
    float     rot[9];  /* 3x3 OBB orientation */
    rv_vec3_t size;    /* Half-extents along OBB local axes */
} rv_taz_zone_t;

typedef struct {
    int32_t        count;
    int32_t        max_id;
    rv_taz_zone_t *zones;
} rv_taz_t;

/* ---- Public clean-room parser APIs ---- */
bool rv_parse_world(const uint8_t *data, size_t size, rv_arena_t *arena, rv_world_t *out);
bool rv_parse_prm(const uint8_t *data, size_t size, rv_arena_t *arena, rv_prm_t *out);
bool rv_parse_ncp(const uint8_t *data, size_t size, rv_arena_t *arena, rv_ncp_t *out);
const rv_ncp_cell_t *rv_ncp_get_cell(const rv_ncp_t *ncp, float x, float z);

bool rv_parse_fin(const uint8_t *data, size_t size, rv_arena_t *arena, rv_fin_t *out);
bool rv_parse_taz(const uint8_t *data, size_t size, rv_arena_t *arena, rv_taz_t *out);
int32_t rv_taz_find_zone(const rv_taz_t *taz, rv_vec3_t p);

bool rv_parse_car_params(const char *text, size_t size, rv_car_params_t *out);
bool rv_parse_track_inf(const char *text, size_t size, rv_track_inf_t *out);

bool rv_parse_bmp24_to_rgba(const uint8_t *data, size_t size, rv_arena_t *arena, rv_tex_t *out);
bool rv_parse_r2t(const uint8_t *data, size_t size, rv_arena_t *arena, rv_tex_t *out);

#endif /* RV_FORMATS_H */
