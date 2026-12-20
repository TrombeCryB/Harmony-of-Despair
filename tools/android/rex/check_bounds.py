"""Build a standalone ARM64 native vs. generated geometry regression test."""
import sys, subprocess as sp
from pathlib import Path
out=Path(sys.argv[1]).resolve()
root=Path(__file__).resolve().parents[3]
src=root/'generated/default'
flags=sp.check_output(['ninja','-C',out,'-t','commands','hod_main']).decode().splitlines()
line=next(x for x in flags if x.endswith('native_bounds.cpp'))
code='#include "harmonyrecomp_pch.h"\n'
for name in ['__savegprlr_27','__restgprlr_27','sub_824D3CB8','sub_825FF700','sub_825FFA78']:
    key='DEFINE_REX_FUNC('+name+')'
    for file in src.glob('harmonyrecomp_recomp.*.cpp'):
        content=file.read_text()
        if key in content:
            body=content.split(key)[1].split('\n}')[0]
            code+='REX_EXTERN(__imp__'+name+')'+body+'\n}\n'
            break
    else:raise ValueError(name)
code=code.replace('\t__savegprlr_27(ctx','\t__imp____savegprlr_27(ctx').replace('\t__restgprlr_27(ctx','\t__imp____restgprlr_27(ctx').replace('\tsub_824D3CB8(ctx','\t__imp__sub_824D3CB8(ctx')
code+='#include "native_bounds.cpp"\n'
code+=r"""
#include <sys/mman.h>
#include <cstdio>
int main() {
  uint8_t* base=(uint8_t*)mmap(nullptr,0x83000000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
  if (base==MAP_FAILED) return 2;
  PPCContext ctx{};
  ctx.r1.u32=0x10000;
  ctx.fpscr.InitHost();
  unsigned seed=17;
  auto value = [&] {seed=seed*1664525u+1013904223u;return float(int(seed%200000)-100000)/32;};
  for(unsigned i=0;i<4;i++) write_float(base,0x821f88c0+4*i,0.5f);
  for(unsigned i=0;i<200000;i++) {
    float x=value(),y=value(),u=value(),v=value();
    if(i%31==0) x=u;
    if(i%37==0) y=v;
    write_float(base,128,x);write_float(base,132,y);
    write_float(base,144,u);write_float(base,148,v);
    ctx.r3.u32=256;ctx.r4.u32=128;ctx.r5.u32=144;
    __imp__sub_825FF700(ctx,base);
    ctx.r3.u32=288;ctx.r4.u32=128;ctx.r5.u32=144;
    sub_825FF700(ctx,base);
    if(memcmp(base+256,base+288,16)){
      printf("Bounds mismatch %u\n",i);return 3;
    }
    if(i%3==0) {write_float(base,128,value());write_float(base,132,value());}
    ctx.r3.u32=128;ctx.r4.u32=256;
    __imp__sub_825FFA78(ctx,base);
    auto before=ctx.r3.u32;
    ctx.r3.u32=128;ctx.r4.u32=256;
    sub_825FFA78(ctx,base);
    if(ctx.r3.u32!=before){printf("Point mismatch %u\n",i);return 4;}
  }
  puts("PASS 200000 bitwise bounds comparisons and 200000 point tests incl. edges");
}
"""
(out/'check_bounds.cpp').write_text(code)
args=line.split(' -MD ')[0]+' -static-libstdc++ -Wl,--gc-sections check_bounds.cpp -o check_bounds'
sp.run(args,cwd=out,check=True)
