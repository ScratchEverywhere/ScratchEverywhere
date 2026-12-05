#!/usr/bin/env python3
"""Exercise actual Xbox 360 rounded UI fills, including alpha overlap and corner parity."""
import pathlib
import subprocess
import tempfile
ROOT = pathlib.Path(__file__).resolve().parents[1]
s = (ROOT/'source/renderers/xbox360/renderer_xbox360.cpp').read_text()
method = s[s.index('void Renderer_Xbox360::drawRoundedBox('):s.index('\nvoid Renderer_Xbox360::renderSprites()')]
h = (ROOT/'include/renderer.hpp').read_text()
radii = h[h.index('struct SE_EXPORT CornerRadii'):h.index('class SE_EXPORT Renderer {')].replace('SE_EXPORT ', '')
code = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <utility>
namespace Render {
''' + radii + r'''
}
struct Renderer_Xbox360 {
 std::map<std::pair<int,int>,int> pixels;
 int calls=0;
 void fillRect(int x,int y,int w,int h,uint8_t,uint8_t,uint8_t,uint8_t) {
  assert(w>=0 && h>0); ++calls;
  for (int yy=y; yy<y+h; ++yy) for (int xx=x; xx<x+w; ++xx) assert((++pixels[{xx,yy}]==1));
 }
 void drawRoundedBox(int,int,int,int,const Render::CornerRadii &,uint8_t,uint8_t,uint8_t,uint8_t);
};
''' + method + r'''
int main() {
 Renderer_Xbox360 r;
 r.drawRoundedBox(0,20,0,0,{},1,2,3,128); assert(r.calls==0);
 r.drawRoundedBox(20,10,10,5,{},1,2,3,128); assert(r.calls==1 && r.pixels.size()==200);
 // Uniform corners retain the previous raster coverage exactly.
 for(int radius=0; radius<=10; ++radius) {
  r={}; r.drawRoundedBox(40,20,20,10,Render::CornerRadii::all(radius),1,2,3,128);
  for(int y=0;y<20;++y) {
   int row=std::min(y,19-y), inset=0;
   if(row<radius) { double dy=radius-row-0.5; inset=int(std::ceil(radius-std::sqrt(double(radius)*radius-dy*dy))); }
   for(int x=0;x<40;++x) assert(bool(r.pixels.count({x,y}))==(x>=inset && x<40-inset));
  }
 }
 // Four asymmetric corner layouts: only the requested corner loses coverage.
 for(int c=0;c<4;++c) {
  Render::CornerRadii v{};
  if(c==0)v.topLeft=8; if(c==1)v.topRight=8; if(c==2)v.bottomRight=8; if(c==3)v.bottomLeft=8;
  r={}; r.drawRoundedBox(40,20,20,10,v,1,2,3,128);
  const std::pair<int,int> corners[]={{0,0},{39,0},{39,19},{0,19}};
  for(int k=0;k<4;++k) assert(bool(r.pixels.count(corners[k]))==(k!=c));
 }
 // Oversized radii must be normalized and remain inside the rectangle, with no alpha overlap.
 r={}; r.drawRoundedBox(20,10,10,5,{100,50,80,60},1,2,3,128);
 for(auto [p,count]:r.pixels) assert(p.first>=0 && p.first<20 && p.second>=0 && p.second<10 && count==1);
 assert(!r.pixels.empty());
 std::cout << "PASS: per-corner UI radii, uniform parity, bounds and non-overlapping alpha fills\n";
}
'''
with tempfile.TemporaryDirectory(prefix='se-xbox360-ui-') as temp:
    p=pathlib.Path(temp); (p/'test.cpp').write_text(code)
    subprocess.run(['c++','-std=c++17','-O2',str(p/'test.cpp'),'-o',str(p/'test')],check=True)
    subprocess.run([str(p/'test')],check=True)
