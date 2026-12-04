#!/usr/bin/env python3
"""Check real font swizzling and upload ownership under injected allocation failures."""
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
text = (ROOT / 'source/renderers/xbox/text_xbox.cpp').read_text()
upload = text[text.index('void TextObjectXbox::uploadAtlas('):text.index('\nvoid TextObjectXbox::render(')]
renderer = (ROOT / 'source/renderers/xbox/renderer_xbox.cpp').read_text()
retire = renderer[renderer.index('static void freeTextureStorage('):renderer.index('\nNV2ATexture *Renderer_Xbox::createTexture(')]
destroy = renderer[renderer.index('void Renderer_Xbox::destroyTexture('):renderer.index('\nbool Renderer_Xbox::updateTexture(')]
with tempfile.TemporaryDirectory(prefix='xbox-font-upload-') as directory:
    work = pathlib.Path(directory)
    source = r'''
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <new>
#include <vector>
#include "swizzle.h"
#define XODK 1
#define __XBOX__ 1
#define NV097_WAIT_FOR_IDLE 0
#define XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED 4
#define XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED 2
static bool failNew = false;
extern "C" void *__real__Znwm(size_t);
extern "C" void *__wrap__Znwm(size_t n) {
    if (failNew) { failNew=false; throw std::bad_alloc(); }
    return __real__Znwm(n);
}
static int waits=0, frees=0, warnings=0;
static uint32_t commands[2];
static uint32_t *pb_begin() { return commands; }
static uint32_t *pb_push1(uint32_t *p, int, int) { return p; }
static void pb_end(uint32_t *) {}
static bool pb_busy() { return false; }
static void pb_wait_until_gr_not_busy() { ++waits; }
static void MmFreeContiguousMemory(void *p) { assert(waits>0);++frees;std::free(p); }
namespace xodk { namespace debug { namespace output {
static void Print(const char *) { ++warnings; }
}}}
namespace Scratch { static void freeUnusedCostumeImages() {} }
namespace OS { static bool enhanced=false;static bool isEnhancedPlatform() { return enhanced; } }
struct NV2ATexture {
    int texWidth,texHeight,dataWidth,dataHeight,bytesPerPixel;
    uint8_t *data;
};
struct FontGeneration {
    int atlasWidth=16,atlasHeight=16;
    std::vector<uint8_t> pixels;
    struct { void *pack_info; } packCtx{this};
    void *backendHandle=nullptr;
    std::function<void(void *)> destroyBackendHandle;
    bool dirty=true;
};
static NV2ATexture *s_activeTexture=nullptr;
static std::vector<NV2ATexture *> s_retiredTextures;
struct Renderer_Xbox {
    static Renderer_Xbox *getGlobalRenderer() { return nullptr; }
    int creates=0, commits=0;
    bool failTextures=false,throwCreate=false,fail32=false;
    NV2ATexture *createTexture(int w,int h,uint32_t bpp,bool) {
        ++creates;
        if(throwCreate)throw std::bad_alloc();
        if(failTextures||(fail32&&bpp==4))return nullptr;
        return new NV2ATexture{w,h,w,h,int(bpp),static_cast<uint8_t *>(std::calloc(w*h,bpp))};
    }
    void commitTextureUpload(NV2ATexture *) { ++commits; }
    void destroyTexture(NV2ATexture *&);
};
namespace Render { static Renderer_Xbox *getGlobalRenderer() { return nullptr; } }
struct TextObjectXbox { Renderer_Xbox *renderer;void uploadAtlas(FontGeneration &); };
REAL_RETIRE
REAL_DESTROY
REAL_UPLOAD
static void checkPixels(const FontGeneration &gen, const NV2ATexture &tex) {
    std::vector<uint8_t> linear(gen.pixels.size()*tex.bytesPerPixel);
    for(size_t i=0;i<gen.pixels.size();++i) {
        if(tex.bytesPerPixel==2) reinterpret_cast<uint16_t *>(linear.data())[i]=(gen.pixels[i]>>4)<<12|0xfff;
        else reinterpret_cast<uint32_t *>(linear.data())[i]=uint32_t(gen.pixels[i])<<24|0xffffff;
    }
    std::vector<uint8_t> expected(linear.size());
    swizzle_subrect(linear.data(),gen.atlasWidth,gen.atlasHeight,tex.dataWidth,tex.dataHeight,
                    expected.data(),gen.atlasWidth*tex.bytesPerPixel,tex.bytesPerPixel);
    assert(std::memcmp(expected.data(),tex.data,expected.size())==0);
}
int main() {
    // Cover both formats, every alpha value, square/rectangular atlases and NPOT edge padding.
    for(unsigned bpp:{2u,4u})for(unsigned w:{1u,2u,13u,256u,512u})for(unsigned h:{1u,7u,16u,256u}) {
        unsigned dw=1,dh=1;while(dw<w)dw*=2;while(dh<h)dh*=2;
        std::vector<uint8_t> alpha(w*h),linear(dw*dh*bpp),expected(linear.size()),actual(linear.size());
        for(size_t i=0;i<alpha.size();++i)alpha[i]=(i*37)%256;
        for(unsigned y=0;y<dh;++y)for(unsigned x=0;x<dw;++x) {
            unsigned a=alpha[(y<h?y:h-1)*w+(x<w?x:w-1)];
            if(bpp==2)reinterpret_cast<uint16_t *>(linear.data())[y*dw+x]=(a>>4)<<12|0xfff;
            else reinterpret_cast<uint32_t *>(linear.data())[y*dw+x]=a<<24|0xffffff;
        }
        swizzle_subrect(linear.data(),dw,dh,dw,dh,expected.data(),dw*bpp,bpp);
        failNew=true;
        assert(swizzle_font_alpha(alpha.data(),w,h,actual.data(),dw,dh,bpp));
        assert(failNew);failNew=false; // conversion did not call operator new
        assert(actual==expected);
    }
    uint8_t pixel=0;
    assert(!swizzle_font_alpha(&pixel,1,1,&pixel,3,1,2));
    assert(!swizzle_font_alpha(nullptr,1,1,&pixel,1,1,2));
    assert(!swizzle_font_alpha(&pixel,1,1,&pixel,1,1,3));
    for(bool enhanced:{false,true}) {
        OS::enhanced=enhanced;
        Renderer_Xbox renderer;TextObjectXbox text{&renderer};FontGeneration gen;
        gen.pixels.resize(256);for(size_t i=0;i<256;++i)gen.pixels[i]=i;
        text.uploadAtlas(gen);assert(gen.backendHandle&&!gen.dirty&&renderer.commits==1);
        auto *old=static_cast<NV2ATexture *>(gen.backendHandle);checkPixels(gen,*old);
        assert(old->bytesPerPixel==(enhanced?4:2));
        gen.dirty=true;renderer.failTextures=true;text.uploadAtlas(gen);
        assert(gen.dirty&&gen.backendHandle==old&&s_retiredTextures.empty());
        renderer.failTextures=false;renderer.throwCreate=true;text.uploadAtlas(gen);
        assert(gen.dirty&&gen.backendHandle==old&&s_retiredTextures.empty());
        renderer.throwCreate=false;renderer.fail32=true;text.uploadAtlas(gen);
        assert(!gen.dirty&&gen.backendHandle!=old);
        auto *ready=static_cast<NV2ATexture *>(gen.backendHandle);checkPixels(gen,*ready);
        assert(ready->bytesPerPixel==2&&s_retiredTextures.size()==1);
        gen.destroyBackendHandle(gen.backendHandle);gen.backendHandle=nullptr;
        flushRetiredTextures(true);
    }
    // Real retirement code: a failed vector allocation must drain GPU commands before freeing.
    std::vector<NV2ATexture *>().swap(s_retiredTextures);
    Renderer_Xbox renderer;
    auto *texture=renderer.createTexture(16,16,2,true);s_activeTexture=texture;
    int beforeFrees=frees,beforeWaits=waits;
    failNew=true;renderer.destroyTexture(texture);
    assert(!failNew&&!texture&&!s_activeTexture&&s_retiredTextures.empty());
    assert(frees==beforeFrees+1&&waits==beforeWaits+1);
    assert(warnings>0);
    std::cout<<"PASS: byte-identical 16/32-bit swizzle (40 shapes), allocation-free conversion, upload failure/retry, ownership and GPU-safe retirement under OOM\n";
}
'''.replace('REAL_RETIRE', retire).replace('REAL_DESTROY', destroy).replace('REAL_UPLOAD', upload)
    (work/'test.cpp').write_text(source)
    flags=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-g','-O1','-I'+str(ROOT/'include/renderers/xbox')]
    subprocess.run(['cc',*flags,'-c',str(ROOT/'source/renderers/xbox/swizzle.c'),'-o',str(work/'swizzle.o')],check=True)
    subprocess.run(['c++','-std=c++17',*flags,'-Wl,--wrap=_Znwm',str(work/'test.cpp'),str(work/'swizzle.o'),'-o',str(work/'test')],check=True)
    subprocess.run([str(work/'test')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1'))
