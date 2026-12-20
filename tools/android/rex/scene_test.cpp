// SPDX-License-Identifier: GPL-2.0-only
// Android ARM64 command-line test. No assets, Activity or GL context required.
#include <GLES3/gl3.h>
#include <android/log.h>
#include <jni.h>

#include <cassert>
#include <cstdio>
#include <vector>

#include "scene.hpp"

int main() {
  Stream stream;
  constexpr unsigned addr = 4096;
  std::vector<uint8_t> guest(addr + 2 * 1024 * 1024);
  auto* bytes = guest.data() + addr;
  for (unsigned i = 0; i < guest.size() - addr; ++i)
    bytes[i] = (i * 31u + i / 17u) & 255u;
  for (unsigned fmt : {18u, 19u, 20u}) {
    u32 state[6] = {0x80000000u | (8u << 22), addr | fmt, 255 | (255 << 13)};
    Source src(state);
    Texture reference{};
    reference.pixels.resize(256 * 256);
    Stream::decodeBlocks(src, bytes, &reference, 0, false);
    // Hold the worker until the source is overwritten.
    std::promise<void> release;
    auto gate = release.get_future();
    auto busy = stream.queue.post([&] { gate.wait(); });
    assert(busy.valid());
    auto tex = stream.decode(state, guest.data(), 0, 0, 0, nullptr, 0);
    assert(tex && tex->decoded.valid());
    std::fill_n(bytes, 65536, 0);
    release.set_value();
    busy.get();
    tex->decoded.get();
    assert(tex->pixels == reference.pixels);
    for (unsigned i = 0; i < 65536; ++i) bytes[i] = (i * 31u + i / 17u) & 255u;
    state[3] = 1u << 19;
    assert(stream.decode(state, guest.data(), 0, 0, 0, nullptr, 0) == tex);
  }
  assert(stream.asyncCount == 3);
  u32 map[6] = {0x80000000u | (32u << 22), addr | 3u, 1023 | (1023 << 13)};
  auto tex = stream.decode(map, guest.data(), 0, 0, 0, nullptr, 0);
  assert(tex && stream.splitCount == 1);
  Source src(map);
  for (unsigned y = 0; y < 1024; ++y)
    for (unsigned x = 0; x < 1024; ++x) {
      auto* p = bytes + src.offset(x, y);
      unsigned v = p[0] * 256u + p[1];
      assert(tex->packed[y * 1024 + x] == uint16_t((v << 1) | (v >> 15)));
    }
  stream.serial = 1;
  assert(stream.decode(map, guest.data(), 0, 0, 0, nullptr, 0) == tex);
  stream.reclaim(tex->bytes());
  assert(stream.bytes == tex->bytes() && stream.cache.size() == 1);
  stream.frame.vertices.resize(3);
  stream.frame.batches.push_back(
      {tex, 0, 3, 0, 0, 0, 1920, 1080, false, 0, false});
  stream.resolvePage(addr);
  stream.frame.resolved = 0;
  stream.resolvePage(addr);
  assert(stream.pageHit == 1);
  stream.frame.resolved = 0;
  stream.frame.vertices.front().u = .25f;
  stream.resolvePage(addr);
  assert(stream.pageHit == 1);
  stream.frame.resolved = 0;
  stream.frame.batches.front().smooth = true;
  stream.resolvePage(addr);
  assert(stream.pageHit == 1);
  assert(stream.readPage(addr) != 0);
  stream.serial = 3;
  stream.reclaim(0, true);
  assert(!stream.bytes && stream.cache.empty());
  assert(stream.frame.pages[stream.readPage(addr) - 1]->batches[0].texture ==
         tex);
  puts(
      "PASS async BC1/2/3 snapshots, sampler reuse, 1048576 tiled texels, "
      "eviction and page invalidation");
}
