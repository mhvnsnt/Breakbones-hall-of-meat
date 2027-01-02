// Replays the module calls that the PC recorder wrote (tools/pc_oracle/particles.inl) through our modules.
//   ME_PARTICLE_TAPES     the .particles.tsv files, separated by ':'
//   ME_PARTICLE_PACKAGES  the folder of the expanded packages
//   ME_PARTICLE_EFFECTS   the folder of the effect packages (Effects of the game)
// Each call holds the particle before and after, and the random seed before, so the result must be the same
// number and not only a likely one.
#include "core/instance.h"
#include "core/linker.h"
#include "core/particle_look.h"
#include "core/particle_source.h"
#include "core/particle_visual.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

using namespace amr;
using namespace amr::particles;

namespace {
using Words = std::vector<uint32_t>;
struct Row { int index; Words before, after; };
struct Call {
    int number = 0, effect = 0, slot = 0, lod = 0, offset = 0, alive = 0;
    bool birth = false;
    std::string cls, module;
    float dt = 0, clock = 0, tick = 0;  // the step of the emitter, its clock, the tick of the game
    std::string type;
    uint32_t seed = 0;
    VisualPose pose;
    std::vector<Row> rows;
};
struct Tape {
    std::map<int, std::string> effects;
    std::set<std::string> levels;
    std::map<std::string, std::vector<std::string>> modules; // template, emitter, LOD -> Class:Name:enabled
    std::vector<Call> calls;
};
std::string place(const std::string& path, int slot, int lod) {
    return path+'\t'+std::to_string(slot)+'\t'+std::to_string(lod);
}
Tape read(const std::string& file) {
    Tape t;
    std::ifstream in(file);
    std::map<int, VisualPose> poses;
    float tick = 0;
    size_t early = 0;  // the calls before the first line of a tick belong to that tick
    for (std::string line; std::getline(in,line);) {
        std::vector<std::string> f;
        std::istringstream s(line);
        for (std::string x; std::getline(s,x,'\t');) f.push_back(x);
        if (f.empty()) continue;
        auto num = [&](size_t i) { return std::atoi(f[i].c_str()); };
        auto real = [&](size_t i) { return std::strtof(f[i].c_str(),nullptr); };
        auto hex = [](const std::string& x) { return uint32_t(std::strtoul(x.c_str(),nullptr,16)); };
        if (f[0] == "T" && f.size() > 3) {
            tick = real(3);
            for (; early < t.calls.size() && t.calls[early].tick == 0; ++early) t.calls[early].tick = tick;
        } else if (f[0] == "C" && f.size() > 5) {
            t.effects[num(2)] = f[3];
            if (f[5] != "-") t.levels.insert(f[5].substr(0,f[5].find('.')));
        } else if (f[0] == "R" && f.size() > 8) {
            t.modules[place(f[1],num(2),num(3))].assign(f.begin()+9,f.end());
        } else if (f[0] == "L" && f.size() > 18) {
            auto& p = poses[num(2)];
            float scale[3];
            for (size_t i = 0; i < 3; ++i) {
                const Vec3 a{real(3+i*4),real(4+i*4),real(5+i*4)};
                scale[i] = std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z);
                if (scale[i] > 0) p.axes[i] = {a.x/scale[i],a.y/scale[i],a.z/scale[i]};
            }
            p.scale = {scale[0],scale[1],scale[2]};
            p.origin = {real(15),real(16),real(17)};
        } else if (f[0] == "Q" && f.size() > 20) {
            auto& c = t.calls.emplace_back();
            c.number = num(1); c.effect = num(3); c.slot = num(4); c.lod = num(5);
            c.birth = f[6] == "S"; c.cls = f[7]; c.module = f[8]; c.offset = num(9);
            c.dt = real(10); c.seed = hex(f[11]); c.alive = num(12); c.clock = real(19);
            c.tick = tick;
            if (f.size() > 21) c.type = f[21];
            c.pose = poses[c.effect];
        } else if (f[0] == "P" && !t.calls.empty()) {
            auto& r = t.calls.back().rows.emplace_back();
            r.index = num(2);
            for (size_t i = 3; i < f.size(); ++i) r.before.push_back(hex(f[i]));
            r.after = r.before;
        } else if (f[0] == "N" && !t.calls.empty()) {
            for (auto& r : t.calls.back().rows) {
                if (r.index != num(2)) continue;
                for (size_t i = 3; i < f.size(); ++i) {
                    const size_t colon = f[i].find(':');
                    r.after.at(hex(f[i].substr(0,colon))/4) = hex(f[i].substr(colon+1));
                }
            }
        }
    }
    return t;
}

