// The faces of the story figures. docs/engine/rule-face-clips.md
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

#include "core/animtree.h"
#include "core/face_anim.h"
#include "core/matinee.h"
#include "core/me_matinee.h"
#include "core/particle_source.h"
#include "me_one_map.h"
#include "test.h"

using namespace amr;

namespace {
const uint32_t kMade[] = {
#include "me_face_pc.inc"
};

using Bytes = std::vector<uint8_t>;

// What tools/pc_function_bench/face_vectors.py writes.
struct FromPc {
    Bytes data, rig, clips;
    size_t at = 4;
    explicit FromPc(Bytes bytes) : data(std::move(bytes)) {
        CHECK(!std::memcmp(data.data(), "FPC1", 4));
        for (auto* part : {&rig, &clips}) {
            const auto size = take<uint32_t>();
            part->assign(data.begin() + ptrdiff_t(at), data.begin() + ptrdiff_t(at + size));
            at += size;
        }
    }
    template<class T> T take() {
        T v{};
        if (at + sizeof v > data.size()) throw std::runtime_error("the file of the PC ends early");
        std::memcpy(&v, data.data() + at, sizeof v);
        at += sizeof v;
        return v;
    }
    BoneXform bone() {
        const auto r = take<std::array<float, 7>>();
        BoneXform x;
        x.rot = {r[0], r[1], r[2], r[3]}, x.pos = {r[4], r[5], r[6]};
        return x;
    }
};

bool same(float a, float b) { return a == b; }

void compare(FromPc pc, const char* name) {
    FaceRig rig;
    FaceClips clips;
    std::string error;
    CHECK(read_face_rig(pc.rig.data(), pc.rig.size(), rig, error));
    CHECK(read_face_clips(pc.clips.data(), pc.clips.size(), clips, error));
    if (!error.empty()) std::printf("    %s: %s\n", name, error.c_str());
    size_t weights = 0, bones = 0, bad = 0, live = 0;
    float worst = 0.f;
    const auto check = [&](float ours, float theirs) {
        if (same(ours, theirs)) return;
        ++bad;
        worst = std::max(worst, std::fabs(ours - theirs));
    };
    for (auto left = pc.take<uint32_t>(); left; --left) {
        const auto& clip = clips.clips.at(pc.take<uint32_t>());
        const float time = pc.take<float>();
        std::vector<float> value(rig.nodes.size());
        for (const auto& curve : clip.curves)
            if (const int node = rig.find(curve.node); node >= 0) value[size_t(node)] = face_curve(clip.keys.data() + curve.first, curve.count, time);
        face_graph(rig, value);
        for (const float ours : value) check(ours, pc.take<float>()), ++weights, live += ours != 0.f;
        for (const auto& bone : rig.bones) {
            auto local = pc.bone();
            const auto theirs = pc.bone();
            face_move(rig, bone, value).apply(local);
            const float a[] = {local.rot.x, local.rot.y, local.rot.z, local.rot.w, local.pos.x, local.pos.y, local.pos.z};
            const float b[] = {theirs.rot.x, theirs.rot.y, theirs.rot.z, theirs.rot.w, theirs.pos.x, theirs.pos.y, theirs.pos.z};
            for (int i = 0; i < 7; ++i) check(a[i], b[i]);
            ++bones;
        }
    }
    std::printf("    COUNT %s: %zu weights (%zu not zero), %zu bones, %zu numbers differ, worst %g\n", name, weights, live, bones, bad, double(worst));
    CHECK(weights && bones && live);
    CHECK_EQ(bad, size_t(0));
}

FromPc made() {
    const auto* first = reinterpret_cast<const uint8_t*>(kMade);
    return FromPc(Bytes(first, first + sizeof kMade));
}

bool speaks(Object* cue, std::set<Object*>& seen) {
    const std::function<bool(Object*)> wave = [&](Object* node) {
        if (!node || !seen.insert(node).second) return false;
        if (apt::is_a(node, "SoundNodeWave")) return true;
        const auto parts = apt::property(node, "ChildNodes");
        for (int i = 0; i < parts.array().num; ++i) if (wave(parts.element(i).object())) return true;
        return false;
    };
    return wave(apt::property(cue, "FirstNode").object());
}
}  // namespace

