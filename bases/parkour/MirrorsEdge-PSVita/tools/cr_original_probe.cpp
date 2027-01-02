// Read-only world observations of the locally recompiled original.
// Optional controller injection writes only the input-service result.
#include <rex/rex_app.h>
#include <rex/ppc/function.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xmemory.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
extern "C" uint64_t rex_gt_frame_count(void);
namespace {
rex::memory::Memory* mem;
FILE* capture_file;
PPCFunc* originals[5];
uint32_t read32(uint32_t a) { uint32_t v; memcpy(&v,mem->TranslateVirtual<void*>(a),4); return __builtin_bswap32(v); }
void snapshot(int id,uint32_t self,uint32_t result) {
 if(self<0x40000000 || self>=0x50000000) return;
 uint64_t frame=rex_gt_frame_count();
 uint32_t h[]={uint32_t(frame),uint32_t(id),self,result};
 fwrite(h,4,4,capture_file);
 fwrite(mem->TranslateVirtual<void*>(self),1,0x3000,capture_file);
 if(result>=0x40000000 && result<0x80000000) fwrite(mem->TranslateVirtual<void*>(result),1,16,capture_file);
 else { uint8_t zero[16]{}; fwrite(zero,1,16,capture_file); }
 fflush(capture_file);
}
}
#define HOOK(N) REX_FUNC(hook##N) { auto self=ctx.r3.u32, result=ctx.r5.u32; originals[N](ctx,base); snapshot(N,self,result); }
HOOK(0) HOOK(1) HOOK(2) HOOK(3)
REX_FUNC(hook4);
void InstallProbeHook(rex::Runtime* r) {
 const char* path=getenv("CR_PROBE_LOG"); if(!path) return;
 capture_file=fopen(path,"wb"); if(!capture_file) return;
 mem=r->memory();
 const uint32_t addresses[]={0x825752A0,0x82573A88,0x829DECE0,0x82AAF830,0x824E3EF0};
 PPCFunc* hooks[]={hook0,hook1,hook2,hook3,hook4};
 for(int i=0;i<5;i++){ originals[i]=r->function_dispatcher()->GetFunction(addresses[i]); if(originals[i]) r->function_dispatcher()->SetFunction(addresses[i],hooks[i]); }
}
#include <dlfcn.h>
#include <rex/input/input.h>
#include <set>
namespace { std::set<uint32_t> nodes; FILE* node_log=nullptr; }
REX_FUNC(hook4) { auto self=ctx.r3.u32; originals[4](ctx,base); nodes.insert(self); }
extern "C" void __imp__XamInputGetState(PPCContext& ctx,uint8_t* base) {
 static auto original=(PPCFunc*)dlsym(RTLD_NEXT,"__imp__XamInputGetState");
 auto ptr=ctx.r5.u32; original(ctx,base);
 const char* control=getenv("CR_INPUT_FILE");
 if(!control || !mem || !ptr) return;
 FILE* f=fopen(control,"r"); if(!f) return;
 int buttons,lx,ly,rx,ry;
 if(fscanf(f,"%d %d %d %d %d",&buttons,&lx,&ly,&rx,&ry)==5){
  auto* state=mem->TranslateVirtual<rex::input::X_INPUT_STATE*>(ptr);
  state->packet_number=uint32_t(rex_gt_frame_count());
  state->gamepad.buttons=buttons;
  state->gamepad.thumb_lx=lx;state->gamepad.thumb_ly=ly;
  state->gamepad.thumb_rx=rx;state->gamepad.thumb_ry=ry;
  ctx.r3.u64=0;
  if(!node_log){ auto name=std::string(control)+".nodes";node_log=fopen(name.c_str(),"wb"); }
  if(node_log){
   uint32_t header[]={uint32_t(rex_gt_frame_count()),0,ptr};fwrite(header,4,3,node_log);fwrite(state,1,16,node_log);
   for(auto n:nodes){ uint32_t h[]={uint32_t(rex_gt_frame_count()),n,read32(n)};fwrite(h,4,3,node_log);fwrite(mem->TranslateVirtual<void*>(n),1,512,node_log); }
   fflush(node_log);
  }
 }
 fclose(f);
}