// The classes our decoder keeps. Any other one is counted in the report, not hidden.
bool ours(const std::string& cls) {
    static const std::set<std::string> known{"Lifetime","Location","LocationEmitter","LocationPrimitiveSphere",
        "LocationPrimitiveCylinder","Velocity","Acceleration","AccelerationOverLifetime","VelocityOverLifetime",
        "AttractorPoint","KillHeight","KillBox","SizeMultiplyVelocity","Color","ColorOverLife","ColorScaleOverLife","Size","SizeMultiplyLife",
        "SizeScale","Rotation","RotationRate","RotationRateMultiplyLife","SubUV","Orbit","MeshRotation",
        "MeshRotationRate","MeshRotationRateMultiplyLife","AttractorLine","ColorByParameter"};
    return known.count(cls.substr(14)) != 0;
}

float at(const Words& w, size_t byte) { float f = 0; if (byte/4 < w.size()) std::memcpy(&f,&w[byte/4],4); return f; }
Vec3 vec(const Words& w, size_t byte) { return {at(w,byte),at(w,byte+4),at(w,byte+8)}; }

struct Tally {
    size_t calls = 0, values = 0, wrong = 0, skipped = 0;
    double worst = 0;
    std::vector<std::string> examples;
    void compare(const Call& c, int row, const char* what, float before, float ours, float pc) {
        ++values;
        const double error = std::fabs(double(ours)-pc);
        const double scale = std::max({std::fabs(double(pc)),std::fabs(double(before)),1e-3});
        if (error <= scale*1e-5) { worst = std::max(worst,error/scale); return; }
        ++wrong;
        if (examples.size() >= 4) return;
        char text[360];
        std::snprintf(text,sizeof text,"call %d row %d of %d %s: before %.6g ours %.6g pc %.6g  %s",
                      c.number,row,c.alive,what,before,ours,pc,c.module.c_str());
        examples.push_back(text);
    }
    void compare(const Call& c, int row, const char* what, Vec3 before, Vec3 ours, Vec3 pc) {
        compare(c,row,what,before.x,ours.x,pc.x);
        compare(c,row,what,before.y,ours.y,pc.y);
        compare(c,row,what,before.z,ours.z,pc.z);
    }
};
} // namespace