TEST(me_face_gives_the_numbers_of_the_pc) { compare(made(), "a face made up"); }

TEST(me_face_of_the_game_gives_the_numbers_of_the_pc) {
    const char* folder = std::getenv("ME_FACE_PC");
    if (!folder) { amrtest::skip("requires ME_FACE_PC, a folder of tools/pc_function_bench/face_vectors.py"); return; }
    if (!std::filesystem::is_directory(folder)) {
        std::printf("    ME_FACE_PC is no folder: %s\n", folder);
        CHECK(false);
        return;
    }
    size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        std::ifstream in(entry.path(), std::ios::binary);
        Bytes bytes(std::istreambuf_iterator<char>(in), {});
        if (bytes.size() < 4 || std::memcmp(bytes.data(), "FPC1", 4)) {
            std::printf("    not a file of face_vectors.py: %s\n", entry.path().string().c_str());
            CHECK(false);
            continue;
        }
        compare(FromPc(std::move(bytes)), entry.path().filename().string().c_str());
        ++files;
    }
    CHECK(files);
}

// Nothing of a file is believed: not its length, not its counts, not what a node or a link says to be.
TEST(me_face_reader_refuses_what_it_does_not_know) {
    const auto pc = made();
    FaceRig rig;
    FaceClips clips;
    std::string error;
    size_t taken = 0;
    for (size_t n = 0; n < pc.rig.size(); ++n) taken += read_face_rig(Bytes(pc.rig.begin(), pc.rig.begin() + ptrdiff_t(n)).data(), n, rig, error);
    for (size_t n = 0; n < pc.clips.size(); ++n) taken += read_face_clips(Bytes(pc.clips.begin(), pc.clips.begin() + ptrdiff_t(n)).data(), n, clips, error);
    CHECK_EQ(taken, size_t(0));
    // Every byte in turn with all its bits set. Whatever is taken must be safe to play.
    for (size_t at = 0; at < pc.rig.size(); ++at) {
        auto bytes = pc.rig;
        bytes[at] = 0xff;
        if (!read_face_rig(bytes.data(), bytes.size(), rig, error)) continue;
        bool ordered = true;  // a node reads only what is already known
        for (size_t i = 0; i < rig.nodes.size(); ++i)
            for (uint32_t k = 0; k < rig.nodes[i].count; ++k) ordered = ordered && rig.links[rig.nodes[i].first + k].node < i;
        CHECK(ordered);
        if (!ordered) continue;
        std::vector<float> value(rig.nodes.size(), .5f);
        face_graph(rig, value);
        for (const auto& bone : rig.bones) face_move(rig, bone, value);
        ++taken;
    }
    CHECK(taken > 0 && taken < pc.rig.size());
    auto old = pc.rig;
    old[4] = 0;
    CHECK(!read_face_rig(old.data(), old.size(), rig, error));
    CHECK(error.find("version") != std::string::npos);
}

TEST(me_face_clock_starts_with_the_first_tick_and_ends_with_the_last_key) {
    FaceClip clip;
    clip.start = -.5f, clip.end = 1.f;
    FaceClock clock;
    clock.play(&clip);
    CHECK_EQ(clock.tick(100.), -.5f);  // a clip may begin before zero
    CHECK_EQ(clock.tick(100.75), .25f);
    CHECK(clock.clip() == &clip);
    CHECK_EQ(clock.tick(101.5), 1.f);  // the last place shows once
    CHECK(!clock.clip());
    clip.start = .25f;
    clock.play(&clip);
    CHECK_EQ(clock.tick(7.), 0.f);  // and one that begins later waits
    CHECK_EQ(clock.tick(7.5), .5f);
}

