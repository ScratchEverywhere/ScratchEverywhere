#!/usr/bin/env python3
"""Check the production SoundFont endian adapter against SF2 record layouts."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
source = (ROOT / 'source/audiostack.cpp').read_text()
start = source.index('namespace {\nuint16_t sf2ReadLe16')
end = source.index('} // namespace', start) + len('} // namespace')
helper = source[start:end]
driver = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <string_view>
#include <vector>
using Bytes = std::vector<uint8_t>;
static Bytes chunk(const char *id, Bytes body) {
    Bytes result(id, id + 4);
    uint32_t n = body.size();
    for (int i = 0; i < 4; ++i) result.push_back(uint8_t(n >> (i * 8)));
    result.insert(result.end(), body.begin(), body.end());
    if (n & 1) result.push_back(0);
    return result;
}
static void append(Bytes &a, const Bytes &b) { a.insert(a.end(), b.begin(), b.end()); }
static uint32_t be32(const Bytes &b, size_t p) {
    return uint32_t(b[p]) << 24 | uint32_t(b[p+1]) << 16 | uint32_t(b[p+2]) << 8 | b[p+3];
}
static size_t locate(const Bytes &b, const char *id) {
    auto at = std::search(b.begin(), b.end(), id, id + 4);
    assert(at != b.end()); return size_t(at - b.begin());
}
'''
main = r'''
int main() {
    // Generator key/velocity ranges contain bytes, unlike the other generator amounts.
    Bytes generators = {43,0,12,99, 44,0,3,127, 8,0,0x34,0x12};
    Bytes pdta = {'p','d','t','a'};
    append(pdta, chunk("pgen", generators));
    append(pdta, chunk("igen", generators));
    append(pdta, chunk("pbag", {0x34,0x12,0x78,0x56}));
    append(pdta, chunk("ibag", {0x34,0x12,0x78,0x56}));
    append(pdta, chunk("pmod", {1,2,3,4,5,6,7,8,9,10}));
    append(pdta, chunk("imod", {1,2,3,4,5,6,7,8,9,10}));
    Bytes phdr(38, 'N');
    for (size_t i=20;i<phdr.size();++i) phdr[i]=uint8_t(i);
    append(pdta, chunk("phdr", phdr));
    Bytes inst(22, 'I'); inst[20]=0x34;inst[21]=0x12;
    append(pdta, chunk("inst", inst));
    Bytes shdr(46, 'S');
    for (size_t i=20;i<shdr.size();++i) shdr[i]=uint8_t(i);
    append(pdta, chunk("shdr", shdr));
    Bytes sdta = {'s','d','t','a'};
    append(sdta, chunk("smpl", {0x34,0x12,0xfe,0xff}));
    Bytes body = {'s','f','b','k'};
    append(body, chunk("LIST", sdta));append(body, chunk("LIST", pdta));
    append(body, chunk("INAM", {'o','d','d'}));
    Bytes file = chunk("RIFF", body);
    convertSf2ChunksBigEndian(file.data(),0,file.size());
    assert(be32(file,4)==body.size());
    assert(file[8]=='s' && file[9]=='f' && file[10]=='b' && file[11]=='k');
    size_t p=locate(file,"smpl");
    assert(be32(file,p+4)==4);
    assert((Bytes(file.begin()+p+8,file.begin()+p+12)==Bytes{0x12,0x34,0xff,0xfe}));
    for (const char *id : {"pgen","igen"}) {
        p=locate(file,id)+8;
        assert((Bytes(file.begin()+p,file.begin()+p+12)==Bytes{0,43,12,99,0,44,3,127,0,8,0x12,0x34}));
    }
    for (const char *id : {"pbag","ibag"}) {
        p=locate(file,id)+8;
        assert((Bytes(file.begin()+p,file.begin()+p+4)==Bytes{0x12,0x34,0x56,0x78}));
    }
    for (const char *id : {"pmod","imod"}) {
        p=locate(file,id)+8;
        assert((Bytes(file.begin()+p,file.begin()+p+10)==Bytes{2,1,4,3,6,5,8,7,10,9}));
    }
    p=locate(file,"phdr")+8;
    assert(file[p]=='N' && file[p+19]=='N');
    assert(file[p+20]==21 && file[p+21]==20 && file[p+24]==25 && file[p+25]==24);
    assert(be32(file,p+26)==0x1d1c1b1a && be32(file,p+34)==0x25242322);
    p=locate(file,"inst")+8;
    assert(file[p]=='I' && file[p+20]==0x12 && file[p+21]==0x34);
    p=locate(file,"shdr")+8;
    assert(file[p]=='S' && be32(file,p+20)==0x17161514);
    assert(file[p+40]==40 && file[p+41]==41); // pitch and correction remain bytes
    assert(file[p+42]==43 && file[p+43]==42 && file[p+44]==45 && file[p+45]==44);
    p=locate(file,"INAM");
    assert(be32(file,p+4)==3 && file[p+8]=='o' && file[p+10]=='d' && file[p+11]==0);
    // A truncated chunk cannot make the converter walk outside the supplied buffer.
    Bytes truncated={'s','m','p','l',255,255,255,255,1,2};
    auto before=truncated;
    convertSf2ChunksBigEndian(truncated.data(),0,truncated.size());
    assert(truncated==before);
}
'''
with tempfile.TemporaryDirectory(prefix='se-sf2-endian-') as directory:
    work = pathlib.Path(directory)
    (work / 'test.cpp').write_text(driver + helper + main)
    subprocess.run(['c++', '-std=c++17', '-O2', '-fsanitize=address,undefined',
                    '-fno-omit-frame-pointer', str(work / 'test.cpp'), '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test')], check=True)
print('PASS: SF2 nested chunks, signed PCM, hydra records, range bytes, padding and truncated input')
