#ifndef RV_MATH_H
#define RV_MATH_H

#include "rv_types.h"
#include <math.h>
#include <string.h>

/* Strictly 32-bit float math for PlayStation 2 MIPS R5900 single-precision FPU */

RV_INLINE rv_vec3_t rv_v3(float x, float y, float z) {
    rv_vec3_t v = { x, y, z };
    return v;
}

RV_INLINE rv_vec3_t rv_v3_add(rv_vec3_t a, rv_vec3_t b) {
    return rv_v3(a.x + b.x, a.y + b.y, a.z + b.z);
}

RV_INLINE rv_vec3_t rv_v3_sub(rv_vec3_t a, rv_vec3_t b) {
    return rv_v3(a.x - b.x, a.y - b.y, a.z - b.z);
}

RV_INLINE rv_vec3_t rv_v3_scale(rv_vec3_t a, float s) {
    return rv_v3(a.x * s, a.y * s, a.z * s);
}

RV_INLINE rv_vec3_t rv_v3_mad(rv_vec3_t a, rv_vec3_t b, float s) {
    return rv_v3(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s);
}

RV_INLINE float rv_v3_dot(rv_vec3_t a, rv_vec3_t b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

RV_INLINE rv_vec3_t rv_v3_cross(rv_vec3_t a, rv_vec3_t b) {
    return rv_v3(
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    );
}

RV_INLINE float rv_v3_len_sq(rv_vec3_t a) {
    return a.x * a.x + a.y * a.y + a.z * a.z;
}

RV_INLINE float rv_v3_len(rv_vec3_t a) {
    return sqrtf(rv_v3_len_sq(a));
}

RV_INLINE rv_vec3_t rv_v3_norm(rv_vec3_t a) {
    float len = rv_v3_len(a);
    if (len > 1e-6f) {
        float inv = 1.0f / len;
        return rv_v3(a.x * inv, a.y * inv, a.z * inv);
    }
    return rv_v3(0.0f, 0.0f, 0.0f);
}

RV_INLINE rv_vec3_t rv_v3_lerp(rv_vec3_t a, rv_vec3_t b, float t) {
    return rv_v3(
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t
    );
}

RV_INLINE void rv_mat4_identity(rv_mat4_t *out) {
    memset(out, 0, sizeof(*out));
    out->m[0][0] = 1.0f;
    out->m[1][1] = 1.0f;
    out->m[2][2] = 1.0f;
    out->m[3][3] = 1.0f;
}

RV_INLINE void rv_mat4_mul(rv_mat4_t *out, const rv_mat4_t *a, const rv_mat4_t *b) {
    rv_mat4_t r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a->m[i][0] * b->m[0][j] +
                        a->m[i][1] * b->m[1][j] +
                        a->m[i][2] * b->m[2][j] +
                        a->m[i][3] * b->m[3][j];
        }
    }
    *out = r;
}

RV_INLINE rv_vec4_t rv_mat4_mul_v4(const rv_mat4_t *m, rv_vec4_t v) {
    rv_vec4_t r;
    r.x = m->m[0][0] * v.x + m->m[0][1] * v.y + m->m[0][2] * v.z + m->m[0][3] * v.w;
    r.y = m->m[1][0] * v.x + m->m[1][1] * v.y + m->m[1][2] * v.z + m->m[1][3] * v.w;
    r.z = m->m[2][0] * v.x + m->m[2][1] * v.y + m->m[2][2] * v.z + m->m[2][3] * v.w;
    r.w = m->m[3][0] * v.x + m->m[3][1] * v.y + m->m[3][2] * v.z + m->m[3][3] * v.w;
    return r;
}

RV_INLINE rv_vec3_t rv_mat4_mul_point(const rv_mat4_t *m, rv_vec3_t p) {
    return rv_v3(
        m->m[0][0] * p.x + m->m[0][1] * p.y + m->m[0][2] * p.z + m->m[0][3],
        m->m[1][0] * p.x + m->m[1][1] * p.y + m->m[1][2] * p.z + m->m[1][3],
        m->m[2][0] * p.x + m->m[2][1] * p.y + m->m[2][2] * p.z + m->m[2][3]
    );
}

RV_INLINE void rv_mat4_translate(rv_mat4_t *out, float x, float y, float z) {
    rv_mat4_identity(out);
    out->m[0][3] = x;
    out->m[1][3] = y;
    out->m[2][3] = z;
}

RV_INLINE void rv_mat4_rot_x(rv_mat4_t *out, float rad) {
    float c = cosf(rad), s = sinf(rad);
    rv_mat4_identity(out);
    out->m[1][1] =  c; out->m[1][2] = -s;
    out->m[2][1] =  s; out->m[2][2] =  c;
}

RV_INLINE void rv_mat4_rot_y(rv_mat4_t *out, float rad) {
    float c = cosf(rad), s = sinf(rad);
    rv_mat4_identity(out);
    out->m[0][0] =  c; out->m[0][2] =  s;
    out->m[2][0] = -s; out->m[2][2] =  c;
}

RV_INLINE void rv_mat4_rot_z(rv_mat4_t *out, float rad) {
    float c = cosf(rad), s = sinf(rad);
    rv_mat4_identity(out);
    out->m[0][0] =  c; out->m[0][1] = -s;
    out->m[1][0] =  s; out->m[1][1] =  c;
}

/*
 * View matrix for Re-Volt coordinate convention (+X right, +Y down, +Z forward):
 * Camera looks along +Z in view space, +X is screen right, +Y is screen down!
 * (Matches PS2 GS screen coordinates where +X is right and +Y is down!)
 */
RV_INLINE void rv_mat4_look_at_rv(rv_mat4_t *out, rv_vec3_t eye, rv_vec3_t target, rv_vec3_t down_hint) {
    rv_vec3_t fwd   = rv_v3_norm(rv_v3_sub(target, eye));
    /* In (+X right, +Y down, +Z forward): right = cross(down, fwd), down = cross(fwd, right) */
    rv_vec3_t right = rv_v3_norm(rv_v3_cross(down_hint, fwd));
    if (rv_v3_len_sq(right) < 1e-6f) {
        right = rv_v3(1.0f, 0.0f, 0.0f);
    }
    rv_vec3_t down  = rv_v3_cross(fwd, right);

    rv_mat4_identity(out);
    out->m[0][0] = right.x; out->m[0][1] = right.y; out->m[0][2] = right.z; out->m[0][3] = -rv_v3_dot(right, eye);
    out->m[1][0] = down.x;  out->m[1][1] = down.y;  out->m[1][2] = down.z;  out->m[1][3] = -rv_v3_dot(down, eye);
    out->m[2][0] = fwd.x;   out->m[2][1] = fwd.y;   out->m[2][2] = fwd.z;   out->m[2][3] = -rv_v3_dot(fwd, eye);
}

#endif /* RV_MATH_H */