// Each track and each action of the game that moves a face, in its own level.
TEST(me_face_tracks_of_the_game_move_and_let_go) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *maps = std::getenv("ME_FACE_MAPS");
    if (!data || !plain) { amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN"); return; }
    std::istringstream list(maps ? maps : "Escape_Off_CS,Escape_Plaza_Spt,Stormdrain_boss_Spt,Cranes_Off_Ropeburn_CS,Subway_Roof_Spt,Scraper_Lobby_Spt,Scraper_Heli_Spt,Tutorial_p");
    int tracks = 0, alone = 0, played = 0, silent = 0, loud = 0;
    for (std::string name; std::getline(list, name, ',');) {
        Map map(name, data, plain);
        auto& w = *map.world;
        auto& lk = map.rt.linker;
        auto& faces = animtree_faces(lk);
        const auto of = [&](const char* type) {
            std::vector<Object*> out;
            for (auto* o : lk.objects())
                if (o && o->props && o->package && o->package->name() == name && apt::is_a(o, type) && !(o->flags & RF_ClassDefaultObject)) out.push_back(o);
            return out;
        };
        std::set<Object*> seen;
        for (auto* set : of("FaceFXAnimSet")) {
            const auto cues = apt::property(set, "ReferencedSoundCues");
            for (int i = 0; i < cues.array().num; ++i) if (auto* cue = cues.element(i).object()) ++(speaks(cue, seen) ? loud : silent);
        }
        MeMatineeCast cast;
        std::string error;
        const bool staged = cast.prepare_level(w, name, error);
        if (!staged) std::printf("    %s: no figures: %s\n", name.c_str(), error.c_str());
        auto* m = w.kismet()->matinee();
        for (auto* track : of("InterpTrackFaceFX")) {
            auto* scene = track->outer->outer;
            Object* op = nullptr;
            for (auto* action : of("SeqAct_Interp")) {
                const auto links = apt::property(action, "VariableLinks");
                for (int i = 0; i < links.array().num; ++i) {
                    const auto to = links.element(i).field("LinkedVariables");
                    for (int k = 0; k < to.array().num; ++k) if (to.element(k).object() == scene) op = action;
                }
            }
            const auto group = NameTable::lower(names().str(apt::property(track->outer, "GroupName").as<Name>(PropKind::Name)));
            const auto groups = op ? me_group_actors(op) : decltype(me_group_actors(op)){};
            const auto who = groups.find(group);
            if (who == groups.end() || who->second.empty()) { std::printf("    %s %s: nobody in %s\n", name.c_str(), track->path().c_str(), group.c_str()); continue; }
            ++tracks;
            auto* component = w.get_object(who->second.front(), "SkeletalMeshComponent");
            const auto key = apt::property(track, "FaceFXSeqs").element(0);
            const float start = key.field("StartTime").as<float>(PropKind::Float);
            const auto* figure = cast.find(component);
            // An action can start a clip on a figure that no scene has posed yet. Nothing then lays the body under the face anew.
            const auto text = [&](const char* field) { return str_get(key.field(field).as<ScriptArray>(PropKind::Str)); };
            const auto sets = apt::property(track, "FaceFXAnimSets");
            if (figure && sets.array().num && faces.play(component, sets.element(0).object(), text("FaceFXSeqName"), text("FaceFXGroupName"))) {
                faces.stop(component);
                cast.update(w);
                const auto rest = figure->local_pose();
                CHECK(faces.play(component, nullptr, text("FaceFXSeqName"), text("FaceFXGroupName")));
                for (int i = 0; i < 60; ++i) { cast.update(w); w.add_audio_time(1.f / 30.f); }
                CHECK(std::memcmp(figure->local_pose().data(), rest.data(), rest.size() * sizeof rest[0]) != 0);
                faces.stop(component);
                cast.update(w);
                CHECK(!std::memcmp(figure->local_pose().data(), rest.data(), rest.size() * sizeof rest[0]));
                ++alone;
            }
            const auto stop = [&] { m->halt(op); m->update(op, 1.f / 30.f); };
            m->activate(op, 0);
            m->set_position(op, start + .5f, true);
            CHECK(!faces.playing(component));  // a jump starts nothing
            m->set_position(op, 0.f, true);
            if (start > .01f) {
                m->set_position(op, start * .5f, false);
                CHECK(!faces.playing(component));
            }
            // The body alone at this place. The face must leave exactly this behind.
            std::vector<BoneXform> body;
            m->set_position(op, start + .01f, true);
            if (figure) { cast.update(w); body = figure->local_pose(); }
            m->set_position(op, 0.f, true);
            m->set_position(op, start + .01f, false);
            const auto* mesh = animtree_cached_mesh(lk, me_cast_mesh(component));
            const bool plays = faces.playing(component);
            played += plays;
            int frames = 0;
            float turned = 0.f, moved = 0.f;
            if (figure) mesh = &figure->mesh();
            if (!plays || !mesh) { stop(); std::printf("    %s %s: plays %d, mesh %d\n", name.c_str(), track->path().c_str(), plays, mesh != nullptr); continue; }
            // The face of the archive and the skeleton of the mesh must rest in the same pose, else the Y axis is wrong.
            const auto* rig = faces.rig_of(apt::property(me_cast_mesh(component), "FaceFXAsset").object());
            float apart = 0.f;
            int found = 0;
            for (const auto& bone : rig->bones)
                for (const auto& other : mesh->bones) {
                    if (NameTable::lower(other.name) != NameTable::lower(bone.name)) continue;
                    ++found;
                    const auto& q = other.ref.rot;
                    const float dot = std::fabs(q.x * bone.rest[1] - q.y * bone.rest[2] + q.z * bone.rest[3] + q.w * bone.rest[0]);
                    apart = std::max({apart, 1.f - dot, std::fabs(other.ref.pos.x - bone.place.x), std::fabs(other.ref.pos.y + bone.place.y), std::fabs(other.ref.pos.z - bone.place.z)});
                }
            for (; frames < 20000; ++frames) {
                const auto* moves = faces.moves(w, component, *mesh);
                if (!moves) break;
                for (const auto& move : *moves) {
                    turned = std::max(turned, 1.f - std::fabs(move.turn.w));
                    moved = std::max({moved, std::fabs(move.shift.x), std::fabs(move.shift.y), std::fabs(move.shift.z)});
                }
                if (figure) cast.update(w);
                w.add_audio_time(1.f / 30.f);
            }
            if (figure) {
                cast.update(w);
                const auto& after = figure->local_pose();
                CHECK(after.size() == body.size() && !std::memcmp(after.data(), body.data(), body.size() * sizeof body[0]));
            }
            std::printf("    COUNT %s %s: %d frames of 1/30 s, %d of %zu bones, rest apart %g, turned %g, moved %g, figure %d\n", name.c_str(),
                        track->path().c_str(), frames, found, rig->bones.size(), double(apart), double(turned), double(moved), figure != nullptr);
            CHECK(frames > 5 && frames < 20000);
            CHECK(found > 20 && apart < .02f);
            CHECK(turned > 1e-4f || moved > .05f);
            CHECK(!faces.playing(component));
            m->set_position(op, 0.f, true);
            stop();
            m->activate(op, 0);
            m->set_position(op, start + .01f, false);
            CHECK(faces.playing(component));
            stop();
            CHECK(!faces.playing(component));  // the end of the scene ends the face
            m->set_position(op, 0.f, true);
            m->activate(op, 0);
            m->set_position(op, start + .01f, false);
            CHECK(faces.playing(component));
            m->clean_up(op);
            CHECK(!faces.playing(component));  // so does the end of its level
        }
    }
    std::printf("    COUNT tracks %d, with a clip %d; cues that are silent %d, with a voice %d\n", tracks, played, silent, loud);
    CHECK(played > 0 && alone > 0);
    if (!maps) CHECK_EQ(played, 9);
    CHECK_EQ(loud, 0);  // the voices come from other actions of the scenes. A cue with a voice would have to be played.
}