// The package keeps the table that the editor of the PC baked, and the PC reads that one. Ours, made from the object, gives
// its shape and its operation, so it must be the same. A few objects were changed after their table was made.
TEST(particle_tables_equal_those_of_the_package) {
    const char* folder = std::getenv("ME_PARTICLE_PACKAGES");
    const char* effects = std::getenv("ME_PARTICLE_EFFECTS");
    if (!folder || !effects) {
        amrtest::skip("set ME_PARTICLE_PACKAGES and ME_PARTICLE_EFFECTS to compare the baked tables");
        return;
    }
    Linker linker;
    std::string why;
    for (const char* name : {"Core","Engine","GameFramework","Ts","Tp","TdGame","TdSharedContent","TdSpContent"})
        if (auto p = Package::load_file(std::string(folder)+'/'+name+".upk",&why)) linker.add_package(std::move(p));
    std::vector<std::filesystem::path> files;
    for (const auto& file : std::filesystem::directory_iterator(effects))
        if (file.path().extension() == ".upk") files.push_back(file.path());
    std::sort(files.begin(),files.end());
    for (const auto& file : files)
        if (auto p = Package::load_file(file.string(),Package::Mode::kWhole,&why)) linker.add_package(std::move(p));
        else std::printf("  %s: %s\n",file.string().c_str(),why.c_str());
    linker.link();
    instantiate_all(linker,nullptr);
    struct Count { size_t same = 0, wrong = 0, old = 0, none = 0, values = 0; double worst = 0; };
    std::map<std::string,Count> all;
    size_t shown = 0;
    for (const Object* module : linker.objects()) {
        if (!module || !module->cls || !module->props || apt::type_name(module).rfind("ParticleModule",0) != 0) continue;
        for (const Property* q : module->cls->all_props) {
            const auto* type = q->pk == PropKind::Struct ? prop_struct_type(q) : nullptr;
            const std::string raw_type = type ? names().str(type->name) : std::string();
            if (raw_type.rfind("RawDistribution",0) != 0) continue;
            const auto raw = apt::property(module,names().str(q->name).c_str());
            const auto table = raw.field("LookupTable");
            const Object* object = raw.field("Distribution").object();
            if (!object) continue;
            auto& c = all[apt::type_name(object)];
            if (table.array().num < 3) { ++c.none; continue; }
            const auto ours = baked_distribution(object,raw_type == "RawDistributionVector");
            const auto read = raw_distribution(module,names().str(q->name).c_str());
            const float scale_pc = raw.field("LookupTableTimeScale").as<float>(PropKind::Float);
            const float start_pc = raw.field("LookupTableStartTime").as<float>(PropKind::Float);
            bool wrong = read.lookup.size() != size_t(table.array().num) || read.time_scale != scale_pc || read.start_time != start_pc ||
                         read.op != ours.op || read.chunk != ours.chunk;
            bool old = ours.lookup.size() != size_t(table.array().num) || start_pc != ours.start_time ||
                       std::fabs(scale_pc-ours.time_scale) > 1e-5f*std::fabs(ours.time_scale);
            for (size_t k = 2; !wrong && k < read.lookup.size(); ++k) {
                const float pc = table.element(int(k)).as<float>(PropKind::Float);
                wrong = read.lookup[k] != pc;
                ++c.values;
                if (old) continue;
                const double off = std::fabs(double(pc)-ours.lookup[k]), scale = std::max(1.0,std::fabs(double(pc)));
                old = off > scale*2e-5;
                if (!old) c.worst = std::max(c.worst,off/scale);
            }
            wrong ? ++c.wrong : old ? ++c.old : ++c.same;
            if ((wrong || old) && shown++ < 12) {
                std::printf("  %s %s of %s: %zu values, the package %d\n",names().str(q->name).c_str(),apt::type_name(object).c_str(),
                            module->path().c_str(),ours.lookup.size(),table.array().num);
                for (size_t k = 2; k < std::min<size_t>(ours.lookup.size(),10); ++k)
                    std::printf("    %g/%g",double(ours.lookup[k]),double(table.element(int(k)).as<float>(PropKind::Float)));
                std::printf("\n");
            }
        }
    }
    size_t checked = 0, older = 0;
    for (const auto& [type,c] : all) {
        std::printf("  %-34s %5zu same, %3zu wrong, %3zu older than their object, %5zu without a table, %7zu values, worst %.1e\n",type.c_str(),c.same,c.wrong,c.old,c.none,c.values,c.worst);
        if (type != "DistributionFloatParticleParameter") CHECK_EQ(c.wrong,size_t(0));
        checked += c.same; older += c.old;
    }
    CHECK(checked > 40000);
    CHECK(older < checked/1000);
}

