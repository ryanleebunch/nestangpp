// Fast test bench: runs a .nes file on the NES core alone, without HDMI, menu and SD card. See README.md
// Vtop ROM FRAMES OUT [--press FRAME:MASK:FRAMES ...] [--blargg] [--ac]
//   --press    buttons of controller 1, bits: A, B, Select, Start, Up, Down, Left, Right (8 is Start)
//   --blargg   stop 20 frames after the test has written its final status to $6000
//   --save-ram also write OUT.saves: for each byte of $6000-$7FFF, 1: the game has written something other than 0 there,
//              2: such a write was refused by the mapper, 3: both. For tests/save_ram_test.py
//   --ac       stop when AccuracyCoin has finished: its flag $35 was set, and then 0 for 45 frames
// Writes OUT.pic (256 x 240 color numbers), OUT.ram (work RAM), OUT.vram and OUT.wram ($6000-$7FFF)
#include "Vtop.h"
#include "Vtop___024root.h"
#include "Vtop_top.h"
#include "verilated.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
int main(int c,char**v){
  if(c<4){ fprintf(stderr,"Vtop ROM FRAMES OUT [--press FRAME:MASK:FRAMES] [--blargg] [--ac]\n"); return 1; }
  Vtop*t=new Vtop; auto&m=t->top->mem; memset(&m[0],0,4194304);
  FILE*f=fopen(v[1],"rb"); if(!f){ perror(v[1]); return 1; } unsigned char h[16]; fread(h,1,16,f); fread(&m[0],1,h[4]*16384,f); fread(&m[0x200000],1,h[5]*8192,f); fclose(f);
  auto lg=[](int n,int mx){int r=0; while((1<<r)<n&&r<7) r++; return r;};
  bool n2=(h[7]&12)==8; unsigned long long fl=0;
  fl|=(h[6]>>4)|(h[7]&0xf0); fl|=(unsigned long long)std::max(0,lg(h[4],7))<<8; fl|=(unsigned long long)lg(h[5],7)<<11;
  fl|=(unsigned long long)(h[6]&1)<<14; fl|=(unsigned long long)(h[5]==0)<<15; fl|=(unsigned long long)((h[6]>>3)&1)<<16;
  if(n2) fl|=(unsigned long long)h[8]<<17; fl|=(unsigned long long)((h[6]>>1)&1)<<25; if(n2) fl|=(unsigned long long)(h[10]&15)<<26|(unsigned long long)(h[10]>>4)<<31;
  int frames=atoi(v[2]); std::string out=v[3]; struct P{int f,m,l;}; std::vector<P> ps; bool bl=false; int dn=0; bool ac=false,seen=false,sr=false; std::vector<unsigned char> sv(8192);
  for(int i=4;i<c;i++){ if(!strcmp(v[i],"--press")){P p; sscanf(v[++i],"%d:%i:%d",&p.f,&p.m,&p.l); ps.push_back(p);}
    if(!strcmp(v[i],"--blargg")) bl=true; if(!strcmp(v[i],"--ac")) ac=true; if(!strcmp(v[i],"--save-ram")) sr=true; if(v[i][0]=='+') Verilated::commandArgs(c,v); }
  auto clk=[&]{t->clk=0;t->eval();t->clk=1;t->eval();};
  t->reset_nes=1; t->flags=0; for(int i=0;i<50;i++)clk(); t->flags=(fl&~0x600ffull)|0x600ff; clk(); t->flags=fl; for(int i=0;i<100;i++)clk(); t->reset_nes=0;
  std::vector<unsigned char> pic(256*240); int fr=0; int ls=0;
  while(fr<frames){ int j=0; for(auto&p:ps) if(fr>=p.f&&fr<p.f+p.l) j|=p.m; t->joy1=j; clk();
    if(sr&&t->top->save_write&&t->top->save_data) sv[t->top->save_addr&8191]|=t->top->save_allow?1:2;
    if(t->scanline<240&&t->cycle<256) pic[t->scanline*256+t->cycle]=t->color;
    if(t->scanline==241&&ls==240){fr++; if(bl&&m[0x3c0001]==0xde&&m[0x3c0002]==0xb0&&m[0x3c0003]==0x61&&m[0x3c0000]<0x80&&++dn>20) break; if(ac){ static int idle=0; if(m[0x380000+0x35]) {seen=true; idle=0;} else if(seen&&++idle>45) break;}} ls=t->scanline; }
  f=fopen((out+".pic").c_str(),"wb"); fwrite(pic.data(),1,pic.size(),f); fclose(f);
  f=fopen((out+".ram").c_str(),"wb"); fwrite(&m[0x380000],1,2048,f); fclose(f);
  f=fopen((out+".vram").c_str(),"wb"); fwrite(&m[0x300000],1,2048,f); fclose(f);
  f=fopen((out+".wram").c_str(),"wb"); fwrite(&m[0x3c0000],1,8192,f); fclose(f);
  if(sr){ f=fopen((out+".saves").c_str(),"wb"); fwrite(sv.data(),1,8192,f); fclose(f); }
  printf("frames %d\n",fr);
}