// The switch keeps the memory and the time of the faces too, not only their movement.
TEST(me_face_switched_off_reads_nothing) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) { amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN"); return; }
    struct Still { bool before; ~Still() { faces_still = before; } } back{faces_still};
    for (const bool still : {true, false}) {
        faces_still = still;
        Map map("Escape_Plaza_Spt", data, plain);
        auto& lk = map.rt.linker;
        auto& faces = animtree_faces(lk);
        const std::vector<Object*> all(lk.objects().begin(), lk.objects().end());
        Object *asset = nullptr, *set = nullptr;
        for (auto* o : all) {
            if (!o || !o->props || (o->flags & RF_ClassDefaultObject)) continue;
            if (apt::is_a(o, "FaceFXAsset")) asset = o;
            if (apt::is_a(o, "FaceFXAnimSet")) set = o;
        }
        CHECK(asset && set);
        faces.keep(lk, all);
        faces.mount(asset, set);
        auto* m = map.world->kismet()->matinee();
        for (auto* o : all) if (o && o->props && !(o->flags & RF_ClassDefaultObject) && apt::is_a(o, "SeqAct_Interp")) m->activate(o, 0);
        std::printf("    COUNT still %d: %d assets and sets kept\n", still, int(faces.kept()));
        CHECK_EQ(faces.kept() == 0, still);
    }
}

