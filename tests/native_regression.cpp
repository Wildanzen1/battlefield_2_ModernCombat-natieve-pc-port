#include "../project/src/native_gpu/texture_copy.h"
#include "../project/src/native_gpu/cached_state.h"
#include "../project/src/native_gpu/index_convert.h"
#include "../project/src/native_gpu/parallel_jobs.h"
#include "../project/src/input_layout.h"
#include <array>
#include <bit>
#include <cassert>
#include <cstdio>
#include <vector>

static void TestConvertIndices() {
  // Covers DrawIndexedVerticesUP negative base_vertex (-min_vertex_index) and primitive restart
  // across SIMD vector and scalar tail boundaries for both 16-bit and 32-bit big-endian indices.
  for (bool is32 : {false, true}) {
    for (bool restart : {false, true}) {
      const uint32_t reset = is32 ? 0xFFFFFFu : 0xFFFFu;
      for (int32_t base_vertex : {-12, 0, 25}) {
        for (uint32_t count = 0; count <= 23; ++count) {
          std::vector<uint8_t> raw(count * (is32 ? 4 : 2), 0);
          std::vector<uint32_t> expected(count, 0), got(count, 0xDEADBEEFu);
          for (uint32_t i = 0; i < count; ++i) {
            uint32_t idx = (i % 5 == 3) ? reset : (12u + i);
            if (is32) {
              uint32_t v32 = 0xAB000000u | idx;
              raw[i * 4 + 0] = uint8_t(v32 >> 24);
              raw[i * 4 + 1] = uint8_t(v32 >> 16);
              raw[i * 4 + 2] = uint8_t(v32 >> 8);
              raw[i * 4 + 3] = uint8_t(v32);
            } else {
              raw[i * 2 + 0] = uint8_t(idx >> 8);
              raw[i * 2 + 1] = uint8_t(idx);
            }
            expected[i] = (restart && (idx & reset) == reset)
                              ? UINT32_MAX
                              : uint32_t((idx + uint32_t(base_vertex)) & 0xFFFFFFu);
          }
          bf2n::ConvertIndices(raw.data(), is32, count, restart, reset, base_vertex, got.data());
          assert(got == expected);
        }
      }
    }
  }
}

static void TestPs2Layout() {
  using namespace bf2n::input;
  // R1 fires (RT full), R2 becomes RB, R1 / R2 never leak through unchanged.
  PadIn r1 = Ps2ToGame({kRB, 0, 0});
  assert(r1.rt == 255 && !(r1.buttons & kRB));
  PadIn r2 = Ps2ToGame({0, 0, 255});
  assert(r2.rt == 0 && (r2.buttons & kRB));
  assert(!(Ps2ToGame({0, 0, kTriggerDown - 1}).buttons & kRB));
  assert(Ps2ToGame({0, 0, kTriggerDown}).buttons & kRB);
  // L2 stays the lower-stance trigger; L1, face buttons, R3, L3, D-pad, Start, Back unchanged.
  assert(Ps2ToGame({0, 200, 0}).lt == 200);
  const uint16_t same = kLB | kA | kB | kX | kY | kR3 | kL3 | kDpadUp | kDpadDown | kDpadLeft |
                        kDpadRight | kStart | kBack;
  assert(Ps2ToGame({same, 0, 0}).buttons == same);
  // Both shoulders together: fire + weapon select; nothing else appears.
  PadIn both = Ps2ToGame({kRB, 0, 255});
  assert(both.rt == 255 && both.buttons == kRB);
  // Sprint key sets L3 only.
  assert(Ps2ToGame({0, 0, 0}, true).buttons == kL3);
  assert(Ps2ToGame({0, 0, 0}).buttons == 0);
}

int main() {
  TestPs2Layout();
  TestConvertIndices();
  std::array<uint8_t,4096> memory{};
  for (size_t i=0;i<memory.size();++i) memory[i]=uint8_t(i*37 + i/7);
  size_t cases=0;
  for (uint32_t sx=0;sx<4;++sx) for(uint32_t address=0;address<64;++address)
    for(uint32_t n=0;n<514;++n) {
      std::array<uint8_t,600> got; got.fill(0xcd);
      bf2n::CopyTextureRow(memory.data(),address,n,sx,got.data()+8);
      for(uint32_t k=0;k<n;++k) assert(got[k+8]==memory[(address+k)^sx]);
      for(uint32_t k=0;k<8;++k) assert(got[k]==0xcd);
      for(uint32_t k=n+8;k<got.size();++k) assert(got[k]==0xcd);
      ++cases;
    }
  bf2n::CachedState<float> value;
  assert(value.Changed(0.f)); assert(!value.Changed(0.f));
  assert(value.Changed(-0.f)); assert(!value.Changed(-0.f));
  float nan=std::bit_cast<float>(0x7fc00001u);
  assert(value.Changed(nan)); assert(!value.Changed(nan));
  assert(value.Changed(std::bit_cast<float>(0x7fc00002u)));
  value={}; assert(value.Changed(nan));
  bf2n::CachedState<void*> ptr;
  assert(ptr.Changed(nullptr)); assert(!ptr.Changed(nullptr));
  ptr={}; assert(ptr.Changed(nullptr));
  {
    bf2n::ParallelJobs jobs;
    for (size_t n : {size_t(0),size_t(1),size_t(31),size_t(32),size_t(2000),size_t(63)}) {
      std::vector<std::atomic<unsigned>> seen(n);
      for(size_t round=0;round<30;++round) {
        for(auto& entry:seen) entry=0;
        jobs.Run(n,[&](size_t i) { ++seen.at(i); });
        for(auto& entry:seen) assert(entry==1);
      }
    }
  }
  std::printf("PASS: %zu endian/alignment/width cases and cache invalidation/signed-zero/NaN cases\n",cases);
}
