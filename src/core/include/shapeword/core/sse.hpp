#pragma once

// The SSE2 intrinsics Shapeword's hot loops use (skinning, ray boxes, the cloth solver). On x86-64
// they come from the compiler; on 64-bit ARM (Apple silicon, ARM Linux) the same few are defined
// here with NEON, giving the same results bit for bit: plain IEEE adds and multiplies (nothing fused),
// and min/max picking the second operand when a comparison is false, as SSE does.

#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)

#include <emmintrin.h>

#elif defined(__EMSCRIPTEN__)

// WebAssembly SIMD through Emscripten's own version of the header (built with -msimd128 -msse2).
#include <emmintrin.h>

#elif defined(__aarch64__) || defined(_M_ARM64)

#include <arm_neon.h>

using __m128 = float32x4_t;
using __m128d = float64x2_t;

inline __m128 _mm_setzero_ps() { return vdupq_n_f32(0.0f); }
inline __m128 _mm_set1_ps(float a) { return vdupq_n_f32(a); }
inline __m128 _mm_setr_ps(float a, float b, float c, float d) {
    const float v[4] = {a, b, c, d};
    return vld1q_f32(v);
}
inline __m128 _mm_load_ps(const float* p) { return vld1q_f32(p); }
inline void _mm_store_ps(float* p, __m128 a) { vst1q_f32(p, a); }
inline __m128 _mm_add_ps(__m128 a, __m128 b) { return vaddq_f32(a, b); }
inline __m128 _mm_sub_ps(__m128 a, __m128 b) { return vsubq_f32(a, b); }
inline __m128 _mm_mul_ps(__m128 a, __m128 b) { return vmulq_f32(a, b); }
inline __m128 _mm_min_ps(__m128 a, __m128 b) { return vbslq_f32(vcltq_f32(a, b), a, b); }
inline __m128 _mm_max_ps(__m128 a, __m128 b) { return vbslq_f32(vcgtq_f32(a, b), a, b); }
inline __m128 _mm_cmple_ps(__m128 a, __m128 b) { return vreinterpretq_f32_u32(vcleq_f32(a, b)); }
inline int _mm_movemask_ps(__m128 a) {
    const uint32x4_t sign = vshrq_n_u32(vreinterpretq_u32_f32(a), 31);
    return static_cast<int>(vgetq_lane_u32(sign, 0) | (vgetq_lane_u32(sign, 1) << 1) | (vgetq_lane_u32(sign, 2) << 2) |
                            (vgetq_lane_u32(sign, 3) << 3));
}

inline __m128d _mm_setzero_pd() { return vdupq_n_f64(0.0); }
inline __m128d _mm_set1_pd(double a) { return vdupq_n_f64(a); }
inline __m128d _mm_loadu_pd(const double* p) { return vld1q_f64(p); }
inline void _mm_storeu_pd(double* p, __m128d a) { vst1q_f64(p, a); }
inline __m128d _mm_add_pd(__m128d a, __m128d b) { return vaddq_f64(a, b); }
inline __m128d _mm_sub_pd(__m128d a, __m128d b) { return vsubq_f64(a, b); }
inline __m128d _mm_mul_pd(__m128d a, __m128d b) { return vmulq_f64(a, b); }

#else
#error "Shapeword needs x86-64 (SSE2), 64-bit ARM (NEON) or WebAssembly SIMD"
#endif