// A face on a body with an animation tree: the script handler of the action starts it, and only the bones of the face
// differ from a game without it. The mesh of Faith borrows the face of the sparring partner, who comes much later.
TEST(me_face_lies_over_the_pose_of_a_tree) {
    const char *data = std::getenv("ME_SIM_PERF_PACK"), *alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) { amrtest::skip("ME_SIM_PERF_PACK/ALC unset"); return; }
    struct Run { std::vector<BoneXform> bones; std::vector<FaceMove> moves; bool playing = false, stopped = false; };
    std::vector<int> parents;
    std::vector<std::string> bone_names;
    const auto run = [&](bool speaks, bool whole) {
        Run out;
        const bool before = std::exchange(pose_chain_slow, whole);
        core_natives_seed(1);  // the idle of the body draws from a sequence that a new game does not start again
        MeRuntime runtime;
        CHECK(runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld));
        MeWorld session(runtime);
        std::string error;
        if (!session.prepare(alc, error)) throw std::runtime_error(error);
        const auto game = session.start();
        if (!game.error.empty() || !game.pawn) throw std::runtime_error("start failed " + game.error);
        auto& w = session.world;
        auto& faces = animtree_faces(runtime.linker);
        Object *asset = nullptr, *action = nullptr;
        for (auto* o : runtime.linker.objects()) {
            if (!o || !o->props || (o->flags & RF_ClassDefaultObject)) continue;
            if (apt::is_a(o, "FaceFXAsset") && faces.rig_of(o) && !asset) asset = o;
            if (apt::is_a(o, "SeqAct_PlayFaceFXAnim") && str_get(apt::property(o, "FaceFXAnimName").as<ScriptArray>(PropKind::Str)) == "A_VO_Combat_C4_2_Celeste_ffx") action = o;
        }
        CHECK(asset && action);
        auto* component = w.get_object(game.pawn, "Mesh3p");
        w.set_object(me_cast_mesh(component), "FaceFXAsset", asset);
        PadSample pad;
        pad.dt = 1.f / 30;
        const auto tick = [&] { session.tick_pad(pad); };
        for (int i = 0; i < 30; ++i) tick();
        if (speaks) {
            const float at = w.audio_time();
            tick();
            const float went = w.audio_time() - at;
            if (std::fabs(went - pad.dt) >= 1e-4f) std::printf("    a tick of %g s moved the audio time by %g from %g, dilation %g\n", double(pad.dt), double(went), double(at), double(w.get_float(w.world_info(), "TimeDilation")));
            CHECK(std::fabs(went - pad.dt) < 1e-4f && at < 10.f);
            w.event_parms(game.pawn, "OnPlayFaceFXAnim", [&](Function* fn, uint8_t* args) {
                std::memcpy(args + fn->own_props.front()->offset, &action, sizeof action);
            });
        } else tick();
        for (int i = 0; i < 20; ++i) tick();
        out.playing = faces.playing(component);
        auto* tree = animtree_runtime(w, component);
        if (!tree || !tree->component_bones(&out.bones)) throw std::runtime_error("no pose");
        const auto& mesh = *animtree_cached_mesh(runtime.linker, me_cast_mesh(component));
        parents.clear();
        bone_names.clear();
        for (const auto& bone : mesh.bones) { parents.push_back(bone.parent); bone_names.push_back(bone.name); }
        if (const auto* moves = faces.moves(w, component, mesh)) out.moves = *moves;
        faces.stop(component);
        out.stopped = !faces.playing(component) && !faces.moves(w, component, mesh);
        pose_chain_slow = before;
        return out;
    };
    const auto local = [&](const std::vector<BoneXform>& bones, size_t b) {
        const auto& up = bones[size_t(parents[b])];
        const Quat back{-up.rot.x, -up.rot.y, -up.rot.z, up.rot.w};
        BoneXform x;
        x.rot = quat_mul(back, bones[b].rot);
        x.pos = quat_rotate(back, {bones[b].pos.x - up.pos.x, bones[b].pos.y - up.pos.y, bones[b].pos.z - up.pos.z});
        return x;
    };
    const auto far = [](const BoneXform& a, const BoneXform& c) {
        const float turn = 1.f - std::fabs(a.rot.x * c.rot.x + a.rot.y * c.rot.y + a.rot.z * c.rot.z + a.rot.w * c.rot.w);
        return std::max({turn * 10.f, std::fabs(a.pos.x - c.pos.x), std::fabs(a.pos.y - c.pos.y), std::fabs(a.pos.z - c.pos.z)});
    };
    // How many bones do not stand where the pose without a face and the face alone put them.
    const auto wrong = [&](bool whole) {
        const auto still = run(false, whole), said = run(true, whole);
        CHECK(!still.playing && said.playing && said.stopped);
        CHECK(said.moves.size() > 5 && said.bones.size() == still.bones.size());
        std::vector<uint8_t> face(said.bones.size());
        for (const auto& move : said.moves) face.at(move.bone) = 1;
        int moved = 0, off = 0, others = 0;
        float worst = 0.f;
        std::string name;
        for (size_t b = 1; b < said.bones.size(); ++b) {
            const bool under = parents[b] >= 0 && face[size_t(parents[b])] == 2;
            if (!face[b]) {
                if (under) face[b] = 2;
                else others += std::memcmp(&said.bones[b], &still.bones[b], sizeof(BoneXform)) != 0;
                continue;
            }
            face[b] = 2;
            const auto have = local(said.bones, b), was = local(still.bones, b);
            auto want = was;
            for (const auto& move : said.moves) if (move.bone == b) move.apply(want);
            moved += far(have, was) > .001f;
            if (far(have, want) > .002f) { ++off; name += " " + bone_names[b]; }
            worst = std::max(worst, far(have, want));
        }
        std::printf("    COUNT %s: %d of %d bones moved, %d off (worst %g)%s, %d others changed\n", whole ? "whole pose" : "plan", moved, int(said.moves.size()), off, double(worst), name.c_str(), others);
        CHECK(moved > 3);
        CHECK_EQ(others, 0);
        return off;
    };
    CHECK_EQ(wrong(false), 0);
    CHECK_EQ(wrong(true), 0);
}

