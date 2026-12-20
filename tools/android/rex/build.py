"""Local Android 0.43-zh build. JDK 21 on PATH, Android SDK, dexlib2 2.5.2,
Guava 27.1-android and jsr305 3.0.2 in the supplied build directory.
Arguments: workspace, original APK, build-tools directory, android.jar, signing directory, rebuilt GPU .so and main .so. NDK LLVM tools on PATH.
The keystore (release.p12) and its password (release.pass) must stay private.
"""
import hashlib, os, shutil, subprocess, sys, zipfile, tempfile
from pathlib import Path
from canvas import compile_canvas

def run(*args):
    subprocess.run(list(map(str, args)), check=True)

w, original, bt, jar, keys, gpu, main_so = (Path(a).resolve() for a in sys.argv[1:])
tools = Path(__file__).resolve().parent
app = tools.parents[2] / 'android/app/src/main'
if hashlib.sha256(original.read_bytes()).hexdigest() != '6d636daef2516b06190f05cfc388fd53f797319336f98686a09c95a7feabb8b8':
    raise ValueError('Expected the verified Android 0.43-zh.1 APK')
ks,pw = keys/'release.p12', keys/'release.pass'
if not ks.is_file() or not pw.is_file():
    raise ValueError("Supply the existing local release key")
gpu_entry = "lib/arm64-v8a/librexgpu-xenos.so"

def warm_plugin(directory, base):
    # Require the 0.43-zh cache bridge linked from source.
    target = directory/'librexgpu-xenos.so'
    run("llvm-strip", "--strip-unneeded", "-o", target, gpu)
    data = target.read_bytes()
    if b"libhodwarm.so\0" not in data or b"librexruntime.so\0" not in data:
        raise ValueError("Unexpected GPU runtime imports")
    warm = base.read("lib/arm64-v8a/libhodwarm.so")
    def exports(lib):
        return {line.split()[-1] for line in subprocess.check_output(
            ["llvm-nm", "-D", "--defined-only", lib]).splitlines() if line.strip()}
    before = exports(base.extract(gpu_entry, directory))
    if before != exports(target):
        raise ValueError("Plugin API has changed")
    imports = subprocess.check_output(["llvm-nm", "-D", "--undefined-only", target])
    symbol, = [line.split()[-1] for line in imports.splitlines() if b'8OpenWarm' in line]
    if symbol+b"\0" not in warm or b"HoDFrames" not in data:
        raise ValueError("Warm cache bridge or frame statistics missing")
    runtime_entry = "lib/arm64-v8a/librexruntime.so"
    runtime = target.with_name("librexruntime.so")
    run("llvm-strip", "--strip-unneeded", "-o", runtime, gpu.with_name(runtime.name))
    old = exports(base.extract(runtime_entry, directory))
    new = exports(runtime)
    if old-new or not {b'HodNextTick', b'Java_net_dojutsu_harmony_FramePacing_nativePulse',
                       b'Java_net_dojutsu_harmony_TouchControls_nativeFlushPad'} <= new:
        raise ValueError("Runtime API mismatch")
    main_entry="lib/arm64-v8a/libmain.so"
    main=directory/'libmain.so'
    run("llvm-strip", "--strip-unneeded", "-o", main, main_so)
    if exports(base.extract(main_entry,directory)) != exports(main):
        raise ValueError("Guest entrypoint ABI changed")
    return {gpu_entry:data, runtime_entry:runtime.read_bytes(), main_entry:main.read_bytes()}

