#pragma once

#include <cstdint>
#include <smmintrin.h>

namespace bf2n {

// Guest index buffer -> host vertex indices: big-endian byte swap, (restart -> UINT32_MAX),
// + base_vertex (which may be negative, e.g. -min_vertex_index in DrawIndexedVerticesUP), and
// 24-bit Xenos index wrap. Processes eight 16-bit or four 32-bit indices per SIMD step.
inline void ConvertIndices(const uint8_t* src, bool is32, uint32_t count, bool restart,
                           uint32_t reset, int32_t base_vertex, uint32_t* __restrict out) {
  const __m128i base = _mm_set1_epi32(base_vertex), wrap = _mm_set1_epi32(0xFFFFFF);
  const __m128i cut = _mm_set1_epi32(int(reset)), all = _mm_set1_epi32(-1);
  auto finish = [&](__m128i v, __m128i masked) {
    __m128i r = _mm_and_si128(_mm_add_epi32(v, base), wrap);
    return restart ? _mm_blendv_epi8(r, all, _mm_cmpeq_epi32(masked, cut)) : r;
  };
  uint32_t i = 0;
  if (is32) {
    const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (; i + 4 <= count; i += 4) {
      __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 4)), order);
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), finish(v, _mm_and_si128(v, wrap)));
    }
  } else {
    // Swap each 16-bit index and zero-extend it into a dword, low and high halves.
    const __m128i lo = _mm_setr_epi8(1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, 7, 6, -1, -1);
    const __m128i hi = _mm_setr_epi8(9, 8, -1, -1, 11, 10, -1, -1, 13, 12, -1, -1, 15, 14, -1, -1);
    for (; i + 8 <= count; i += 8) {
      __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 2));
      __m128i a = _mm_shuffle_epi8(v, lo), b = _mm_shuffle_epi8(v, hi);
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), finish(a, a));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i + 4), finish(b, b));
    }
  }
  const uint32_t mask = is32 ? 0xFFFFFFu : 0xFFFFu;
  for (; i < count; ++i) {
    uint32_t v;
    if (is32) {
      const uint8_t* p = src + i * 4;
      v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    } else {
      const uint8_t* p = src + i * 2;
      v = (uint32_t(p[0]) << 8) | uint32_t(p[1]);
    }
    out[i] = restart && (v & mask) == reset ? UINT32_MAX : uint32_t((v + uint32_t(base_vertex)) & 0xFFFFFF);
  }
}

}  // namespace bf2n