// A control that moves a bone in its own space moves it along the axes that the face has turned.
TEST(me_face_comes_before_the_controls) {
    SkelMesh mesh;
    mesh.bones.resize(3);
    for (int b = 0; b < 3; ++b) mesh.bones[size_t(b)].parent = b - 1;
    PosePlan plan;
    plan.mesh = plan.reference = &mesh;
    plan.poses = 1;
    plan.steps.push_back({PosePlan::Do::Rest});
    plan.steps.back().weight = 1.f;
    plan.face = {{1, quat_from_rot({0, 16384, 0}), {0, 0, 1}}, {2, {0, 0, 0, 1}, {5, 0, 0}}};
    plan.shifts = {{1, {10, 0, 0}, true, 1.f}};
    PoseWork work;
    std::vector<BoneXform> out(3);
    evaluate_pose(plan, BoneSet::first(3), work, out.data());
    BoneXform want;
    plan.face[0].apply(want);
    const auto way = quat_rotate(want.rot, {10, 0, 0});
    CHECK(std::fabs(way.y) > 9.9f);
    CHECK_NEAR(out[1].pos.x, way.x, 1e-4f);
    CHECK_NEAR(out[1].pos.y, way.y, 1e-4f);
    CHECK_NEAR(out[1].pos.z, 1.f, 1e-4f);
    CHECK_NEAR(out[2].pos.x, 5.f, 1e-6f);
    // A bone asked alone leaves the others.
    BoneSet one;
    one.set(2);
    std::vector<BoneXform> alone(3);
    evaluate_pose(plan, one, work, alone.data());
    CHECK(alone[1].pos.y == 0.f && alone[2].pos.x == out[2].pos.x);
}
