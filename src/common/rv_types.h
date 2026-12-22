#ifndef RV_TYPES_H
#define RV_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#define RV_ALIGN(n) __attribute__((aligned(n)))
#define RV_INLINE   static inline __attribute__((always_inline))
#define RV_LIKELY(x)   __builtin_expect(!!(x), 1)
#define RV_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define RV_ALIGN(n)
#define RV_INLINE   static inline
#define RV_LIKELY(x)   (x)
#define RV_UNLIKELY(x) (x)
#endif

#define RV_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define RV_MIN(a, b)    ((a) < (b) ? (a) : (b))
#define RV_MAX(a, b)    ((a) > (b) ? (a) : (b))
#define RV_CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))

#define RV_PI      3.14159265f
#define RV_TWO_PI  6.28318530f
#define RV_HALF_PI 1.57079632f
#define RV_DEG2RAD (RV_PI / 180.0f)
#define RV_RAD2DEG (180.0f / RV_PI)

typedef struct RV_ALIGN(16) {
    float x, y, z, w;
} rv_vec4_t;

typedef struct {
    float x, y, z;
} rv_vec3_t;

typedef struct {
    float u, v;
} rv_vec2_t;

typedef struct RV_ALIGN(16) {
    float m[4][4]; /* row-major: m[row][col] */
} rv_mat4_t;

typedef struct {
    float nx, ny, nz, d; /* nx*x + ny*y + nz*z + d >= 0 is inside */
} rv_plane_t;

#endif /* RV_TYPES_H */
