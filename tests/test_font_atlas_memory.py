#!/usr/bin/env python3
"""Exercise real font packing under injected stb allocation failures and ASan."""
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='font-memory-') as directory:
    work = pathlib.Path(directory)
    stb = work / 'stb'
    subprocess.run(['git', 'init', '-q', str(stb)], check=True)
    subprocess.run(['git', '-C', str(stb), 'fetch', '-q', '--depth=1',
                    'https://github.com/nothings/stb.git', '6b5799bae8a1fe3792691ef4b72ae26434c3e799'], check=True)
    subprocess.run(['git', '-C', str(stb), 'checkout', '-q', '--detach', 'FETCH_HEAD'], check=True)
    subprocess.run(['git', '-C', str(stb), 'apply', str(ROOT / 'cmake/patches/stb-truetype-allocation.patch')], check=True)
    (work / 'log.hpp').write_text('''#pragma once
#include <string>
namespace Log { inline void logWarning(std::string) {} inline void logError(std::string) {} }
''')
    source = work / 'test.cpp'
    source.write_text(r'''
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <unordered_set>
#include <vector>
static std::unordered_set<void *> live;
static size_t calls = 0, failAt = 0;
static bool failed = false;
static void *testMalloc(size_t bytes) {
    if (++calls == failAt) { failed = true; return nullptr; }
    void *p = std::malloc(bytes);
    if (p) live.insert(p);
    return p;
}
static void testFree(void *p) {
    if (p) { assert(live.erase(p) == 1); std::free(p); }
}
#define SE_FONT_MALLOC testMalloc
#define SE_FONT_FREE testFree
#define SE_FONT_ALLOCATION_TEST 1
#define __XBOX__ 1
#include "FONT_SOURCE"
static bool failNextNew = false;
extern "C" void *__real__Znwm(size_t);
extern "C" void *__wrap__Znwm(size_t size) {
    if (failNextNew) { failNextNew = false; throw std::bad_alloc(); }
    return __real__Znwm(size);
}
static std::vector<unsigned char> font;
static void load(FontAtlas &atlas) { assert(atlas.loadFromMemory(font)); }
static void waitRetry(FontAtlas &atlas) { for (int i=0;i<30;++i) atlas.tickEviction(); }
int main(int argc, char **argv) {
    std::ifstream file(argv[1], std::ios::binary);
    font.assign(std::istreambuf_iterator<char>(file), {});
    assert(!font.empty());
    {
        FontAtlas atlas; load(atlas);
        auto &gen=atlas.ensureGeneration(16, std::vector<uint32_t>(20000, 'A'));
        assert(gen.bakedCodepoints.size()==1 && gen.packedChars.size()==1);
        assert(gen.codepointIndex.at('A')==0);
        assert(!gen.retryPending);
    }
    assert(live.empty());
    // A failed generation-map allocation must still trigger relayout after recovery.
    {
        FontAtlas atlas; load(atlas); failNextNew = true;
        auto &unavailable = atlas.ensureGeneration(16, {});
        assert(!failNextNew && unavailable.retryPending && unavailable.pixels.empty());
        waitRetry(atlas);
        auto &ready = atlas.ensureGeneration(16, {});
        assert(ready.retryPending && ready.retryFrames == 0 && !ready.pixels.empty());
        atlas.ensureGeneration(16, {'A'});
        assert(!ready.retryPending && ready.codepointIndex.count('A'));
        auto pixels = ready.pixels;
        std::vector<uint32_t> additional = {'B'};
        failNextNew = true;
        atlas.ensureGeneration(16, additional);
        assert(!failNextNew && ready.retryPending && ready.pixels == pixels);
        waitRetry(atlas); atlas.ensureGeneration(16, {'B'});
        assert(!ready.retryPending && ready.codepointIndex.count('B'));
    }
    assert(live.empty());
    // Normal raster pixels and metrics must match stb's original public packing API.
    {
        FontAtlas atlas; load(atlas);
        std::vector<uint32_t> cp={'A','g','W','0','?',32,0xC5};
        auto &gen=atlas.ensureGeneration(16, cp);
        std::vector<unsigned char> pixels(gen.pixels.size());
        std::vector<int> ids(cp.begin(),cp.end());
        std::vector<stbtt_packedchar> chars(cp.size());
        stbtt_pack_context ctx{};
        assert(stbtt_PackBegin(&ctx,pixels.data(),gen.atlasWidth,gen.atlasHeight,0,1,nullptr));
        stbtt_PackSetOversampling(&ctx,2,2);
        stbtt_pack_range range{};range.font_size=16;range.num_chars=int(ids.size());
        range.array_of_unicode_codepoints=ids.data();range.chardata_for_range=chars.data();
        assert(stbtt_PackFontRanges(&ctx,font.data(),0,&range,1));
        assert(pixels==gen.pixels);
        assert(std::memcmp(chars.data(),gen.packedChars.data(),chars.size()*sizeof(chars[0]))==0);
        stbtt_PackEnd(&ctx);
    }
    assert(live.empty());
    // Fail every stb allocation in an incremental bake, then retry and verify pixel equivalence.
    for (size_t n=1;;++n) {
        bool hit;
        {
            FontAtlas atlas;load(atlas);
            auto &gen=atlas.ensureGeneration(16,{'A'});
            auto pixels=gen.pixels;auto chars=gen.packedChars;
            const size_t retained=live.size();
            calls=0;failAt=n;failed=false;
            atlas.ensureGeneration(16,{'B','W',0xC5});
            hit=failed;failAt=0;
            if (hit) {
                assert(gen.retryPending && gen.pixels==pixels);
                assert(gen.bakedCodepoints.size()==1 && gen.codepointIndex.count('B')==0);
                assert(std::memcmp(chars.data(),gen.packedChars.data(),sizeof(chars[0]))==0);
                assert(live.size()==retained);
                waitRetry(atlas);atlas.ensureGeneration(16,{'B','W',0xC5});
            }
            assert(!gen.retryPending && gen.bakedCodepoints.size()==4);
            FontAtlas clean;load(clean);auto &expected=clean.ensureGeneration(16,{'A'});
            clean.ensureGeneration(16,{'B','W',0xC5});assert(gen.pixels==expected.pixels);
        }
        assert(live.empty());
        if(!hit) {std::cout<<"Incremental allocation failure points checked: "<<n-1<<'\n';break;}
    }
    // Cover failed initial context allocation and successful retry.
    for(size_t n=1;n<=2;++n) {
        FontAtlas atlas;load(atlas);calls=0;failAt=n;failed=false;
        auto &gen=atlas.ensureGeneration(16,{'A'});failAt=0;
        assert(failed && gen.retryPending && !gen.packCtx.pack_info && gen.pixels.empty());
        waitRetry(atlas);auto &ready=atlas.ensureGeneration(16,{'A'});
        assert(!ready.retryPending && ready.codepointIndex.count('A'));
    }
    assert(live.empty());
    std::vector<uint32_t> many;for(uint32_t cp=33;cp<127;++cp) many.push_back(cp);
    for(size_t n=1;;++n) {
        bool hit;
        {
            FontAtlas atlas;load(atlas);auto &gen=atlas.ensureGeneration(64,{'A'});
            auto pixels=gen.pixels;const auto version=gen.packVersion;
            const size_t retained=live.size();calls=0;failAt=n;failed=false;
            atlas.ensureGeneration(64,many);hit=failed;failAt=0;
            if(hit) {
                assert(gen.retryPending && gen.pixels==pixels && gen.atlasWidth==256);
                assert(gen.packVersion==version && gen.bakedCodepoints.size()==1);
                assert(live.size()==retained);
                waitRetry(atlas);atlas.ensureGeneration(64,many);
            }
            assert(!gen.retryPending && gen.atlasWidth==512);
            assert(gen.bakedCodepoints.size()==many.size());
        }
        assert(live.empty());
        if(!hit) {std::cout<<"Growth allocation failure points checked: "<<n-1<<'\n';break;}
    }
    std::cout<<"PASS: deduplication, normal raster equivalence, OOM rollback/retry, growth and cleanup\n";
}
'''.replace('FONT_SOURCE', str(ROOT / 'source/font_atlas.cpp')))
    subprocess.run(['c++', '-std=c++17', '-O1', '-g', '-fsanitize=address', '-fno-omit-frame-pointer', '-Wl,--wrap=_Znwm',
                    '-I'+str(work), '-I'+str(stb), '-I'+str(ROOT/'include'), str(source), '-o', str(work/'test')], check=True)
    subprocess.run([str(work/'test'), str(ROOT/'gfx/menu/Ubuntu-Bold.ttf')], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=1:halt_on_error=1'))
