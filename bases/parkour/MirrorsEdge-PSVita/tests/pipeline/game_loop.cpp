// Real game_app/scenario/skinning, host-only command sink. No GPU emulation.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include "core/package.h"
#include "vita/game_app.h"
using namespace amr;
using namespace amr::vita;
namespace {
std::mutex log_mutex;
void line(const char* s) { std::lock_guard<std::mutex> lock(log_mutex); std::puts(s); }
class Host : public ScenarioHost {
public:
    double now_ms() override { return double(sceKernelGetProcessTimeWide())/1000.; }
    std::unique_ptr<Package> load_package(const std::string& p, bool stream, std::string* e) override {
        return stream ? Package::load_file(p, Package::Mode::kStream, e) : Package::load_file(p, e);
    }
    bool file_exists(const std::string& p) override {
        auto f = std::fopen(p.c_str(),"rb"); if (!f) return false; std::fclose(f); return true;
    }
    void log(const std::string& s) override { line(s.c_str()); }
    void error(const std::string& s) override { line(s.c_str()); }
};
}
extern "C" {
SceUInt64 sceKernelGetProcessTimeWide() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int sceKernelDelayThread(SceUInt usec) { std::this_thread::sleep_for(std::chrono::microseconds(usec)); return 0; }
int sceCtrlSetSamplingMode(SceCtrlPadInputMode) { return 0; }
int sceCtrlPeekBufferPositive(int,SceCtrlData* pad,int) { std::memset(pad,0,sizeof *pad); pad->lx=pad->ly=pad->rx=pad->ry=128; return 1; }
}
int main(int argc, char** argv) {
    if (argc<3) { std::fprintf(stderr,"usage: amr_pipeline_proof DATA 0|1 [ticks] [paced|fast]\n"); return 2; }
    std::string data=argv[1];
    GameAppOptions opt;
    opt.skin_neon=argc>5 && std::string(argv[5])=="neon";
    opt.skin_stress=argc>6 ? std::atoi(argv[6]) : 0;
    opt.pipeline=std::string(argv[2])=="1";
    opt.autopilot=true; opt.pace_autopilot=argc>4 && std::string(argv[4])=="paced";
    opt.autoexit=true;
    opt.scenario.package_dir=data+"/packages";
    opt.scenario.ticks=argc>3 ? std::atoi(argv[3]) : 900;
    opt.scenario.dt=1.f/30.f; opt.scenario.bit_dump=true;
    opt.scenario.start="checkpoint"; opt.scenario.route="chapter1_progress";
    opt.scenario.packages={"Core","Engine","GameFramework","IpDrv","GFxUI","Kynapse","AliceGame","Chapter1_L1_P","Chapter1_L1_Doctor_Ins"};
    opt.scene_path=data+"/vita-scene-an/Chapter1_L1.vsc";
    opt.texture_dir=data+"/vita-textures";
    opt.alice_dir=data+"/vita-skel"; opt.alice_texture_dir=opt.alice_dir+"/textures";
    opt.alice_dir_london=data+"/vita-skel-london"; opt.alice_texture_dir_london=opt.alice_dir_london+"/textures";
    opt.npc_dir=data+"/vita-npc";
    Host host; GameAppStats stats;
    try { return run_game_app(host,opt,line,&stats); }
    catch (const std::exception& e) { std::fprintf(stderr,"pipeline proof: %s\n",e.what()); return 1; }
}
