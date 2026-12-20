import struct,collections
import sys,zipfile,subprocess as sp,hashlib,os
from pathlib import Path
orig, apk, lib, ndk, w=map(Path,sys.argv[1:])
with zipfile.ZipFile(orig) as a, zipfile.ZipFile(apk) as b:
    names={n for n in a.namelist() if n.endswith('.so')}
    assert names|{"lib/arm64-v8a/libhodcanvas.so"}=={n for n in b.namelist() if n.endswith('.so')}
    # ELF64 program headers. Extracted libraries still need compatible
    # PT_LOAD segment layout on 16 KiB Android kernels.
    alignment=collections.Counter()
    small=[]
    for n in b.namelist():
        if not n.endswith('.so'):continue
        raw=b.read(n)
        assert raw[:6]==b'\x7fELF\x02\x01' and struct.unpack_from('<H',raw,18)[0]==183
        offset,=struct.unpack_from('<Q',raw,32)
        stride,count=struct.unpack_from('<HH',raw,54)
        loads=[struct.unpack_from('<II6Q',raw,offset+i*stride) for i in range(count)]
        loads=[l for l in loads if l[0]==1]
        alignment[min(l[-1] for l in loads)]+=1
        if any(l[-1]<16384 or (l[2]-l[3])%16384 for l in loads): small.append(Path(n).name)
    print('ARM64 ELF minimum PT_LOAD alignments',dict(alignment),'16 KiB incompatible',len(small),sorted(small)[:6])
    diff=[n for n in names if a.read(n)!=b.read(n)]
    assert set(diff)=={"lib/arm64-v8a/libmain.so","lib/arm64-v8a/librexgpu-xenos.so","lib/arm64-v8a/librexruntime.so"}
    print(len(names),'native libs, only changed',diff)
    print('main',hashlib.sha256(b.read('lib/arm64-v8a/libmain.so')).hexdigest())
    plugin=Path(b.extract('lib/arm64-v8a/librexgpu-xenos.so',w/'verify'))
    runtime=Path(b.extract('lib/arm64-v8a/librexruntime.so',w/'verify'))
    canvas=Path(b.extract("lib/arm64-v8a/libhodcanvas.so",w/"verify"))
    main=Path(b.extract("lib/arm64-v8a/libmain.so",w/"verify"))
    artwork = [n for n in a.namelist() if n.startswith('res/mipmap') and '/ic_launcher' in n]
    assert len(artwork)==11 and all(a.read(n)==b.read(n) for n in artwork)
    print('Launcher resources match',len(artwork))
    dex=b.read('classes.dex')
    assert all(n not in dex for n in [b'--host_present_from_non_ui_thread',b'MeasureGuestOutput'])
    assert b'HARMONY_GAME_ROOT' in dex
    print('APK entries',len(b.namelist()), 'release dex and plugin verified')
def symbols(path,defined):
    data=sp.check_output(['llvm-nm','-D','--defined-only' if defined else '--undefined-only',path])
    return {l.split()[-1].split(b'@')[0] for l in data.splitlines() if l and (defined or l.split()[0]==b'U')}
api=ndk/'toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/aarch64-linux-android/29'
deps=[runtime]+[lib/f for f in ['libhodwarm.so','libSDL3.so','libc++_shared.so']]+[api/f for f in ['liblog.so','libm.so','libdl.so','libc.so']]
needed=symbols(plugin,False)
export=set().union(*(symbols(p,True) for p in deps))
print('Required strong imports',len(needed),'unresolved',needed-export)
assert not(needed-export)
assert symbols(plugin,True)==symbols(lib/plugin.name,True)
print('Exported plugin symbols unchanged',len(symbols(plugin,True)))

assert symbols(lib/runtime.name,True)<=symbols(runtime,True)
print('Preserved runtime exports',len(symbols(lib/runtime.name,True)))
imports=symbols(runtime,False)
providers=[lib/'libSDL3.so',lib/'libc++_shared.so']+[api/f for f in ['liblog.so','libm.so','libdl.so','libc.so','libandroid.so']]
providers=set().union(*(symbols(p,True) for p in providers))
assert not imports-providers,imports-providers
print('All strong runtime imports resolved',len(imports))

assert symbols(main,True)==symbols(lib/main.name,True)
assert symbols(main,False)<=symbols(lib/main.name,False)|providers|symbols(runtime,True)
print("Main exports match",len(symbols(main,True)))
cproviders=set().union(*(symbols(p,True) for p in [lib/'libc++_shared.so']+[api/f for f in ['liblog.so','libm.so','libdl.so','libc.so','libandroid.so','libEGL.so','libGLESv3.so']]))
assert not symbols(canvas,False)-cproviders,symbols(canvas,False)-cproviders
print('All Canvas strong imports resolved',len(symbols(canvas,False)))
assert {b'Java_net_dojutsu_harmony_NativeCanvas_'+name for name in [b'open',b'close',b'present',b'trimCache',b'changeWindow',b'scene']}<=symbols(canvas,True)