TEST(particle_tape_modules_match_pc) {
    const char* files = std::getenv("ME_PARTICLE_TAPES");
    const char* folder = std::getenv("ME_PARTICLE_PACKAGES");
    if (!files || !folder) {
        amrtest::skip("set ME_PARTICLE_TAPES and ME_PARTICLE_PACKAGES to compare the modules with the PC");
        return;
    }
    std::map<std::string,Tally> all;
    std::map<std::string,size_t> left;
    std::set<std::string> told;
    std::istringstream list(files);
    for (std::string file; std::getline(list,file,':');) {
        const Tape tape = read(file);
        CHECK(!tape.calls.empty());
        Linker linker;
        std::set<std::string> names{"Core","Engine","GameFramework","Ts","Tp","TdGame","TdSharedContent","TdSpContent"};
        names.insert(tape.levels.begin(),tape.levels.end());
        for (const auto& name : names) {
            std::string why;
            if (auto p = Package::load_file(std::string(folder)+'/'+name+".upk",&why)) linker.add_package(std::move(p));
        }
        linker.link();
        instantiate_all(linker,nullptr);
        std::map<std::string,std::shared_ptr<const Program>> programs;
        for (const auto& c : tape.calls) {
            const std::string cls = c.cls.substr(14)+(c.birth?" birth":" update");
            if (!ours(c.cls)) { ++left[cls+" (class not simulated)"]; continue; }
            // The PC keeps its components in a pool, and the tape says nothing when one takes another template.
            // The module belongs to its template, so its own path says which one it is.
            std::string path = c.module.substr(0,c.module.rfind('.'));
            if (!tape.modules.count(place(path,c.slot,c.lod))) path = tape.effects.at(c.effect);
            auto [found,fresh] = programs.emplace(path,nullptr);
            if (fresh)
                if (const Object* system = linker.find(path,"ParticleSystem"))
                    found->second = std::make_shared<Program>(decode(system,true));
            if (!found->second) { ++left["template not in the packages: "+path]; continue; }
            const auto& program = *found->second;
            const auto row = tape.modules.find(place(path,c.slot,c.lod));
            if (row == tape.modules.end()) { ++left["no module list"]; continue; }
            size_t index = 0, kept = 0, images = 0x80;
            bool here = false;
            const std::string name = c.module.substr(c.module.rfind('.')+1);
            for (const auto& m : row->second) {
                const size_t a = m.find(':'), b = m.rfind(':');
                // The images of a particle follow the data of all its modules, those switched off included.
                if (m.rfind("ParticleModuleAcceleration:",0) == 0) images += 12;
                if (m.rfind("ParticleModuleOrbit:",0) == 0) images += 0x48;
                if (a == std::string::npos || m.substr(b+1) == "0" || !ours(m.substr(0,a))) continue;
                if (m.substr(a+1,b-a-1) == name) { index = kept; here = true; }
                ++kept;
            }
            const auto& slot = program.slots.at(size_t(c.slot));
            if (!here || size_t(c.lod) >= slot.lods.size() || slot.lods[size_t(c.lod)].modules.size() != kept) {
                ++left[cls+" (module list differs)"];
                if (told.insert(place(path,c.slot,c.lod)).second && told.size() < 12) {
                    std::printf("    %s slot %d LOD %d:",path.c_str(),c.slot,c.lod);
                    for (const auto& m : row->second) std::printf(" %s",m.substr(14).c_str());
                    std::printf("\n      ours, %zu slots:",program.slots.size());
                    if (size_t(c.lod) < slot.lods.size())
                        for (const auto& m : slot.lods[size_t(c.lod)].modules) std::printf(" %d",int(m.kind));
                    std::printf("\n");
                }
                continue;
            }
            const auto& lod = slot.lods[size_t(c.lod)];
            const auto& module = lod.modules[index];
            auto& tally = all[cls];
            const bool draws = module.value.draws() || module.extra.draws() || module.third.draws();
            // A module draws once per particle, from the last to the first. The seed of one row is known only
            // when every row was recorded.
            // A script names the parameters of an effect, and the tape does not hold them.
            const bool parameter = module.value.source == Distribution::Source::Parameter ||
                                   module.extra.source == Distribution::Source::Parameter;
            if (parameter || module.kind == Kind::Sibling || module.kind == Kind::Orbit ||
                (!c.birth && draws && size_t(c.alive) != c.rows.size())) { ++tally.skipped; continue; }
            ++tally.calls;
            Random rng{c.seed};
            for (size_t n = c.rows.size(); n-- > 0;) {
                const auto& r = c.rows[n];
                ModuleCall k;
                k.slot = size_t(c.slot); k.lod = size_t(c.lod); k.module = index;
                k.birth = c.birth; k.dt = c.dt; k.clock = c.clock; k.pose = c.pose; k.rng = rng;
                const size_t payload = size_t(c.offset);
                auto& s = k.now;
                s.age = c.birth ? c.dt : 0;
                s.relative = at(r.before,0xc);
                const float inverse = at(r.before,0x1c);
                s.lifetime = inverse > 0 ? 1/inverse : 0;
                s.position = vec(r.before,0x10); k.base_velocity = vec(r.before,0x20);
                s.rotation = at(r.before,0x2c); s.velocity = vec(r.before,0x30);
                k.base_rotation_rate = at(r.before,0x3c); k.base_size = vec(r.before,0x40);
                s.rotation_rate = at(r.before,0x4c); s.size = vec(r.before,0x50);
                s.color = vec(r.before,0x60); s.alpha = at(r.before,0x6c);
                k.base_color = vec(r.before,0x70); k.base_alpha = at(r.before,0x7c);
                if (module.kind == Kind::Acceleration) k.acceleration = vec(r.before,payload);
                // Time of the last change, column and row of the first image, blend, column and row of the second one.
                // A mesh keeps the place in the texture instead of the column and the row.
                const float columns = lod.visual->columns, rows = lod.visual->rows;
                const float col = lod.mesh ? columns : 1.f, line = lod.mesh ? rows*columns : columns;
                if (module.kind == Kind::SubUV && !c.birth) {
                    s.first = uint8_t(at(r.before,images+4)*col+at(r.before,images+8)*line);
                    s.blend = at(r.before,images+12);
                    s.second = uint8_t(at(r.before,images+16)*col+at(r.before,images+20)*line);
                    k.image_time = at(r.before,images);
                }
                CHECK(replay_module(program,k));
                rng = k.rng;
                const float after = at(r.after,0x1c);
                tally.compare(c,r.index,"relative time",at(r.before,0xc),s.relative,at(r.after,0xc));
                tally.compare(c,r.index,"1/lifetime",inverse,s.lifetime>0?1/s.lifetime:0,after);
                tally.compare(c,r.index,"position",vec(r.before,0x10),s.position,vec(r.after,0x10));
                tally.compare(c,r.index,"base velocity",vec(r.before,0x20),k.base_velocity,vec(r.after,0x20));
                tally.compare(c,r.index,"rotation",at(r.before,0x2c),s.rotation,at(r.after,0x2c));
                tally.compare(c,r.index,"velocity",vec(r.before,0x30),s.velocity,vec(r.after,0x30));
                tally.compare(c,r.index,"base turning speed",at(r.before,0x3c),k.base_rotation_rate,at(r.after,0x3c));
                tally.compare(c,r.index,"base size",vec(r.before,0x40),k.base_size,vec(r.after,0x40));
                tally.compare(c,r.index,"turning speed",at(r.before,0x4c),s.rotation_rate,at(r.after,0x4c));
                tally.compare(c,r.index,"size",vec(r.before,0x50),s.size,vec(r.after,0x50));
                tally.compare(c,r.index,"colour",vec(r.before,0x60),s.color,vec(r.after,0x60));
                tally.compare(c,r.index,"alpha",at(r.before,0x6c),s.alpha,at(r.after,0x6c));
                tally.compare(c,r.index,"base colour",vec(r.before,0x70),k.base_color,vec(r.after,0x70));
                tally.compare(c,r.index,"base alpha",at(r.before,0x7c),k.base_alpha,at(r.after,0x7c));
                if (module.kind == Kind::Acceleration)
                    tally.compare(c,r.index,"acceleration",vec(r.before,payload),k.acceleration,vec(r.after,payload));
                if (module.kind == Kind::SubUV) {
                    const auto cell = [&](size_t o) { return at(r.after,images+o)*col+at(r.after,images+o+4)*line; };
                    tally.compare(c,r.index,"first image",0,float(s.first),cell(4));
                    tally.compare(c,r.index,"blend",0,s.blend,at(r.after,images+12));
                    // The PC always writes the second image, but shows it only when it blends.
                    if (s.blend != 0) tally.compare(c,r.index,"second image",0,float(s.second),cell(16));
                }
            }
        }
    }
    for (const auto& [cls,t] : all) {
        std::printf("    %-34s %4zu calls, %6zu values, %5zu wrong, worst accepted %.1e%s\n",cls.c_str(),t.calls,t.values,
                    t.wrong,t.worst,t.skipped?(", "+std::to_string(t.skipped)+" calls not replayed").c_str():"");
        for (const auto& e : t.examples) std::printf("        %s\n",e.c_str());
        CHECK_EQ(t.wrong,size_t(0));
    }
    for (const auto& [what,n] : left) std::printf("    left out: %s, %zu calls\n",what.c_str(),n);
}

