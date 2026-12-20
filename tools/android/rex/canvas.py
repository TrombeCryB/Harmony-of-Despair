"""Build the BYOG port's Canvas from a pinned copy of app/render.hpp.
The GPL-2.0 canvas is compiled as its own GLES3 library, with no game assets.
"""
from pathlib import Path
import os, subprocess as sp, sys
root = Path(__file__).resolve().parent
revision = '61f5c75f29ab6b7c8db1a64c3f93138f1c03773f'
def compile_canvas(out):
    port = os.environ.get('HOD_PORT',str(root.parents[3]/'hod-port'))
    src = sp.check_output(['git','-C',port,'show',revision+':app/render.hpp']).decode()
    body = src[src.index('struct Color '):src.index('struct Frame ')]
    body += src[src.index('struct Canvas {'):src.index('struct Renderer:Canvas')]
    # Original 2D atlas batcher for native sprite streams. Keep the OES
    # presenter independent so a partially understood frame can fall back.
    sprites=body.replace("float x,y,u,v;Color c;", "float x,y,u,v;Color c;float clipW=1,clipZ=0;")
    sprites=sprites.replace("layout(location=2) in vec4 tint;", "layout(location=2) in vec4 tint;\nlayout(location=3) in vec2 clipWZ;")
    sprites=sprites.replace("st=uv;", "gl_Position.zw=clipWZ.yx;st=uv;")
    sprites=sprites.replace("glDisable(GL_DEPTH_TEST);", "glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(uintptr_t(32))); glEnableVertexAttribArray(3);glDisable(GL_DEPTH_TEST);")
    # Palette flash uses the interpolated vertex color wherever the sampled
    # sprite has coverage, including nonzero alpha at filtered edges.
    assert 'pixel=texture(atlas,st)*bias;' in sprites
    sprites=sprites.replace('uniform sampler2D atlas;', 'uniform sampler2D atlas; uniform bool flash; uniform vec4 floorColor;')
    sprites=sprites.replace('pixel=texture(atlas,st)*bias;', 'vec4 t=texture(atlas,st); pixel=(flash && t.a>0.)?bias:max(t,floorColor)*bias;')
    (out/'port_sprites.inc').write_text(sprites,encoding='utf-8')
    # Use the platform's external texture directly, without glReadPixels or a CPU copy.
    for old,new in [
        ('out highp vec2 st;', 'uniform highp mat4 transform;\nout highp vec2 st;'),
        ('st=uv;', 'st=(transform*vec4(uv.x,1.-uv.y,0.,1.)).xy;'),
        ('precision mediump float;', '#extension GL_OES_EGL_image_external_essl3 : require\nprecision mediump float;'),
        ('sampler2D atlas;', 'mediump samplerExternalOES atlas;'),
        ('glBindTexture(GL_TEXTURE_2D,bound);','glBindTexture(GL_TEXTURE_EXTERNAL_OES,bound);')]:
        assert old in body,old
        body=body.replace(old,new)
    (out/'port_canvas.inc').write_text(body,encoding='utf-8')
    target=out/'libhodcanvas.so'
    sp.run(['clang++','--target=aarch64-linux-android29','-std=c++20','-fPIC','-shared','-O3',
            '-fvisibility=hidden','-Wl,--no-undefined,-z,max-page-size=16384,-soname,libhodcanvas.so',
            '-I',out,root/'native_canvas.cpp','-lEGL','-lGLESv3','-llog','-landroid',
            '-o',target],check=True)
    sp.run(['llvm-strip','--strip-unneeded',target],check=True)
    return target.read_bytes()
