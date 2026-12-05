#!/usr/bin/env python3
"""Exercise the actual XODK audio adapter's ring and cleanup with a simulated APU."""
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='xodk-audio-ring-') as directory:
    work = pathlib.Path(directory)
    (work/'audio/xbox').mkdir(parents=True)
    (work/'audio/xbox/audio_xbox.hpp').write_text('''#pragma once
#include <optional>
#include <string>
struct SoundDevice_XboxAudio {
 std::optional<std::string> error;
 SoundDevice_XboxAudio();~SoundDevice_XboxAudio();
};
''')
    (work/'audiostack.hpp').write_text('''#pragma once
namespace Mixer { constexpr unsigned rate=48000;void requestSound(short *,int);void cleanupAudio(); }
''')
    (work/'thread.hpp').write_text('''#pragma once
extern int failure;
extern bool joined;
struct SE_Thread {
 bool create(void(*)(void*),void*,unsigned stack,int,int,const char*) { joined=false;return failure!=7&&stack==65536; }
 void join() { joined=true; }
};
''')
    (work/'xodk.hpp').write_text('''#pragma once
#include <cstddef>
#include <cstdint>
namespace xodk {
namespace debug {namespace output {void Print(const char *,...);}}
namespace audio {namespace apu {
 enum class Result {SUCCESS,FAILED};enum class Codec {PCM};enum class VoiceType {STATIC_2D};
 struct Format {uint32_t sampleRate;unsigned char channels,bytesPerSample;Codec codec;VoiceType type;};
 struct Voice {};struct Buffer {void *data;unsigned bytes;};
 Result Initialize();void Shutdown();Result CreateVoice(Voice&,Format);
 void DestroyVoice(Voice&);Result StopVoice(Voice&);Result StartVoice(Voice&);
 Result SubmitBuffer(Voice&,const Buffer&);Result SetLooping(Voice&,bool);
 unsigned GetPlaybackOffset(const Voice&);
}}
namespace runtime {namespace memory {
 enum class CacheMode {WRITE_COMBINED};
 void *AllocateContiguous(size_t,CacheMode);void FreeContiguous(void*);
}}
}
''')
    source=r'''
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>
#include <cstdarg>
int failure=0;
bool joined=true;
#include "AUDIO_SOURCE"
static bool apuLive=false,voiceLive=false,started=false;
static unsigned position=0,observations=0,generated=0,mode=0,recoveryBefore=0;
static unsigned previousChunk=0;
static std::vector<unsigned char> previousPCM;
static unsigned allocated=0;
static void checkLastPlayingChunk() {
 if(previousPCM.empty()||!memory)return;
 if(se_xodk_audio.recoveries==recoveryBefore) {
  assert(std::memcmp(previousPCM.data(),static_cast<unsigned char*>(memory)+previousChunk*chunkBytes,chunkBytes)==0);
 }
}
namespace xodk {
namespace debug {namespace output {void Print(const char *,...) {}}}
namespace audio {namespace apu {
Result Initialize() {if(failure==1)return Result::FAILED;apuLive=true;return Result::SUCCESS;}
void Shutdown() {assert(joined&&!voiceLive);apuLive=false;}
Result CreateVoice(Voice&,Format format) {
 assert(apuLive&&format.sampleRate==48000&&format.channels==2&&format.bytesPerSample==2);
 if(failure==2)return Result::FAILED;voiceLive=true;return Result::SUCCESS;
}
void DestroyVoice(Voice&) {assert(joined&&voiceLive&&!started);voiceLive=false;}
Result StopVoice(Voice&) {assert(joined);started=false;return Result::SUCCESS;}
Result StartVoice(Voice&) {if(failure==6)return Result::FAILED;started=true;return Result::SUCCESS;}
Result SubmitBuffer(Voice&,const Buffer &buffer) {
 assert(buffer.bytes==16384);for(unsigned i=0;i<buffer.bytes;++i)assert(static_cast<unsigned char*>(buffer.data)[i]==0);
 return failure==4?Result::FAILED:Result::SUCCESS;
}
Result SetLooping(Voice&,bool loop) {assert(loop);return failure==5?Result::FAILED:Result::SUCCESS;}
unsigned GetPlaybackOffset(const Voice&) {
 assert(started);
 checkLastPlayingChunk();
 position=(position+128)%(frames*chunks);++observations;
 previousChunk=position/frames;
 previousPCM.assign(static_cast<unsigned char*>(memory)+previousChunk*chunkBytes,
                    static_cast<unsigned char*>(memory)+(previousChunk+1)*chunkBytes);
 recoveryBefore=se_xodk_audio.recoveries;
 return position;
}
}}
namespace runtime {namespace memory {
void *AllocateContiguous(size_t n,CacheMode) {assert(n==16384);if(failure==3)return nullptr;++allocated;return std::malloc(n);}
void FreeContiguous(void *p) {if(p){assert(joined&&!apuLive&&!voiceLive);--allocated;std::free(p);}}
}}
}
namespace Mixer {
void cleanupAudio() {assert(joined&&!apuLive&&!voiceLive);}
void requestSound(short *out,int count) {
 assert(count==1024&&started);
 if(mode==1)position=se_xodk_audio.nextChunk*frames; // hardware catches up while mixing
 if(mode>=2&&generated==0)std::this_thread::sleep_for(std::chrono::milliseconds(mode==2?90:65)); // modulo cursor can hide lost write-ahead
 std::fill_n(out,count*2,short(++generated));
 if(generated==20)running=false;
}
}
int main() {
 for(int n=1;n<=7;++n) {
  failure=n;
  {SoundDevice_XboxAudio device;assert(device.error.has_value());}
  assert(!allocated&&!apuLive&&!voiceLive&&!started&&joined);
 }
 failure=0;
 for(unsigned scenario=0;scenario<4;++scenario) {
  mode=scenario;generated=observations=position=0;previousPCM.clear();
  {
   SoundDevice_XboxAudio device;assert(!device.error&&allocated==1&&started);
   pump(nullptr);checkLastPlayingChunk();
   assert(generated==20&&se_xodk_audio.mixedBuffers==19&&observations>20);
   if(mode!=0)assert(se_xodk_audio.recoveries>0);
   // Each published chunk contains a complete PCM block or recovery silence.
   for(unsigned chunk=0;chunk<chunks;++chunk) {
    auto *pcm=reinterpret_cast<short*>(static_cast<unsigned char*>(memory)+chunk*chunkBytes);
    for(unsigned i=1;i<frames*2;++i)assert(pcm[i]==pcm[0]);
   }
  }
  previousPCM.clear();
  assert(!allocated&&!apuLive&&!voiceLive&&!started&&joined);
 }
 std::cout<<"PASS: seven initialization failures, normal ring wraps, catch-up during mixing, lost write-ahead/full-lap recovery, PCM block integrity, active-chunk ownership and cleanup\n";
}
'''.replace('AUDIO_SOURCE', str(ROOT/'source/platforms/xodk/audio.cpp'))
    (work/'test.cpp').write_text(source)
    subprocess.run(['c++','-std=c++17','-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-I'+str(work),str(work/'test.cpp'),'-o',str(work/'test')],check=True)
    subprocess.run([str(work/'test')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1'))