// How high the smoke of a vent rises, how large it gets and how fast it is, by tenth of its life: the particles of the PC
// tapes against 60 s of our simulator with the same template, level of detail and pose. The level of a PC effect changes while
// its particles live, and each keeps the life that the level of its birth gave it. So only the particles whose birth is on the
// tape count, under the level of that birth, and for the shape of the plume only while that level still runs.
TEST(particle_plumes_rise_as_on_the_pc) {
    const char* files = std::getenv("ME_PARTICLE_TAPES");
    const char* folder = std::getenv("ME_PARTICLE_PACKAGES");
    if (!files || !folder) {
        amrtest::skip("set ME_PARTICLE_TAPES and ME_PARTICLE_PACKAGES to compare the plumes with the PC");
        return;
    }
    struct Bin { double n = 0, height = 0, size = 0, speed = 0; };
    struct Plume { std::array<Bin,10> pc{}, own{}; std::set<std::pair<int,int>> seen; VisualPose pose; int slot = 0, lod = 0; std::string path;
                   std::shared_ptr<const Program> program; double shortest = 1e9, longest = 0; size_t lives = 0; };
    std::map<std::string,Plume> all;
    size_t known = 0, moved = 0, unknown = 0;
    const auto add = [](std::array<Bin,10>& bins, float t, float height, float size, float speed) {
        auto& b = bins[size_t(std::clamp(int(t*10),0,9))];
        ++b.n; b.height += height; b.size += size; b.speed += speed;
    };
    std::istringstream list(files);
    for (std::string file; std::getline(list,file,':');) {
        const Tape tape = read(file);
        std::map<std::string,Plume*> here;
        const auto life_of = [](const Row& r) { return r.after.size() > 0x1c/4 ? r.after[0x1c/4] : 0; };
        std::map<std::tuple<int,int,uint32_t>,int> born;  // effect, emitter, the bits of 1/life: the level
        for (const auto& c : tape.calls)
            if (c.birth && c.cls == "ParticleModuleLifetime")
                for (const auto& r : c.rows) born[{c.effect,c.slot,life_of(r)}] = c.lod;
        for (const auto& c : tape.calls) {
            const bool birth = c.birth && c.cls == "ParticleModuleLifetime";
            if ((c.birth && !birth) || c.module.find("Smoke_VentSmoke_0") == std::string::npos) continue;
            const std::string path = c.module.substr(0,c.module.rfind('.'));
            // A pose that turns the plume away from the vertical, or a local plume, has another height.
            if (std::fabs(c.pose.axes[2].z-1) > 1e-3f || path.find("Local") != std::string::npos) continue;
            for (const auto& r : c.rows) {
                const float inverse = at(r.after,0x1c);
                if (!(inverse > 0)) continue;
                const auto from = born.find({c.effect,c.slot,life_of(r)});
                if (from == born.end()) { ++unknown; continue; }
                const std::string key = path+" slot "+std::to_string(c.slot)+" level "+std::to_string(from->second);
                auto& plume = all[key];
                if (plume.path.empty()) plume.path = path, plume.slot = c.slot, plume.lod = from->second, plume.pose = c.pose;
                here[key] = &plume;
                ++known, ++plume.lives;
                plume.shortest = std::min(plume.shortest,1./inverse), plume.longest = std::max(plume.longest,1./inverse);
                if (from->second != c.lod) { ++moved; continue; }
                if (birth || std::fabs(plume.pose.scale.x-c.pose.scale.x) > .01f) continue;
                add(plume.pc,at(r.after,0xc),at(r.after,0x18)-c.pose.origin.z,at(r.after,0x50),at(r.after,0x38));
            }
        }
        if (std::none_of(here.begin(),here.end(),[](const auto& h) { return !h.second->program; })) continue;
        Linker linker;
        std::set<std::string> names{"Core","Engine","GameFramework","Ts","Tp","TdGame","TdSharedContent","TdSpContent"};
        names.insert(tape.levels.begin(),tape.levels.end());
        for (const auto& name : names) {
            std::string why;
            if (auto p = Package::load_file(std::string(folder)+'/'+name+".upk",&why)) linker.add_package(std::move(p));
        }
        linker.link();
        instantiate_all(linker,nullptr);
        for (const auto& [key,plume] : here)
            if (const Object* system = plume->program ? nullptr : linker.find(plume->path,"ParticleSystem"))
                plume->program = std::make_shared<Program>(decode(system,true));
    }
    size_t compared = 0;
    for (auto& entry : all) {
        const std::string& key = entry.first;
        Plume& plume = entry.second;
        if (!plume.program) continue;
        VisualSimulator sim;
        const auto command = [&](VisualAction action) {
            VisualCommand c;
            c.action = action; c.component = 1; c.program = plume.program; c.pose = plume.pose; c.dt = 1/60.f; c.lod = plume.lod;
            return c;
        };
        sim.advance({command(VisualAction::Activate)});
        double shortest = 1e9, longest = 0;
        for (int tick = 0; tick < 3600; ++tick) {
            sim.advance({command(VisualAction::Step)});
            VisualSimulator::Sample p;
            for (size_t i = 0; sim.sample(1,size_t(plume.slot),i,&p); ++i) {
                shortest = std::min<double>(shortest,p.lifetime), longest = std::max<double>(longest,p.lifetime);
                add(plume.own,p.relative,p.position.z-plume.pose.origin.z,p.size.x,p.velocity.z);
            }
        }
        std::printf("    %s: %zu samples, life %.2f to %.2f, ours %.2f to %.2f\n",key.c_str(),plume.lives,plume.shortest,plume.longest,shortest,longest);
        const std::pair<const char*,double Bin::*> rows[] = {{"height",&Bin::height},{"size",&Bin::size},{"speed",&Bin::speed}};
        for (const auto& [what,field] : rows) {
            std::printf("      %-6s",what);
            for (size_t i = 0; i < 10; ++i)
                if (plume.pc[i].n > 4 && plume.own[i].n) std::printf(" %5.0f/%-5.0f",plume.own[i].*field/plume.own[i].n,plume.pc[i].*field/plume.pc[i].n);
                else std::printf("     -     ");
            std::printf("\n");
        }
        CHECK(longest > 0);  // the PC gives birth at this level, so ours does
        CHECK(plume.shortest > shortest*.99 && plume.longest < longest*1.01);
        ++compared;
    }
    std::printf("    %zu samples of particles whose birth is on a tape, %zu of them under another level now; %zu of others left out\n",known,moved,unknown);
    CHECK(compared > 15 && known > 1500 && moved > 300);
}

