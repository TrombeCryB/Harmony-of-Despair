// Native 2D bounds helpers. Keep both generated implementations for unusual
// inputs. No changes to the collision rules, order of updates or frame clock.
#include "harmonyrecomp_pch.h"
#include <bit>
#include <cmath>

REX_EXTERN(__imp__sub_825FF700);
REX_EXTERN(__imp__sub_825FFA78);

namespace {
inline float read_float(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(REX_LOAD_U32(address));
}
inline void write_float(uint8_t* base, uint32_t address, float value) {
  REX_STORE_U32(address, std::bit_cast<uint32_t>(value));
}
// Only use the scalar path in the normal range of world coordinates.
// Retain guest handling of special values and denormals.
inline bool ordinary(float x) {
  uint32_t mag = std::bit_cast<uint32_t>(x) & 0x7fffffff;
  return mag == 0 || (mag >= 0x20000000 && mag <= 0x5e000000);
}
inline bool overlaps(uint32_t out, uint32_t in) {
  return out - in < 8 || in - out < 16;
}
}  // namespace

extern "C" REX_FUNC(sub_825FF700) {
  const uint32_t out = ctx.r3.u32, a = ctx.r4.u32, b = ctx.r5.u32;
  if (overlaps(out,a) || overlaps(out,b) || ((a|b|out)&3)) {
    return __imp__sub_825FF700(ctx,base);
  }
  const float ax=read_float(base,a), ay=read_float(base,a+4);
  const float bx=read_float(base,b), by=read_float(base,b+4);
  // The generated routine reads the first guest lane from this vector.
  const float scale=read_float(base,0x821f88c0u);
  if (scale != 0.5f || !ordinary(ax) || !ordinary(ay) || !ordinary(bx) || !ordinary(by)
      || ax == bx || ay == by) return __imp__sub_825FF700(ctx,base);
  ctx.fpscr.disableFlushMode();
  write_float(base,out,(bx+ax)*scale);
  write_float(base,out+4,(by+ay)*scale);
  write_float(base,out+8,std::fabs((bx-ax)*scale));
  write_float(base,out+12,std::fabs((by-ay)*scale));
}

extern "C" REX_FUNC(sub_825FFA78) {
  const uint32_t p=ctx.r3.u32, box=ctx.r4.u32;
  if ((p|box)&3) return __imp__sub_825FFA78(ctx,base);
  const float x=read_float(base,p), y=read_float(base,p+4);
  const float cx=read_float(base,box), cy=read_float(base,box+4);
  const float ex=read_float(base,box+8), ey=read_float(base,box+12);
  if (!ordinary(x)||!ordinary(y)||!ordinary(cx)||!ordinary(cy)||!ordinary(ex)||!ordinary(ey))
    return __imp__sub_825FFA78(ctx,base);
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = x >= cx-ex && x <= cx+ex && y >= cy-ey && y <= cy+ey;
}
