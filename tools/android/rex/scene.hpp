#include <android/looper.h>
#include <sys/eventfd.h>
#include <sys/system_properties.h>
#include <unistd.h>
// SPDX-License-Identifier: GPL-2.0-only
// Android sprite path. Only immutable copies cross the GPU/GL thread boundary.
#include <arm_neon.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "decode_queue.hpp"
namespace atlas {
#include "port_sprites.inc"
}
namespace {
using u32 = uint32_t;
using u64 = uint64_t;
// The command processor calls submit with the raw Xenos state at draw
// time. The null-register call marks swap and carries the 256-entry LUT.
// true means this draw (or final presentation) is owned by this backend.
bool diagnostics() {
  static const bool enabled = [] {
    char value[PROP_VALUE_MAX]{};
    return __system_property_get("debug.hod.stats", value) == 1 &&
           value[0] == '1';
  }();
  return enabled;
}
constexpr u64 kSprite = 0x4ea8395b1e872215ull, kSolid = 0x92ee3396bda74db4ull;
constexpr u64 kTint = 0x7abdfefbcadb4bf9ull, kPalette = 0xc8da2d6d42993961ull;
constexpr u64 kFlat = 0xa4a965c189287b99ull, kGlyph = 0x839d11630b1abedaull;
constexpr u64 kClear = 0x1e6883fccde1f688ull, kCompose = 0x5b6ce6c29ad4702aull;
constexpr u64 kText = 0x2086f1b9321ac5a9ull, kFont = 0x65286ab5f1ede53eull;
constexpr u64 kFlash = 0xb789542533879396ull;
constexpr u64 kFade = 0xfaa0f962ee4bd18full;
constexpr u64 kFence = 0xb6c9863f710683ecull;
constexpr u32 kLimit = 0x20000000u;
inline u32 big(const void* ptr) {
  u32 x;
  memcpy(&x, ptr, 4);
  return __builtin_bswap32(x);
}
inline float half16(u32 x) {
  return float(std::bit_cast<_Float16>(uint16_t(x)));
}
inline float f32(u32 x) { return std::bit_cast<float>(x); }
inline u32 rgba(int r, int g, int b, int a) {
  return u32(r) | (u32(g) << 8) | (u32(b) << 16) | (u32(a) << 24);
}
inline u32 argb(u32 p) {
  return (p & 0xff00ff00) | ((p & 255) << 16) | ((p >> 16) & 255);
}
struct Texture {
  int w, h;
  u64 id;
  std::vector<u32> pixels;
  std::unique_ptr<uint16_t[]> packed;
  std::future<void> decoded;
  std::vector<uint8_t> coverage;
  bool font = false;
  size_t bytes() const {
    return pixels.size() * 4 + (packed ? size_t(w) * h * 2 : 0) +
           coverage.size();
  }
};
struct Batch {
  std::shared_ptr<Texture> texture;
  unsigned first, count, blend;
  int l, t, r, b;
  bool smooth;
  unsigned page;
  bool flash;
  unsigned target = 0, sampled = 0;
  unsigned faces = 0;
  std::array<float, 4> floorColor{};
};
// Each page resolve has its own guest address. Keep the original commands
// alive until the guest overwrites that address. The GL thread may skip
// intermediate swaps, so a page cannot depend on a previously displayed frame.
struct Page {
  std::vector<Batch> batches;
  std::vector<atlas::Vertex> vertices;
};
using PageRef = std::shared_ptr<const Page>;
constexpr unsigned kPages = 4;
struct Frame {
  std::array<PageRef, kPages> pages{};
  unsigned resolved = 0;
  bool readingPages = false;
  std::array<u32, 256> gamma{};
  std::vector<Batch> batches;
  std::vector<atlas::Vertex> vertices;
  std::array<u32, 2> targets{};
  unsigned building = 0;
  bool book = false;
  unsigned total = 0, culled = 0, converted = 0, failed = 0, serial = 0;
  void clear() {
    book = false;
    pages = {};
    resolved = 0;
    readingPages = false;
    building = 0;
    targets = {};
    batches.clear();
    vertices.clear();
    total = culled = converted = failed = 0;
  }
};
std::mutex sceneLock;
Frame pending;
// The Android render looper gets one non-blocking wakeup per completed frame.
// Only the newest complete snapshot is consumed if the screen is behind.
int wakeFd = -1;
std::atomic<bool> routed{false};
std::atomic<int> sceneMode{0};
std::atomic<unsigned> generation{1};
std::atomic<bool> trimRequested{false};
std::atomic<unsigned> retired{0};

// Tiled guest addresses in units of complete pixels or BC blocks.
inline unsigned tiled(unsigned x, unsigned y, unsigned pitch, unsigned log) {
  unsigned macro = ((x >> 5) + (y >> 5) * ((pitch + 31) >> 5)) << (log + 7);
  unsigned micro = ((x & 7) + ((y & 14) << 2)) << log;
  unsigned a = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 1) << 4);
  return ((a & ~511u) << 3) + ((y & 16) << 7) + ((a & 448) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (a & 63);
}
inline u32 expand5(u32 x) {
  x &= 31;
  return (x << 3) | (x >> 2);
}
inline u32 bcColor(u32 v) {
  return rgba(expand5(v >> 11), ((v >> 5) & 63) * 255 / 63, expand5(v), 255);
}
inline u32 mixColor(u32 a, u32 b, int x, int y) {
  auto m = [&](int s) {
    return (((a >> s) & 255) * x + ((b >> s) & 255) * y) / (x + y);
  };
  return rgba(m(0), m(8), m(16), 255);
}
struct Source {
  unsigned addr, w, h, pitch, fmt, swiz, log, xo = 0, yo = 0;
  bool tile, bc;
  explicit Source(const u32* t) {
    addr = t[1] & ~4095u;
    fmt = t[1] & 63;
    w = (t[2] & 8191) + 1;
    h = ((t[2] >> 13) & 8191) + 1;
    tile = t[0] >> 31;
    pitch = ((t[0] >> 22) & 511) * 32;
    swiz = (t[3] >> 1) & 4095;
    bc = (fmt >= 18 && fmt <= 20);
    log = bc ? (fmt == 18 ? 3 : 4) : fmt == 6 ? 2 : 1;
    if ((t[5] & 2048) && std::min(w, h) <= 16) {
      if (std::bit_ceil(w) > std::bit_ceil(h))
        yo = 16;
      else
        xo = 16;
    }
    if (bc) {
      pitch /= 4;
      xo /= 4;
      yo /= 4;
    }
  }
  unsigned offset(unsigned x, unsigned y) const {
    x += xo;
    y += yo;
    return tile ? tiled(x, y, pitch, log) : ((y * pitch + x) << log);
  }
  bool valid() const {
    if (!addr || addr >= kLimit || !pitch || w > 8192 || h > 8192 ||
        (fmt != 3 && fmt != 6 && fmt != 24 && !bc))
      return false;
    unsigned rows = yo + (bc ? (h + 3) / 4 : h);
    unsigned cols = xo + (bc ? (w + 3) / 4 : w);
    u64 stride = tile ? (pitch + 31) & ~31u : pitch;
    if (cols > stride) return false;
    u64 bytes = (stride * (tile ? ((rows + 31) & ~31u) : rows)) << log;
    return bytes <= kLimit - addr && bytes <= 64 * 1024 * 1024;
  }
};
struct Cached {
  std::shared_ptr<Texture> data;
  unsigned last = 0;
};
struct Stream {
  Frame frame;
  std::vector<atlas::Vertex> bigBatch;
  unsigned serial = 0, epoch = 0, good = 0, maps = 0, passes = 0,
           fastFrames = 0, holds = 0;
  bool bypass = false, compare = false;
  u64 next = 1;
  size_t bytes = 0;
  std::unordered_map<u64, Cached> cache;
  std::unordered_map<u32, u64> palettes;
  struct PageSlot {
    u32 address = 0;
    PageRef content;
    unsigned last = 0;
  };
  std::array<PageSlot, kPages> slots{};
  unsigned pageHit = 0, pageTotal = 0;
  bool unchanged(const Page& old) const {
    unsigned n = 0;
    for (unsigned i = frame.resolved; i < frame.batches.size(); ++i) {
      const auto& b = frame.batches[i];
      if (b.target || b.page || b.sampled || !b.count) continue;
      if (n >= old.batches.size()) return false;
      const auto& a = old.batches[n++];
      if (a.count != b.count || a.texture != b.texture || a.blend != b.blend ||
          a.l != b.l || a.t != b.t || a.r != b.r || a.b != b.b ||
          a.smooth != b.smooth || a.flash != b.flash || a.faces != b.faces ||
          a.floorColor != b.floorColor ||
          memcmp(old.vertices.data() + a.first, frame.vertices.data() + b.first,
                 b.count * sizeof(atlas::Vertex)))
        return false;
    }
    return n == old.batches.size();
  }
  void resolvePage(u32 address) {
    if (!address || frame.failed) return;
    auto* slot = &slots.front();
    for (auto& item : slots) {
      if (item.address == address) {
        slot = &item;
        break;
      }
      if (!item.address || item.last < slot->last) slot = &item;
    }
    ++pageTotal;
    if (slot->address == address && slot->content &&
        unchanged(*slot->content)) {
      ++pageHit;
      slot->last = serial;
      frame.resolved = frame.batches.size();
      return;
    }
    auto page = std::make_shared<Page>();
    for (unsigned i = frame.resolved; i < frame.batches.size(); ++i) {
      Batch b = frame.batches[i];
      if (b.target || b.page || b.sampled || !b.count) continue;
      auto from = frame.vertices.begin() + b.first;
      b.first = page->vertices.size();
      page->vertices.insert(page->vertices.end(), from, from + b.count);
      page->batches.push_back(b);
    }
    frame.resolved = frame.batches.size();
    *slot = {address, std::move(page), serial};
  }
  unsigned readPage(u32 address) {
    if (!address) return 0;
    for (unsigned i = 0; i < slots.size(); ++i) {
      auto& item = slots[i];
      if (item.address != address || !item.content) continue;
      if (frame.pages[i] && frame.pages[i] != item.content) {
        ++frame.failed;
        return 0;
      }
      frame.pages[i] = item.content;
      item.last = serial;
      frame.readingPages = true;
      return i + 1;
    }
    return 0;
  }
  void reset() {
    slots = {};
    good = maps = passes = 0;
    bypass = false;
    cache.clear();
    bytes = 0;
    frame.clear();
    epoch = generation.load();
  }
  static void decodeBlocks(const Source& src, const uint8_t* data, Texture* tex,
                           float glyph, bool mask) {
    for (unsigned y = 0; y < src.h; y += 4)
      for (unsigned x = 0; x < src.w; x += 4) {
        const auto* p = data + src.offset(x / 4, y / 4);
        unsigned char block[16]{};
        for (unsigned k = 0; k < (1u << src.log); ++k) block[k] = p[k ^ 1];
        unsigned char* c = block + (src.fmt == 18 ? 0 : 8);
        u32 a = c[0] + 256u * c[1], b = c[2] + 256u * c[3];
        u32 colors[4] = {bcColor(a), bcColor(b)};
        if (a > b || src.fmt != 18) {
          colors[2] = mixColor(colors[0], colors[1], 2, 1);
          colors[3] = mixColor(colors[0], colors[1], 1, 2);
        } else
          colors[2] = mixColor(colors[0], colors[1], 1, 1);
        u64 alphas = 0;
        memcpy(&alphas, block, 8);
        for (unsigned i = 0; i < 16; i++) {
          if (x + (i & 3) >= src.w || y + (i >> 2) >= src.h) continue;
          u32 color = colors[(c[4 + i / 4] >> ((i & 3) * 2)) & 3];
          if (src.fmt == 19)
            color =
                (color & 0xffffff) | u32(((alphas >> (4 * i)) & 15) * 17 << 24);
          if (src.fmt == 20) {
            unsigned j = (alphas >> (16 + 3 * i)) & 7, a0 = block[0],
                     a1 = block[1];
            unsigned alpha = j < 2     ? block[j]
                             : a0 > a1 ? ((8 - j) * a0 + (j - 1) * a1) / 7
                             : j < 6   ? ((6 - j) * a0 + (j - 1) * a1) / 5
                             : j == 6  ? 0
                                       : 255;
            color = (color & 0xffffff) | (alpha << 24);
          }
          if (mask) {
            tex->coverage[(y + i / 4) * src.w + x + i % 4] = color & 255;
            continue;
          }
          if (glyph > 0)
            color = (color & 0xffffff) |
                    (u32(std::min(255.f, (color & 255) * glyph)) << 24);
          tex->pixels[(y + i / 4) * src.w + x + i % 4] = color;
        }
      }
  }
  DecodeQueue queue;
  unsigned asyncCount = 0, splitCount = 0, evicted = 0, hits = 0, miss = 0;
  static constexpr size_t MiB = 1024 * 1024;
  // Evict only enough cold entries to restore headroom. Never discard
  // current-frame data or a page snapshot still destined for the GL thread.
  void reclaim(size_t target, bool trim = false) {
    std::vector<std::pair<unsigned, u64>> candidates;
    for (const auto& [key, item] : cache) {
      const unsigned age = serial - item.last;
      if (!age || (trim && age <= 1)) continue;
      if (trim || age > (item.data->font ? 36000u : 90u) || bytes > target)
        candidates.emplace_back(age, key);
    }
    std::sort(candidates.rbegin(), candidates.rend());
    bool changed = false;
    for (auto [age, key] : candidates) {
      auto it = cache.find(key);
      if (!trim && bytes <= target &&
          age <= (it->second.data->font ? 36000u : 90u))
        continue;
      bytes -= it->second.data->bytes();
      cache.erase(it);
      ++evicted;
      changed = true;
    }
    if (changed) ++retired;
  }
  std::shared_ptr<Texture> decode(const u32* t, const uint8_t* base,
                                  u32 palAddr, unsigned palShift, float glyph,
                                  atlas::Vertex* vertices, unsigned count) {
    Source src(t);
    if (!src.valid()) return {};

    if ((src.fmt == 24) != bool(palAddr) || palAddr > kLimit - 16384 ||
        !std::isfinite(glyph) || glyph > 65536)
      return {};
    // Large BC atlases are sparsely sampled by UI text and pickup messages.
    // Decode only the block-aligned region touched by this batch. A one-texel
    // guard keeps bilinear filtering identical at the region boundary.
    if (vertices && count && src.bc && src.w >= 2048 && src.h >= 2048) {
      float l = 1, t = 1, r = 0, b = 0;
      bool valid = true;
      for (unsigned i = 0; i < count; ++i) {
        auto& v = vertices[i];
        if (!(v.clipW > 0 && v.u >= 0 && v.u <= 1 && v.v >= 0 && v.v <= 1)) {
          valid = false;
          break;
        }
        l = std::min(l, v.u);
        r = std::max(r, v.u);
        t = std::min(t, v.v);
        b = std::max(b, v.v);
      }
      if (valid) {
        unsigned x0 = unsigned(std::max(0.f, l * src.w - 1.f)) & ~255u;
        unsigned y0 = unsigned(std::max(0.f, t * src.h - 1.f)) & ~255u;
        unsigned x1 = std::min(src.w, (unsigned(r * src.w) + 257u) & ~255u);
        unsigned y1 = std::min(src.h, (unsigned(b * src.h) + 257u) & ~255u);
        for (unsigned i = 0; i < count; ++i) {
          auto& v = vertices[i];
          v.u = (v.u * src.w - x0) / (x1 - x0);
          v.v = (v.v * src.h - y0) / (y1 - y0);
        }
        src.xo += x0 / 4;
        src.yo += y0 / 4;
        src.w = x1 - x0;
        src.h = y1 - y0;
      }
    }
    const uint8_t* data = base + src.addr;
    auto fingerprint = [&](u64 k, u32 x) { return (k ^ x) * 1099511628211ull; };
    u64 key = fingerprint(
        fingerprint(fingerprint(1469598103934665603ull, t[0]), t[1]), t[2]);
    // Filter/wrap are draw state. Only swizzle and packed mip placement
    // contribute to decoded pixels, regardless of which sampler sees them.
    key = fingerprint(fingerprint(key, src.swiz), t[5] & 2048u);
    key = fingerprint(fingerprint(key, palAddr), palShift);
    key = fingerprint(key, std::bit_cast<u32>(glyph));
    if (src.bc) {
      key = fingerprint(key, src.xo | (src.yo << 16));
      key = fingerprint(key, src.w | (src.h << 16));
    }
    // Re-check content even when a level reuses an address.
    for (unsigned i = 0; i < 8; i++) {
      unsigned x = (src.w - 1) * ((i * 5 + 1) & 7) / 7, y = (src.h - 1) * i / 7;
      key = fingerprint(
          key, big(data +
                   (src.offset(src.bc ? x / 4 : x, src.bc ? y / 4 : y) & ~3u)));
    }
    if (palAddr) {
      // Color cycling can change entries far from the first 16 indices.
      auto [it, fresh] = palettes.try_emplace(palAddr, 1469598103934665603ull);
      if (fresh) {
        u64 a = 0, b = 1;
        for (unsigned i = 0; i < 4096; i += 2) {
          a = fingerprint(a, big(base + palAddr + i * 4));
          b = fingerprint(b, big(base + palAddr + i * 4 + 4));
        }
        it->second = a ^ std::rotl(b, 17);
      }
      key ^= it->second;
    }
    auto it = cache.find(key);
    if (it != cache.end()) {
      ++hits;
      it->second.last = serial;
      return it->second.data;
    }
    const bool mask = glyph < 0 && src.bc;
    const size_t cost = size_t(src.w) * src.h *
                        (mask           ? 1
                         : src.fmt == 3 ? 2
                                        : 4);
    ++miss;
    if (cost > 128 * MiB) return {};
    if (bytes + cost > 256 * MiB) reclaim(240 * MiB - cost);
    if (bytes + cost > 300 * MiB) {
      if (diagnostics())
        __android_log_print(5, "HoDScene",
                            "texture pressure kb=%zu request=%zu", bytes / 1024,
                            cost / 1024);
      return {};
    }
    auto tex = std::make_shared<Texture>();
    tex->w = src.w;
    tex->h = src.h;
    tex->id = next++;
    tex->font = src.bc && glyph != 0;
    if (mask)
      tex->coverage.resize(src.w * src.h);
    else if (src.fmt == 3)
      tex->packed = std::make_unique_for_overwrite<uint16_t[]>(src.w * src.h);
    else
      tex->pixels.resize(src.w * src.h);
    if (src.bc) {
      // Bound staging to 4 MiB/job. Copy only complete touched blocks, not
      // the entire 4096x4096 atlas. The GL thread fences on first use only.
      const unsigned cols = (src.w + 3) / 4, rows = (src.h + 3) / 4;
      const size_t size = size_t(cols) * rows << src.log;
      if (cost >= 65536 && size <= 4194304) {
        auto blocks = std::make_unique_for_overwrite<uint8_t[]>(size);
        for (unsigned y = 0; y < rows; ++y)
          for (unsigned x = 0; x < cols; ++x)
            memcpy(blocks.get() + ((y * cols + x) << src.log),
                   data + src.offset(x, y), 1u << src.log);
        auto linear = src;
        linear.pitch = cols;
        linear.tile = false;
        linear.xo = linear.yo = 0;
        tex->decoded = queue.post(
            [linear, blocks = std::move(blocks), tex, glyph, mask]() {
              decodeBlocks(linear, blocks.get(), tex.get(), glyph, mask);
            });
      }
      if (tex->decoded.valid())
        ++asyncCount;
      else
        decodeBlocks(src, data, tex.get(), glyph, mask);
    } else if (src.fmt == 3) {
      // Huge tiled maps: parallelize directly from guest RAM without
      // allocating a second 40+ MiB staging image. Fence inside this draw.
      auto rows = [&](unsigned start, unsigned end) noexcept {
        // An Xenos tiled 16-bit row is contiguous within every group of
        // eight aligned texels. Swap bytes and rotate A1RGB5 to RGB5A1.
        for (unsigned y = start; y < end; ++y) {
          auto* out = tex->packed.get() + y * src.w;
          unsigned x = 0;
          for (; x + 8 <= src.w; x += 8) {
            const auto be = vld1q_u8(data + src.offset(x, y));
            const auto rgb = vreinterpretq_u16_u8(vrev16q_u8(be));
            vst1q_u16(out + x, vsriq_n_u16(vshlq_n_u16(rgb, 1), rgb, 15));
          }
          for (; x < src.w; ++x) {
            auto* p = data + src.offset(x, y);
            unsigned v = unsigned(p[0]) * 256 + p[1];
            out[x] = uint16_t((v << 1) | (v >> 15));
          }
        }
      };
      std::future<void> work;
      const unsigned half = (src.h / 2) & ~31u;
      if (cost >= 1048576 && half)
        work = queue.post([&] { rows(half, src.h); });
      rows(0, work.valid() ? half : src.h);
      if (work.valid()) {
        work.get();
        ++splitCount;
      }
    } else {
      for (unsigned y = 0; y < src.h; ++y)
        for (unsigned x = 0; x < src.w; ++x) {
          auto* p = data + src.offset(x, y);
          u32 c;
          if (src.fmt == 6)
            c = argb(big(p));
          else {
            unsigned v = unsigned(p[0]) * 256 + p[1];
            c = argb(big(base + palAddr + (((v + palShift) & 4095u) * 4)));
            if (!v || !(c >> 24)) c = 0;
          }
          tex->pixels[y * src.w + x] = c;
        }
    }
    bytes += tex->bytes();
    cache[key] = {tex, serial};
    return tex;
  }
  // The chapter overview renders a textured model into a small offscreen
  // color/depth target, later referenced as an ordinary sprite texture.
  bool model(const u32* r, const uint8_t* base, unsigned code, unsigned count) {
    if ((code & 255) != 6 || (code >> 8) >= 96 || count < 3 || count > 32768 ||
        (r[0x21fc] & 0x8c0) || r[0x2102] || r[0x21fb] >> 30 != 1 ||
        (r[0x21fb] & 0xffffff) < count || r[0x2201] != 0x10001 ||
        r[0x2200] != 0x700736 || r[0x2205] != 0x18002 || f32(r[0x4409]) != 1 ||
        f32(r[0x2110]) != 512 || f32(r[0x2112]) != 300 || r[0x2080] ||
        r[0x2081] || r[0x2082] != 0x02580400)
      return false;
    const auto* vf = r + 0x4800 + 2 * (code >> 8);
    u32 addr = vf[0] & ~3u, ind = r[0x21fa] & ~1u;
    if (!addr || !ind || (vf[0] & 3) != 3 || (vf[1] & 3) != 2 ||
        ind >= kLimit - count * 2 || addr >= kLimit - 20)
      return false;
    if (!frame.building) {
      frame.building = frame.targets[0] ? 2 : 1;
      if (frame.targets[frame.building - 1]) return false;
    }
    auto data = decode(r + 0x4800, base, 0, 0, 0, nullptr, 0);
    if (!data) return false;
    float m[16];
    memcpy(m, r + 0x4048, sizeof m);
    auto coord = [&](float x, float y, float z, int k) {
      return x * m[k] + y * m[k + 4] + z * m[k + 8] + m[k + 12];
    };
    bigBatch.resize(count);
    for (unsigned i = 0; i < count; i++) {
      auto* p = base + ind + i * 2;
      unsigned index = (unsigned(p[0]) << 8) | p[1];
      if (index >= ((vf[1] >> 2) & 0xffffff) / 5 ||
          index >= (kLimit - addr) / 20)
        return false;
      auto* v = base + addr + 20 * index;
      float x = f32(big(v)), y = f32(big(v + 4)), z = f32(big(v + 8));
      float sx = coord(x, y, z, 0), sy = coord(x, y, z, 1),
            cw = coord(x, y, z, 3);
      float cz = 2 * coord(x, y, z, 2) - cw;
      if (!std::isfinite(sx + sy + cw + cz)) return false;
      u32 uv = big(v + 16);
      bigBatch[i] = {
          sx * .5f + .5f,
          .5f - sy * .5f,
          half16(uv >> 16),
          half16(uv),
          {f32(r[0x405c]), f32(r[0x405d]), f32(r[0x405e]), f32(r[0x405f])},
          cw,
          cz};
    }
    unsigned first = frame.vertices.size();
    for (unsigned i = 2; i < count; i++) {
      frame.vertices.push_back(bigBatch[i - 2 + (i & 1)]);
      frame.vertices.push_back(bigBatch[i - 1 - (i & 1)]);
      frame.vertices.push_back(bigBatch[i]);
    }
    frame.batches.push_back({data, first, 3 * (count - 2), 0x10001, 0, 0, 1024,
                             600, true, false, false, frame.building});
    ++frame.converted;
    return true;
  }
  bool draw(const u32* r, const uint8_t* base, u64 vs, u64 ps, unsigned code,
            unsigned count, unsigned firstVertex = 0) {
    if (epoch != generation.load(std::memory_order_relaxed)) reset();
    int mode = sceneMode.load(std::memory_order_relaxed);
    if (!mode) {
      if (!r) {
        routed.store(false);
        frame.clear();
        bypass = false;
        good = 0;
        passes = 0;
      }
      return false;
    }
    if (!r) {
      bool skip = false;
      if (mode) {
        ++serial;
        palettes.clear();
        char prop[PROP_VALUE_MAX]{};
        __system_property_get("debug.hod.compare", prop);
        compare = prop[0] == '1';

        const bool complete = !code && !compare && !frame.failed &&
                              passes == 2 && !frame.building &&
                              frame.converted > 0;
        if (complete)
          ++good;
        else
          good = 0;
        if (complete && good >= 3) {
          std::lock_guard guard(sceneLock);
          if (wakeFd >= 0) {
            routed.store(true);
            frame.serial = serial;
            memcpy(frame.gamma.data(), base, sizeof(frame.gamma));
            std::swap(frame, pending);
            const uint64_t one = 1;
            skip = write(wakeFd, &one, sizeof(one)) == sizeof(one);
            if (skip) ++fastFrames;
          }
          if (!skip) {
            good = 0;
            sceneMode.store(0);
            __android_log_print(
                ANDROID_LOG_WARN, "HoDScene",
                "No GL consumer, returning to the guest compositor");
          }
        }
        if (!skip && bypass) {
          // A newly encountered effect invalidated this frame after some
          // Vulkan draws were omitted. Never display a partial scene.
          skip = true;
          ++holds;
        }
        routed.store(skip);
        if (diagnostics() && serial % 120 == 0) {
          __android_log_print(4, "HoDScene",
                              "frame=%u native=%u held=%u maps=%u passes=%u "
                              "ui=%u tex=%zu kb=%zu",
                              serial, fastFrames, holds, maps, passes, code,
                              cache.size(), bytes / 1024);
          __android_log_print(
              4, "HoDCache",
              "hit=%u miss=%u async=%u split=%u evict=%u pages=%u/%u", hits,
              miss, asyncCount, splitCount, evicted, pageHit, pageTotal);
          hits = miss = asyncCount = splitCount = evicted = pageHit =
              pageTotal = 0;
          fastFrames = holds = 0;
        }
        maps = passes = 0;
        bypass = false;
        if (trimRequested.exchange(false))
          reclaim(0, true);
        else if (serial % 120 == 0 || bytes > 256 * MiB)
          reclaim(240 * MiB);
      }
      frame.clear();
      return skip;
    }
    // The two full-screen composition passes have their own GL targets.
    // Their resolves carry no pixels for the CPU. Never suppress arbitrary
    // readbacks, including depth or color resolves of other sizes/formats.
    const bool direct = good >= 3 && !compare && !frame.failed;
    if (code == 0x80000000u) {
      const auto control = r[0x2318], size = r[0x231a], format = r[0x231b];
      const bool color = control == 0x100000 && format == 0x1000302;
      const bool stage =
          size == 0x02580400 && (color || (control == 4 && format == 0x4302));
      const bool display =
          size == 0x04380780 &&
          (color || (control == 0x100100 && format == 0x1000302) ||
           (control == 0x100000 && format == 0x1000300));
      if (size == 0x04380780 && control == 0x100100 && format == 0x1000302)
        resolvePage(r[0x2319]);
      if (frame.building && stage && color) {
        frame.targets[frame.building - 1] = r[0x2319];
        frame.building = 0;
      }
      if (!direct || (!stage && !display)) return false;
      bypass = true;
      return true;
    }
    if (frame.failed) return false;
    ++frame.total;
    if (vs == kFence && !ps && count == 1 && r[0x2104] == 0 && r[0x2200] == 0) {
      // Preserve queries and any command-processor side effects.
      return false;
    }
    if (vs == kClear && (ps == kFlat || !ps)) {
      if (!direct || (count != 3 && count != 6)) return false;
      // The GLES pass clears its own color target, without a depth buffer.
      bypass = true;
      return true;
    }
    if (vs == kCompose && ps == 0x6e57a6e305d5d69bull) {
      ++passes;
      return bypass;
    }
    auto bad = [&](int why) {
      if (mode && diagnostics() && !frame.failed &&
          (serial % 120 == 0 || bypass)) {
        __android_log_print(ANDROID_LOG_INFO, "HoDScene",
                            "fallback=%d vs=%llx ps=%llx code=%x n=%u", why,
                            (unsigned long long)vs, (unsigned long long)ps,
                            code, count);
      }
      ++frame.failed;
      return false;
    };
    if (vs == 0x9a7c89d7d4dcba82ull && ps == 0x694d83390491d660ull) {
      if (frame.failed || !model(r, base, code, count)) return bad(13);
      if (direct) bypass = true;
      return direct;
    }
    unsigned prim = code & 255;
    // The title fade shader multiplies max(texture, c23) by vertex
    // color. With c23 all ones the sampled texel is immaterial.
    bool fade = vs == kText && ps == kFade && f32(r[0x405c]) == 1 &&
                f32(r[0x405d]) == 1 && f32(r[0x405e]) == 1 &&
                f32(r[0x405f]) == 1;
    bool text = vs == kText && (ps == kFont || ps == kFade);
    std::array<float, 4> floorColor{};
    if (text && ps == kFade && !fade) {
      for (unsigned i = 0; i < 4; ++i) {
        floorColor[i] = f32(r[0x405c + i]);
        if (!std::isfinite(floorColor[i])) return bad(14);
      }
    }
    const bool flash = ps == kFlash;
    const bool indexed = ps == kPalette || flash;
    if (!(text || (vs == kSprite && (ps == kTint || indexed || ps == kGlyph)) ||
          (vs == kSolid && ps == kFlat)))
      return bad(1);
    const bool rect = prim == 8 && vs == kSolid && count == 3;
    if ((!rect && prim != 13 && prim != 5 && prim != 6 && prim != 4) ||
        (prim == 13 && count % 4) || (prim == 4 && count % 3) || count < 3 ||
        count > 32768 || (r[0x21fc] & 0xc0) != 0x80 || r[0x2102] != 0 ||
        (code >> 8) >= 96)
      return bad(2);
    auto* vf = r + 0x4800 + 2 * (code >> 8);
    unsigned addr = vf[0] & ~3u;
    unsigned stride = text ? 3 : 5;
    if ((vf[0] & 3) != 3 || (vf[1] & 3) != 2 ||
        ((vf[1] >> 2) & 0xffffff) < count * stride ||
        addr >= kLimit - count * stride * 4)
      return bad(3);
    // Text runs are quad lists with non-adjacent atlas UVs. Restrict each
    // region to a glyph, then let adjacent draws sharing a tile coalesce.
    if (prim == 13 && count > 4 && (text || ps == kGlyph)) {
      Source atlasSource(r + 0x4800);
      if (atlasSource.bc && atlasSource.w >= 2048 && atlasSource.h >= 2048) {
        bool owned = true;
        for (unsigned i = 0; i < count; i += 4) {
          owned &= draw(r, base, vs, ps, code, 4, i);
          if (frame.failed) return false;
        }
        return owned;
      }
    }
    const auto* src = base + addr + firstVertex * stride * 4;
    const auto* matrix = r + 0x4000 + 72;
    float m[16];
    memcpy(m, matrix, sizeof(m));
    if (f32(r[0x2110]) != 960 || f32(r[0x2112]) != 540 || r[0x2080])
      return bad(4);
    unsigned mask = 15;
    std::array<atlas::Vertex, 4> tmp{};
    if (count > 4) {
      if (frame.failed) return false;
      bigBatch.resize(count);
    }
    auto* vv = count > 4 ? bigBatch.data() : tmp.data();
    for (unsigned i = 0; i < count; ++i) {
      const uint8_t* input = src + i * stride * 4;
      u32 xy = big(input), zw = big(input + 4);
      if (!text && (zw & 65535) != 0x3c00) return bad(5);
      float x = half16(xy >> 16), y = half16(xy);
      float z = half16(zw >> 16);
      float sx = x * m[0] + y * m[4] + z * m[8] + m[12],
            sy = x * m[1] + y * m[5] + z * m[9] + m[13];
      float cw = text ? 1 : x * m[3] + y * m[7] + z * m[11] + m[15];
      float cz =
          text ? 0 : 2.f * (x * m[2] + y * m[6] + z * m[10] + m[14]) - cw;
      if (!std::isfinite(cz) || !std::isfinite(cw)) return bad(9);
      if (text) {
        sx = x;
        sy = y;
      }
      if (!std::isfinite(sx) || !std::isfinite(sy)) return bad(6);
      if (cw != 1) mask = 0;
      mask &= (sx < -1.01f ? 1 : 0) | (sx > 1.01f ? 2 : 0) |
              (sy < -1.01f ? 4 : 0) | (sy > 1.01f ? 8 : 0);
      if (mode) {
        auto uv = big(input + (text ? 4 : 16));
        auto tint = big(input + (text ? 8 : 12));
        vv[i] = {sx * .5f + .5f,
                 .5f - sy * .5f,
                 half16(uv >> 16),
                 half16(uv),
                 {float(tint & 255) / 255, float((tint >> 8) & 255) / 255,
                  float((tint >> 16) & 255) / 255, float(tint >> 24) / 255},
                 cw,
                 cz};
        if (text) {
          auto& q = vv[i];
          q.u = q.u * f32(matrix[56]) + f32(matrix[58]);
          q.v = q.v * f32(matrix[57]) + f32(matrix[59]);
          q.c.r *= f32(matrix[16]);
          q.c.g *= f32(matrix[17]);
          q.c.b *= f32(matrix[18]);
          q.c.a *= f32(matrix[19]);
        }
      }
    }
    // A one percent guard band keeps near-boundary rasterization untouched.
    if (mask && r[0x2200] == 0x700730 && r[0x2104] == 15 &&
        (r[0x2205] == 0x18000 || r[0x2205] == 0x10000)) {
      ++frame.culled;
      return true;
    }
    if (frame.failed) return false;
    auto* tex = r + 0x4800;
    auto* palette = r + 0x4806;
    std::shared_ptr<Texture> data;
    const unsigned page = ps == kTint && (tex[1] & 63) == 6 &&
                                  Source(tex).w == 1920 && Source(tex).h == 1080
                              ? readPage(tex[1] & ~4095u)
                              : 0;
    const unsigned faces = page ? (r[0x2205] & 7u) : 0;
    unsigned sampled = 0;
    if (ps == kTint && Source(tex).w == 1024 && Source(tex).h == 600) {
      for (unsigned i = 0; i < 2; i++)
        if (frame.targets[i] && frame.targets[i] == (tex[1] & ~4095u))
          sampled = i + 1;
    }
    if (page || sampled) {
      for (unsigned i = 0; i < count; ++i) vv[i].v = 1.f - vv[i].v;
    } else if (ps != kFlat && !fade) {
      unsigned palAddr = indexed ? (palette[1] & ~4095u) : 0;
      unsigned shift = 0;
      if (indexed) {
        const float p = f32(r[0x4400 + 13]);
        if (p >= 0 && p <= 1) shift = unsigned(std::round(p * 4096));
      }
      data = decode(tex, base, palAddr, shift,
                    ps == kFont    ? -1
                    : ps == kGlyph ? f32(r[0x4400 + 12])
                                   : 0,
                    vv, count);
      if (!data) return bad(7);
    }
    if (count >= 32 && prim == 6 && (tex[1] & 63) == 3) {
      ++maps;
    }
    // First require consecutive complete frames. On a backend change
    // never show a partial frame. See swap handling above.
    if (good >= 3 && !compare) bypass = true;
    unsigned first = frame.vertices.size();
    auto vertex = [&](unsigned i) { frame.vertices.push_back(vv[i]); };
    if (rect) {
      // A Xenos rectangle list supplies three corners. Only accept
      // axis-aligned, uniform-color UI rectangles in this path.
      auto a = vv[0], b = vv[1], c = vv[2];
      auto same = [&](const atlas::Vertex& v) {
        return v.clipW == 1 && v.c.r == a.c.r && v.c.g == a.c.g &&
               v.c.b == a.c.b && v.c.a == a.c.a;
      };
      if (!same(a) || !same(b) || !same(c)) return bad(11);
      if (a.x == b.x || a.y == b.y) {
        if (a.x != c.x && a.y != c.y)
          std::swap(b, c);
        else
          std::swap(a, c);
      }
      if (!((a.x == c.x && b.y == c.y) || (a.y == c.y && b.x == c.x)))
        return bad(12);
      auto d = c;
      d.x = a.x + b.x - c.x;
      d.y = a.y + b.y - c.y;
      frame.vertices.insert(frame.vertices.end(), {a, c, b, a, b, d});
    } else if (prim == 13) {
      for (unsigned i = 0; i < count; i += 4) {
        vertex(i);
        vertex(i + 1);
        vertex(i + 2);
        vertex(i);
        vertex(i + 2);
        vertex(i + 3);
      }
    } else if (prim == 4)
      frame.vertices.insert(frame.vertices.end(), vv, vv + count);
    else
      for (unsigned i = 2; i < count; i++) {
        unsigned a = prim == 6 ? i - 2 : 0, b = i - 1;
        if (count > 16 && vv[a].clipW == 1 && vv[b].clipW == 1 &&
            vv[i].clipW == 1) {
          auto outside = [](float x, float y, float z) {
            return (x < -.001f && y < -.001f && z < -.001f) ||
                   (x > 1.001f && y > 1.001f && z > 1.001f);
          };
          if (outside(vv[a].x, vv[b].x, vv[i].x) ||
              outside(vv[a].y, vv[b].y, vv[i].y))
            continue;
        }
        vertex(a);
        vertex(b);
        vertex(i);
      }
    unsigned n = unsigned(frame.vertices.size()) - first;
    int l = r[0x2081] & 16383, t = (r[0x2081] >> 16) & 16383,
        rr = r[0x2082] & 16383, b = (r[0x2082] >> 16) & 16383;
    bool smooth =
        indexed ? f32(r[0x4400 + 12]) != 1 : ((tex[3] >> 19) & 3) == 1;
    unsigned blend = r[0x2201];
    if (blend == 0x1610706) frame.book = true;
    if (frame.batches.size() > frame.resolved) {
      auto& prev = frame.batches.back();
      if (!prev.target && prev.sampled == sampled && prev.flash == flash &&
          prev.floorColor == floorColor && prev.page == page &&
          prev.faces == faces && prev.texture == data && prev.blend == blend &&
          prev.smooth == smooth && prev.l == l && prev.t == t && prev.r == rr &&
          prev.b == b) {
        prev.count += n;
        ++frame.converted;
        return bypass;
      }
    }
    frame.batches.push_back({data, first, n, blend, l, t, rr, b, smooth, page,
                             flash, 0, sampled, faces, floorColor});
    ++frame.converted;
    return bypass;
  }
};
bool submit(const u32* regs, const uint8_t* base, u64 vs, u64 ps, unsigned code,
            unsigned count) {
  static thread_local Stream stream;
  try {
    return stream.draw(regs, base, vs, ps, code, count);
  } catch (...) {
    ++stream.frame.failed;
    return false;
  }
}
struct SceneGL {
  atlas::Canvas renderer;
  struct Slot {
    GLuint name;
    std::weak_ptr<Texture> owner;
  };
  std::unordered_map<u64, Slot> textures;
  struct PageGL {
    GLuint name = 0;
    std::weak_ptr<const Page> source;
  };
  std::array<PageGL, kPages> sheets{};
  GLuint white = 0, fbo = 0, scene = 0, curve = 0, post = 0;
  GLuint models[2]{}, depth = 0;
  void renderModels() {
    if (!image.targets[0]) return;
    if (!depth) {
      glGenRenderbuffers(1, &depth);
      glBindRenderbuffer(GL_RENDERBUFFER, depth);
      glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1024, 600);
      glGenTextures(2, models);
      for (auto name : models) {
        glBindTexture(GL_TEXTURE_2D, name);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1024, 600);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      }
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, depth);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_CULL_FACE);
    glViewport(0, 0, 1024, 600);
    unsigned current = 0;
    for (auto& batch : image.batches) {
      if (!batch.target) continue;
      if (current != batch.target) {
        current = batch.target;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, models[current - 1], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
          throw std::runtime_error("Model FBO");
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      }
      bind(upload(batch.texture), true);
      glDrawArrays(GL_TRIANGLES, batch.first, batch.count);
    }
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glEnable(GL_SCISSOR_TEST);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           scene, 0);
    glViewport(0, 0, width, height);
  }
  GLint flashUniform = -1, floorUniform = -1;
  GLuint samplers[2]{};
  unsigned lastRetired = 0;
  int filter = -1, blendMode = -1, lastFaces = -1;
  std::array<float, 4> floorColor{};
  std::array<int, 4> clip{};
  GLuint boundTexture = 0;
  bool hasClip = false;
  unsigned draws = 0, updates = 0;
  void resetBatchState() {
    filter = blendMode = lastFaces = -1;
    boundTexture = 0;
    hasClip = false;
    if (floorColor != std::array<float, 4>{}) {
      floorColor = {};
      glUniform4fv(floorUniform, 1, floorColor.data());
    }
  }
  void bind(GLuint name, bool smooth) {
    if (filter != int(smooth)) {
      filter = int(smooth);
      glBindSampler(0, samplers[filter]);
      ++updates;
    }
    if (boundTexture != name) {
      boundTexture = name;
      glBindTexture(GL_TEXTURE_2D, name);
      ++updates;
    }
  }
  int width = 0, height = 0;
  std::array<u32, 256> previous{};
  bool initialized = false, identity = false;
  int offsetX = 0, offsetY = 0;
  void target(int w, int h) {
    if (!fbo) {
      glGenSamplers(2, samplers);
      for (int i = 0; i < 2; ++i) {
        glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER,
                            i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER,
                            i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      }
      floorUniform = glGetUniformLocation(renderer.program, "floorColor");
      flashUniform = glGetUniformLocation(renderer.program, "flash");
      const GLuint vs = renderer.compile(GL_VERTEX_SHADER, R"(#version 300 es
out highp vec2 uv;
void main(){
  uv=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
  gl_Position=vec4(uv*2.-1.,0.,1.);
})");
      const GLuint fs = renderer.compile(GL_FRAGMENT_SHADER, R"(#version 300 es
precision highp float;
uniform sampler2D screenImage, gammaCurve;
in highp vec2 uv;
out vec4 pixel;
void main(){
  ivec3 c=ivec3(texture(screenImage,uv).rgb*255.+.5);
  pixel=vec4(texelFetch(gammaCurve,ivec2(c.r,0),0).r,
             texelFetch(gammaCurve,ivec2(c.g,0),0).g,
             texelFetch(gammaCurve,ivec2(c.b,0),0).b,1.);
})");
      post = glCreateProgram();
      glAttachShader(post, vs);
      glAttachShader(post, fs);
      glLinkProgram(post);
      glDeleteShader(vs);
      glDeleteShader(fs);
      GLint ok = 0;
      glGetProgramiv(post, GL_LINK_STATUS, &ok);
      if (!ok) throw std::runtime_error("LUT shader link");
      glUseProgram(post);
      glUniform1i(glGetUniformLocation(post, "gammaCurve"), 1);
      glGenFramebuffers(1, &fbo);
      glGenTextures(1, &curve);
      glBindTexture(GL_TEXTURE_2D, curve);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 256, 1);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glGenTextures(1, &scene);
    }
    if (!initialized || previous != image.gamma) {
      initialized = true;
      identity = true;
      std::array<u32, 256> lut{};
      for (unsigned i = 0; i < lut.size(); ++i) {
        auto entry = image.gamma[i];
        auto channel = [&](unsigned n) {
          return (((entry >> n) & 1023u) * 255 + 511) / 1023;
        };
        lut[i] = rgba(channel(20), channel(10), channel(0), 255);
        identity &= lut[i] == rgba(i, i, i, 255);
      }
      glBindTexture(GL_TEXTURE_2D, curve);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                      lut.data());
      previous = image.gamma;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (width != w || height != h) {
      width = w;
      height = h;
      glBindTexture(GL_TEXTURE_2D, scene);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, nullptr);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                             GL_TEXTURE_2D, scene, 0);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("scene FBO");
    }
  }
  Frame image;
  // Only called on the GL looper. CPU snapshots are still authoritative,
  // including pages referenced by the next frame after resume.
  void trim() {
    for (auto& sheet : sheets) {
      if (sheet.name) glDeleteTextures(1, &sheet.name);
      sheet = {};
    }
    if (depth) {
      glDeleteRenderbuffers(1, &depth);
      glDeleteTextures(2, models);
      depth = models[0] = models[1] = 0;
    }
    for (auto i = textures.begin(); i != textures.end();) {
      auto owner = i->second.owner.lock();
      bool visible =
          owner &&
          std::any_of(image.batches.begin(), image.batches.end(),
                      [&](const Batch& b) { return b.texture == owner; });
      if (!visible) {
        glDeleteTextures(1, &i->second.name);
        i = textures.erase(i);
      } else
        ++i;
    }
    if (diagnostics())
      __android_log_print(4, "HoDCanvas", "trimmed GL cache, retained=%zu",
                          textures.size());
  }
  ~SceneGL() {
    glDeleteSamplers(2, samplers);
    for (auto& [id, slot] : textures) glDeleteTextures(1, &slot.name);
    if (depth) glDeleteRenderbuffers(1, &depth);
    glDeleteTextures(2, models);
    if (fbo) glDeleteFramebuffers(1, &fbo);
    if (post) glDeleteProgram(post);
    for (auto& sheet : sheets) glDeleteTextures(1, &sheet.name);
    glDeleteTextures(1, &scene);
    glDeleteTextures(1, &curve);
    if (white) glDeleteTextures(1, &white);
  }
  GLuint upload(const std::shared_ptr<Texture>& t) {
    if (!t && white) return white;
    if (t) {
      auto i = textures.find(t->id);
      if (i != textures.end() && i->second.owner.lock() == t)
        return i->second.name;
    }
    if (t && t->decoded.valid()) t->decoded.get();
    GLuint name;
    glGenTextures(1, &name);
    glBindTexture(GL_TEXTURE_2D, name);
    boundTexture = name;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    u32 solid = ~0u;
    if (t && !t->coverage.empty()) {
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, t->w, t->h, 0, GL_RED,
                   GL_UNSIGNED_BYTE, t->coverage.data());
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      for (GLenum param :
           {GL_TEXTURE_SWIZZLE_R, GL_TEXTURE_SWIZZLE_G, GL_TEXTURE_SWIZZLE_B})
        glTexParameteri(GL_TEXTURE_2D, param, GL_ONE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_RED);
    } else if (t && t->packed) {
      glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB5_A1, t->w, t->h, 0, GL_RGBA,
                   GL_UNSIGNED_SHORT_5_5_5_1, t->packed.get());
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    } else
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t ? t->w : 1, t ? t->h : 1, 0,
                   GL_RGBA, GL_UNSIGNED_BYTE, t ? t->pixels.data() : &solid);
    if (t)
      textures[t->id] = {name, t};
    else
      white = name;
    return name;
  }
  bool flashing = false;
  void drawBatch(const Batch& batch, int sw, int sh) {
    // A turning sheet has front and back geometry. The two faces often
    // reference different textures even when they occupy the same pixels.
    ++draws;
    if (lastFaces != int(batch.faces)) {
      ++updates;
      lastFaces = int(batch.faces);
      if (batch.faces & 3u) {
        glEnable(GL_CULL_FACE);
        glFrontFace(batch.faces & 4u ? GL_CW : GL_CCW);
        glCullFace((batch.faces & 3) == 3 ? GL_FRONT_AND_BACK
                   : (batch.faces & 1)    ? GL_FRONT
                                          : GL_BACK);
      } else {
        glDisable(GL_CULL_FACE);
      }
    }
    if (floorColor != batch.floorColor) {
      floorColor = batch.floorColor;
      glUniform4fv(floorUniform, 1, floorColor.data());
    }
    if (flashing != batch.flash) {
      flashing = batch.flash;
      glUniform1i(flashUniform, flashing);
    }
    auto name = batch.page      ? sheets[batch.page - 1].name
                : batch.sampled ? models[batch.sampled - 1]
                                : upload(batch.texture);
    bind(name, batch.smooth);
    int additive = (batch.blend & 0x1f00) == 0x100;
    if (blendMode != additive) {
      blendMode = additive;
      ++updates;
      glBlendFuncSeparate(GL_SRC_ALPHA,
                          additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                          GL_ONE_MINUS_SRC_ALPHA);
    }
    std::array<int, 4> rect{batch.l, batch.t, batch.r, batch.b};
    if (!hasClip || clip != rect) {
      hasClip = true;
      clip = rect;
      ++updates;
      glScissor(offsetX + batch.l * sw / 1920,
                offsetY + (1080 - batch.b) * sh / 1080,
                std::max(0, (batch.r - batch.l) * sw / 1920),
                std::max(0, (batch.b - batch.t) * sh / 1080));
    }
    renderer.bound = name;
    glDrawArrays(GL_TRIANGLES, batch.first, batch.count);
  }
  void paintPages() {
    for (unsigned i = 0; i < kPages; ++i) {
      auto& content = image.pages[i];
      auto& sheet = sheets[i];
      if (!content || sheet.source.lock() == content) continue;
      if (!sheet.name) {
        glGenTextures(1, &sheet.name);
        glBindTexture(GL_TEXTURE_2D, sheet.name);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1920, 1080);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      }
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                             GL_TEXTURE_2D, sheet.name, 0);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Page FBO");
      glViewport(0, 0, 1920, 1080);
      glDisable(GL_SCISSOR_TEST);
      glClearColor(0, 0, 0, 0);
      glClear(GL_COLOR_BUFFER_BIT);
      glEnable(GL_SCISSOR_TEST);
      glBufferData(GL_ARRAY_BUFFER,
                   content->vertices.size() * sizeof(atlas::Vertex),
                   content->vertices.data(), GL_STREAM_DRAW);
      resetBatchState();
      for (const auto& batch : content->batches) drawBatch(batch, 1920, 1080);
      sheet.source = content;
    }
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           scene, 0);
  }
  bool paint(int w, int h, int sw, int sh) {
    if (!sceneMode.load()) return false;
    {
      std::lock_guard guard(sceneLock);
      if (!pending.serial || pending.serial == image.serial) return false;
      std::swap(pending, image);
      pending.clear();
      pending.serial = 0;
    }
    if (image.batches.empty() || image.failed) return false;
    const auto revision = retired.load();
    if (lastRetired != revision || image.serial % 60 == 0) {
      lastRetired = revision;
      for (auto i = textures.begin(); i != textures.end();) {
        if (i->second.owner.expired()) {
          glDeleteTextures(1, &i->second.name);
          i = textures.erase(i);
        } else
          ++i;
      }
    }
    glActiveTexture(GL_TEXTURE0);
    target(sw, sh);
    glUseProgram(renderer.program);
    glBindVertexArray(renderer.vao);
    glBindBuffer(GL_ARRAY_BUFFER, renderer.buffer);
    glEnable(GL_BLEND);
    flashing = false;
    glUniform1i(flashUniform, 0);
    offsetX = offsetY = 0;
    if (image.readingPages) paintPages();
    // A byte-exact identity curve needs neither a second full-screen draw
    // nor a render-target store and reload on tile-based GPUs.
    const bool direct = identity && !image.targets[0];
    if (direct) {
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      offsetX = (w - sw) / 2;
      offsetY = (h - sh) / 2;
    }
    glUniform1i(flashUniform, 0);
    flashing = false;
    glDisable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    renderer.viewport(offsetX, offsetY, sw, sh, 1920, 1080);
    glEnable(GL_SCISSOR_TEST);
    const auto start = image.readingPages ? image.resolved : 0;
    unsigned base = 0;
    if (start && !image.targets[0] && start < image.batches.size()) {
      base = image.batches[start].first;
      for (unsigned i = start; i < image.batches.size(); ++i)
        image.batches[i].first -= base;
    }
    glBufferData(GL_ARRAY_BUFFER,
                 (image.vertices.size() - base) * sizeof(atlas::Vertex),
                 base ? image.vertices.data() + base : image.vertices.data(),
                 GL_STREAM_DRAW);
    // Battle captions share the book blend state but are not re-sampled.
    if (image.book && !image.readingPages)
      std::stable_partition(
          image.batches.begin(), image.batches.end(),
          [](const Batch& batch) { return batch.blend != 0x1610706; });
    resetBatchState();
    renderModels();
    for (unsigned i = start; i < image.batches.size(); ++i) {
      auto& batch = image.batches[i];
      if (!batch.target) drawBatch(batch, sw, sh);
    }
    glDisable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_BLEND);
    glBindSampler(0, 0);
    if (diagnostics() && image.serial % 120 == 0) {
      __android_log_print(4, "HoDGL", "draws=%u state_changes=%u direct=%d",
                          draws, updates, int(direct));
      draws = updates = 0;
    }
    if (direct) return true;
    glUseProgram(post);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, curve);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport((w - sw) / 2, (h - sh) / 2, sw, sh);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
  }
};
}  // namespace
extern "C" JNIEXPORT jlong JNICALL
Java_net_dojutsu_harmony_NativeCanvas_scene(JNIEnv*, jclass, jint mode) {
  routed.store(false);
  std::lock_guard guard(sceneLock);
  sceneMode.store(wakeFd >= 0 ? mode : 0);
  ++generation;
  return reinterpret_cast<jlong>(&submit);
}