// The PhysX fluid. From the speed at birth and the age, our rule gives the last step of each particle on the tape. The packages
// give the damping and the pull, so this reads those too. ME_FLUID_OFF=clock, =move and =limit must turn it red.
TEST(particle_tape_fluid_moves_as_on_the_pc) {
    const char* files = std::getenv("ME_PARTICLE_TAPES");
    const char* folder = std::getenv("ME_PARTICLE_PACKAGES");
    if (!files || !folder) {
        amrtest::skip("set ME_PARTICLE_TAPES and ME_PARTICLE_PACKAGES to compare the fluid with the PC");
        return;
    }
    // This smoke rises inside the box of an air conditioner, whose sides turn its steps. Their length is compared all the same.
    const std::string held = "PX_Smoke_SP04_VentHeliSmoke_02";
    struct Count { size_t rows = 0, steps = 0, wrong = 0; float worst = 0; };
    std::map<std::string,Count> all;
    std::istringstream list(files);
    for (std::string file; std::getline(list,file,':');) {
        const Tape tape = read(file);
        Linker linker;
        std::set<std::string> names{"Core","Engine","GameFramework","Ts","Tp","TdGame","TdSharedContent","TdSpContent"};
        names.insert(tape.levels.begin(),tape.levels.end());
        for (const auto& name : names) {
            std::string why;
            if (auto p = Package::load_file(std::string(folder)+'/'+name+".upk",&why)) linker.add_package(std::move(p));
        }
        linker.link();
        instantiate_all(linker,nullptr);
        std::map<std::string,std::shared_ptr<const Program>> programs;
        for (const auto& c : tape.calls) {
            if (c.birth || c.type.find("PhysX") == std::string::npos) continue;
            const std::string path = c.module.substr(0,c.module.rfind('.'));
            auto [found,fresh] = programs.emplace(path,nullptr);
            if (fresh)
                if (const Object* system = linker.find(path,"ParticleSystem"))
                    found->second = std::make_shared<Program>(decode(system,true));
            if (!found->second) continue;
            const auto& lods = found->second->slots.at(size_t(c.slot)).lods;
            const std::string name = path.substr(path.rfind('.')+1);
            CHECK(size_t(c.lod) < lods.size() && lods[size_t(c.lod)].fluid.has_value());
            if (size_t(c.lod) >= lods.size() || !lods[size_t(c.lod)].fluid) continue;
            const Fluid& fluid = *lods[size_t(c.lod)].fluid;
            auto& count = all[name];
            const float h = fluid_time(c.tick);
            CHECK_NEAR(h,c.dt,1e-6);
            for (const auto& r : c.rows) {
                const float inverse = at(r.before,0x1c), age = inverse > 0 ? at(r.before,0xc)/inverse : 0;
                ++count.rows;
                const int steps = int(age/h+.02f);
                if (steps < 2) continue;  // the tick of its birth
                ++count.steps;
                Vec3 place{}, speed = vec(r.before,0x30), before{};
                for (int i = 1; i < steps; ++i) {
                    before = place;
                    if (fluid_move_off) place = {place.x+speed.x*h,place.y+speed.y*h,place.z+speed.z*h};
                    else fluid.move(place,speed,h);
                }
                const Vec3 old = vec(r.before,0), now = vec(r.before,0x10);
                const auto length = [](Vec3 a, Vec3 b) { return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z); };
                const float off = name == held ? std::fabs(length(now,old)-length(place,before)) : std::max({std::fabs(now.x-old.x-(place.x-before.x)),std::fabs(now.y-old.y-(place.y-before.y)),
                                            std::fabs(now.z-old.z-(place.z-before.z))});
                count.worst = std::max(count.worst,off);
                count.wrong += off > .01f;
            }
        }
    }
    size_t compared = 0;
    for (const auto& [name,n] : all) {
        std::printf("    %-40s %4zu rows, %3zu steps compared, %3zu off, worst %.4f%s\n",name.c_str(),n.rows,n.steps,n.wrong,
                    double(n.worst),name == held ? "  (length of the step only)" : "");
        if (name == held) CHECK(n.steps > 20);
        CHECK_EQ(n.wrong,size_t(0));
        compared += n.steps;
    }
    CHECK(compared > 30);
}
