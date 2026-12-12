#pragma once
// M9：SIMD 内核的 4-wide（SSE2）/8-wide（AVX2）抽象。
//
// 只有 src/render/simd_pixel.cpp 包含本头；CMake 的 SR_SIMD_AVX2 只给那个 TU 加
// /arch:AVX2（MSVC）或 -mavx2（g++），A/B 的标量 TU 不加任何全局 arch 旗标。
// 两个宽度共用同一份像素逻辑（避免"两份实现各自漂移"）；本头只包装原子操作。
//
// 算术只用分离的 mul/add（AVX2 也不用 _mm256_fmadd_ps）：覆盖/深度要求与标量逐位相同，
// FMA 会改变舍入。MSVC /fp:precise、g++ -ffp-contract=off 是外层保证。

#include <cstdint>

#ifdef SR_SIMD_AVX2
#include <immintrin.h>
#else
#include <emmintrin.h>
#endif

namespace sr::simd {

#ifdef SR_SIMD_AVX2
using Vec = __m256;
inline constexpr int kLanes = 8;

inline Vec set1(float v) { return _mm256_set1_ps(v); }
inline Vec zero() { return _mm256_setzero_ps(); }
inline Vec add(Vec a, Vec b) { return _mm256_add_ps(a, b); }
inline Vec mul(Vec a, Vec b) { return _mm256_mul_ps(a, b); }
inline Vec div(Vec a, Vec b) { return _mm256_div_ps(a, b); }
inline Vec cmpgt(Vec a, Vec b) { return _mm256_cmp_ps(a, b, _CMP_GT_OQ); }
inline Vec cmpeq(Vec a, Vec b) { return _mm256_cmp_ps(a, b, _CMP_EQ_OQ); }
inline Vec cmplt(Vec a, Vec b) { return _mm256_cmp_ps(a, b, _CMP_LT_OQ); }
inline Vec and_(Vec a, Vec b) { return _mm256_and_ps(a, b); }
inline Vec andnot(Vec a, Vec b) { return _mm256_andnot_ps(a, b); }
inline Vec or_(Vec a, Vec b) { return _mm256_or_ps(a, b); }
inline Vec xor_(Vec a, Vec b) { return _mm256_xor_ps(a, b); }
inline Vec allOnes() { return cmpeq(zero(), zero()); }
inline unsigned movemask(Vec v) { return static_cast<unsigned>(_mm256_movemask_ps(v)); }
inline void storeu(float* p, Vec v) { _mm256_storeu_ps(p, v); }
inline Vec px(int x0) {
    return _mm256_setr_ps(static_cast<float>(x0) + 0.5f, static_cast<float>(x0) + 1.5f,
                          static_cast<float>(x0) + 2.5f, static_cast<float>(x0) + 3.5f,
                          static_cast<float>(x0) + 4.5f, static_cast<float>(x0) + 5.5f,
                          static_cast<float>(x0) + 6.5f, static_cast<float>(x0) + 7.5f);
}
#else
using Vec = __m128;
inline constexpr int kLanes = 4;

inline Vec set1(float v) { return _mm_set1_ps(v); }
inline Vec zero() { return _mm_setzero_ps(); }
inline Vec add(Vec a, Vec b) { return _mm_add_ps(a, b); }
inline Vec mul(Vec a, Vec b) { return _mm_mul_ps(a, b); }
inline Vec div(Vec a, Vec b) { return _mm_div_ps(a, b); }
inline Vec cmpgt(Vec a, Vec b) { return _mm_cmpgt_ps(a, b); }
inline Vec cmpeq(Vec a, Vec b) { return _mm_cmpeq_ps(a, b); }
inline Vec cmplt(Vec a, Vec b) { return _mm_cmplt_ps(a, b); }
inline Vec and_(Vec a, Vec b) { return _mm_and_ps(a, b); }
inline Vec andnot(Vec a, Vec b) { return _mm_andnot_ps(a, b); }
inline Vec or_(Vec a, Vec b) { return _mm_or_ps(a, b); }
inline Vec xor_(Vec a, Vec b) { return _mm_xor_ps(a, b); }
inline Vec allOnes() { return cmpeq(zero(), zero()); }
inline unsigned movemask(Vec v) { return static_cast<unsigned>(_mm_movemask_ps(v)); }
inline void storeu(float* p, Vec v) { _mm_storeu_ps(p, v); }
inline Vec px(int x0) {
    return _mm_setr_ps(static_cast<float>(x0) + 0.5f, static_cast<float>(x0) + 1.5f,
                       static_cast<float>(x0) + 2.5f, static_cast<float>(x0) + 3.5f);
}
#endif

}  // namespace sr::simd
