#ifndef OPENFMOD_AUDIO_SIGNAL_SIMD_HPP
#define OPENFMOD_AUDIO_SIGNAL_SIMD_HPP
// Four floats at a time where every processor of the platform can. The same
// operations in the same order as the scalar code, so the results are equal.
#if defined(__SSE2__) || defined(_M_X64)
#define OPENFMOD_SSE2 1
#include <emmintrin.h>
#include <limits>
namespace OpenFmod::Audio {
inline __m128 FlushSubnormal(__m128 value) {
    const auto size = _mm_andnot_ps(_mm_set1_ps(-0.0f), value);
    return _mm_and_ps(value, _mm_cmpnlt_ps(size, _mm_set1_ps(std::numeric_limits<float>::min())));
}
}
#endif
#endif