exe = '.exe' if os.name=='nt' else ''
sign=['java','-jar',bt/'lib/apksigner.jar']
out=w/'Harmony-ReX.apk'
with tempfile.TemporaryDirectory(dir=w) as td, zipfile.ZipFile(original) as base:
    d=Path(td)
    replacement=warm_plugin(d,base)
    canvas=compile_canvas(d)
    cp=os.pathsep.join(str(w/f) for f in ('dexlib2-2.5.2.jar','guava-27.1-android.jar','jsr305-3.0.2.jar'))
    run('javac','-cp',cp,'-d',d,tools/'KeepSDL.java')
    run('java','-cp',str(d)+os.pathsep+cp,'KeepSDL',base.extract('classes.dex',d),d/'sdl.dex')
    (d/'classes.dex').unlink()
    # These compile-time declarations are excluded from D8 and the APK.
    stub=d/'stub'
    stub.mkdir()
    (stub/'SDLActivity.java').write_text("""package org.libsdl.app;
public class SDLActivity extends android.app.Activity {
    protected static android.view.ViewGroup mLayout;
    protected String[] getLibraries(){return null;}
    protected String[] getArguments(){return null;}
}""")
    (stub/'SDLControllerManager.java').write_text("""package org.libsdl.app;
public class SDLControllerManager {
    public static native boolean onNativePadDown(int device, int key);
    public static native boolean onNativePadUp(int device, int key);
}""")
    classes=d/'classes'
    classes.mkdir()
    run('javac','-encoding','UTF-8','-Xlint:-options','--release',8,'-cp',jar,'-d',classes,
        *stub.glob('*.java'),*(app/'java').rglob('*.java'))
    run('java','-cp',bt/'lib/d8.jar','com.android.tools.r8.D8','--release','--min-api',29,
        '--lib',jar,'--output',d,d/'sdl.dex',*(classes/'net').rglob('*.class'))
    aapt=bt/('aapt2'+exe)
    # Use the verified 0.43 launcher artwork without committing any artwork.
    resdir = d/'res'
    shutil.copytree(app/'res', resdir)
    icons = set()
    for density in ('mdpi', 'hdpi', 'xhdpi', 'xxhdpi', 'xxxhdpi'):
        for name in ('ic_launcher.png', 'ic_launcher_foreground.png'):
            entry = f'res/mipmap-{density}-v4/{name}'
            icons.add(entry)
            (resdir/f'mipmap-{density}'/name).write_bytes(base.read(entry))
    adaptive = resdir/'mipmap-anydpi-v26'
    adaptive.mkdir(exist_ok=True)
    shutil.copyfile(tools/'ic_launcher.xml', adaptive/'ic_launcher.xml')
    run(aapt,'compile','--no-crunch','--dir',resdir,'-o',d/'res.zip')
    run(aapt,'link','-o',d/'res.apk','-I',jar,'--manifest',app/'AndroidManifest.xml',d/'res.zip')
    with zipfile.ZipFile(d/'res.apk') as res, zipfile.ZipFile(d/'app.apk','w') as apk:
        for e in res.infolist():
            apk.writestr(e.filename,res.read(e),compress_type=e.compress_type)
        apk.write(d/'classes.dex','classes.dex')
        apk.writestr('lib/arm64-v8a/libhodcanvas.so',canvas,compress_type=zipfile.ZIP_DEFLATED)
        for e in base.infolist():
            if e.filename.startswith('lib/arm64-v8a/'):
                apk.writestr(e.filename,replacement[e.filename] if e.filename in replacement else base.read(e),compress_type=zipfile.ZIP_DEFLATED,compresslevel=2)
    align=bt/('zipalign'+exe)
    run(align,'-P',16,'-f',4,d/'app.apk',d/'aligned.apk')
    run(*sign,'sign','--ks',ks,'--ks-pass','file:'+str(pw),'--out',out,d/'aligned.apk')
    run(*sign,'verify',out)
    run(align,'-c','-P',16,4,out)
    with zipfile.ZipFile(out) as apk:
        assert apk.testzip() is None
        for name in icons:
            if apk.read(name) != base.read(name):
                raise ValueError(f"Launcher artwork mismatch: {name}")
        xml = 'res/mipmap-anydpi-v26/ic_launcher.xml'
        def icon_refs(path):
            tree = subprocess.check_output([aapt,'dump','xmltree',path,'--file',xml])
            return [line.split(b'=')[-1] for line in tree.splitlines() if b':drawable(' in line]
        refs = icon_refs(original)
        if len(refs) != 2 or refs != icon_refs(out):
            raise ValueError('Adaptive icon mismatch')
        for n in base.namelist():
            if n.endswith('.so'):
                expected = replacement[n] if n in replacement else base.read(n)
                if expected != apk.read(n): raise ValueError(n)
    print(out,hashlib.sha256(out.read_bytes()).hexdigest())
