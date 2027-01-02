#include <rex/rex_app.h>
#include <rex/ppc/function.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xmemory.h>
#include <rex/input/input.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
extern "C" uint64_t rex_gt_frame_count(void);
namespace { rex::memory::Memory* mem;FILE* trace_file;FILE* inf;std::mutex mu;
uint32_t addrs[]={0x8245DB78,0x822F6C18,0x826C1DA8,0x826BCEB8,0x825E1E58,0x825E1D18,0x825E6C80};
bool valid(uint32_t a){return a>=0x40000000&&a<0x50000000;}
uint32_t u(uint32_t a){uint32_t value=0;mach_vm_size_t n=0;mach_vm_read_overwrite(mach_task_self(),(mach_vm_address_t)mem->TranslateVirtual<void*>(a),4,(mach_vm_address_t)&value,&n);return __builtin_bswap32(value);}
void record(int id,int phase,PPCContext& c){std::lock_guard<std::mutex> guard(mu);uint32_t h[48]{};h[0]=rex_gt_frame_count();h[1]=addrs[id];h[2]=phase;h[3]=c.r3.u32;h[4]=c.r4.u32;h[5]=c.r5.u32;h[6]=c.r6.u32;h[7]=c.lr;int ix=8;
for(auto a:{c.r3.u32,c.r4.u32}){for(int off:{0,40,44,48,52})h[ix++]=valid(a)?u(a+off):0;}
uint32_t s=c.r1.u32;for(int i=0;i<12;i++){if(s<0x70000000||s>0x80000000)break;h[20+i]=u(s-8);s=u(s);}fwrite(h,4,48,trace_file);fflush(trace_file);}
}
void InstallProbeHook(rex::Runtime* r){mem=r->memory();trace_file=fopen(getenv("DV_TRACE"),"wb");inf=fopen(getenv("DF_INPUT_LOG"),"w");}
extern "C" void __imp__XamInputGetState(PPCContext& c,uint8_t* b){static auto original=(PPCFunc*)dlsym(RTLD_NEXT,"__imp__XamInputGetState");auto a=c.r5.u32,user=c.r3.u32;original(c,b);if(user||!a)return;static bool dumped=false;if(!dumped && rex_gt_frame_count()>=3700){dumped=true;FILE* out=fopen(getenv("DV_HEAP"),"wb");for(uint32_t a=0x40000000;a<0x48000000;a+=4096){char page[4096]{};mach_vm_size_t n=0;mach_vm_read_overwrite(mach_task_self(),(mach_vm_address_t)mem->TranslateVirtual<void*>(a),4096,(mach_vm_address_t)page,&n);fwrite(page,1,4096,out);}fclose(out);}FILE* f=fopen(getenv("CZ_INPUT"),"r");if(!f)return;int buttons,lx,ly,rx,ry;if(fscanf(f,"%d %d %d %d %d",&buttons,&lx,&ly,&rx,&ry)==5){auto* s=mem->TranslateVirtual<rex::input::X_INPUT_STATE*>(a);s->packet_number=rex_gt_frame_count();s->gamepad.buttons=buttons;s->gamepad.thumb_lx=lx;s->gamepad.thumb_ly=ly;s->gamepad.thumb_rx=rx;s->gamepad.thumb_ry=ry;c.r3.u64=0;fprintf(inf,"%llu %d %d %d %d %d\n",(unsigned long long)rex_gt_frame_count(),buttons,lx,ly,rx,ry);fflush(inf);}fclose(f);}
extern "C" void __imp__sub_8245DB78(PPCContext&,uint8_t*);
extern "C" void __imp__sub_822F6C18(PPCContext&,uint8_t*);
extern "C" void __imp__sub_826C1DA8(PPCContext&,uint8_t*);
extern "C" void __imp__sub_826BCEB8(PPCContext&,uint8_t*);
extern "C" void sub_8245DB78(PPCContext& c,uint8_t* b){auto s=c;record(0,0,c);__imp__sub_8245DB78(c,b);record(0,1,s);}
extern "C" void sub_822F6C18(PPCContext& c,uint8_t* b){auto s=c;record(1,0,c);__imp__sub_822F6C18(c,b);record(1,1,s);}
extern "C" void sub_826C1DA8(PPCContext& c,uint8_t* b){auto s=c;record(2,0,c);__imp__sub_826C1DA8(c,b);record(2,1,s);}
extern "C" void sub_826BCEB8(PPCContext& c,uint8_t* b){auto s=c;record(3,0,c);__imp__sub_826BCEB8(c,b);record(3,1,s);}

extern "C" void __imp__sub_825E1E58(PPCContext&,uint8_t*);
extern "C" void __imp__sub_825E1D18(PPCContext&,uint8_t*);
extern "C" void __imp__sub_825E6C80(PPCContext&,uint8_t*);
extern "C" void sub_825E1E58(PPCContext& c,uint8_t* b){auto s=c;record(4,0,c);__imp__sub_825E1E58(c,b);record(4,1,s);}
extern "C" void sub_825E1D18(PPCContext& c,uint8_t* b){auto s=c;record(5,0,c);__imp__sub_825E1D18(c,b);record(5,1,s);}
extern "C" void sub_825E6C80(PPCContext& c,uint8_t* b){auto s=c;record(6,0,c);__imp__sub_825E6C80(c,b);record(6,1,s);}
