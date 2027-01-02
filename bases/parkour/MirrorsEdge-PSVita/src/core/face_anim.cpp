#include "face_anim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "anim.h"
#include "detmath.h"
#include "me_matinee.h"
#include "particle_source.h"
#include "world.h"

namespace amr {
bool faces_still = std::getenv("ME_FACES_STILL") != nullptr;

namespace {
constexpr float kSmall = 1.1920929e-7f;

// Every read is checked. After the first one past the end all numbers are zero and `ok` stays false.
class Bytes {
public:
    Bytes(const uint8_t* data, size_t size) : at_(data), end_(data + size) {}
    bool ok = true;
    template<class T> T take() {
        T value{};
        if (!has(sizeof value)) return value;
        std::memcpy(&value, at_, sizeof value);
        at_ += sizeof value;
        return value;
    }
    uint32_t word() { return take<uint32_t>(); }
    float number() { return take<float>(); }
    Vec3 vector() { Vec3 v; v.x = number(), v.y = number(), v.z = number(); return v; }
    void numbers(float (&out)[4]) { for (float& v : out) v = number(); }
    // A count of things that take at least `least` bytes each.
    uint32_t count(size_t least) {
        const uint32_t n = word();
        if (n > size_t(end_ - at_) / least) ok = false;
        return ok ? n : 0;
    }
    std::string text() {
        const uint32_t n = count(1);
        std::string s(reinterpret_cast<const char*>(at_), n);
        at_ += n;
        return s;
    }
    void skip(size_t n) { if (has(n)) at_ += n; }

private:
    bool has(size_t n) { return ok = ok && n <= size_t(end_ - at_); }
    const uint8_t *at_, *end_;
};

// The head of both kinds: versions, classes, then the names that everything after it points to.
bool read_names(Bytes& in, std::vector<std::string>& names, std::string& error) {
    char mark[4];
    for (char& c : mark) c = in.take<char>();
    if (std::memcmp(mark, "FACE", 4)) return error = "no FaceFX archive", false;
    const uint32_t version = in.word();
    if (version != 1710) return error = "FaceFX archive of version " + std::to_string(version), false;
    in.text(), in.text();
    in.skip(6);
    for (uint32_t n = in.count(14); n && in.ok; --n) in.skip(8), in.text(), in.skip(2);
    names.resize(in.count(4));
    for (auto& name : names) name = in.text();
    return in.ok || (error = "FaceFX archive ends early", false);
}
}  // namespace

int FaceRig::find(const std::string& node) const {
    for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].name == node) return int(i);
    return -1;
}

const FaceClip* FaceClips::find(const std::string& name) const {
    for (const auto& clip : clips) if (clip.name == name) return &clip;
    return nullptr;
}

bool read_face_rig(const uint8_t* data, size_t size, FaceRig& out, std::string& error) {
    Bytes in(data, size);
    std::vector<std::string> names;
    if (!read_names(in, names, error)) return false;
    const auto named = [&](uint32_t i) { return i < names.size() ? names[i] : (in.ok = false, std::string()); };
    in.skip(8);
    out = {};
    out.bones.resize(in.count(72));
    for (auto& bone : out.bones) {
        bone.name = named(in.word());
        bone.place = in.vector();
        in.numbers(bone.rest);
        in.skip(12);  // scale, not used
        in.numbers(bone.undo);
        in.skip(8);   // the bone of the skeleton, bound at play, and a weight that the pose does not read
        bone.first = uint32_t(out.poses.size());
        bone.count = in.count(48);
        for (uint32_t i = 0; i < bone.count; ++i) {
            FaceRig::Pose pose;
            pose.node = uint16_t(in.word());
            in.skip(4);
            pose.shift = in.vector();
            in.numbers(pose.turn);
            in.skip(12);
            out.poses.push_back(pose);
        }
    }
    out.nodes.resize(in.count(36));
    for (size_t at = 0; at < out.nodes.size() && in.ok; ++at) {
        auto& node = out.nodes[at];
        const uint32_t type = in.word();
        node.name = named(in.word());
        node.least = in.number(), in.number();
        node.most = in.number(), in.number();
        const uint32_t operation = in.word();
        node.first = uint32_t(out.links.size());
        node.count = in.count(12);
        if (in.ok && ((type != 0 && type != 4) || operation > 1))
            return error = "face node " + node.name + " of type " + std::to_string(type) + ", operation " + std::to_string(operation), false;
        node.product = operation == 1;
        for (uint32_t i = 0; i < node.count; ++i) {
            FaceRig::Link link;
            const uint32_t from = in.word(), function = in.word(), numbers = in.count(4);
            if (!in.ok) break;
            if (from >= at || !((function == 1 && numbers == 2) || (function == 5 && !numbers)))
                return error = "face node " + node.name + " has a link of function " + std::to_string(function), false;
            link.node = uint16_t(from);
            link.negative = function == 5;
            if (numbers) link.scale = in.number(), link.offset = in.number();
            out.links.push_back(link);
        }
        if (in.word() && in.ok) return error = "face node " + node.name + " has properties", false;
    }
    if (!in.ok) return error = "face asset ends early", false;
    for (const auto& pose : out.poses)
        if (pose.node >= out.nodes.size()) return error = "face pose without a node", false;
    return true;
}

bool read_face_clips(const uint8_t* data, size_t size, FaceClips& out, std::string& error) {
    Bytes in(data, size);
    std::vector<std::string> names;
    if (!read_names(in, names, error)) return false;
    const auto named = [&](uint32_t i) { return i < names.size() ? names[i] : (in.ok = false, std::string()); };
    in.skip(12);
    out = {};
    out.group = named(in.word());
    out.clips.resize(in.count(40));
    for (auto& clip : out.clips) {
        clip.name = named(in.word());
        clip.curves.resize(in.count(8));
        for (auto& curve : clip.curves) {
            curve.node = named(in.word());
            if (in.word() && in.ok) return error = "face curve that is no Hermite curve", false;
        }
        clip.keys.resize(in.count(sizeof(FaceKey)));
        for (auto& key : clip.keys) key = in.take<FaceKey>();
        if (in.word() != clip.curves.size()) in.ok = false;
        uint32_t first = 0;
        clip.start = 3.4028235e38f, clip.end = 1.1754944e-38f;
        for (auto& curve : clip.curves) {
            curve.first = first, curve.count = in.word();
            if (!in.ok || curve.count > clip.keys.size() - first) return error = "face curve without its keys", false;
            first += curve.count;
            const auto* keys = clip.keys.data() + curve.first;
            for (uint32_t i = 1; i < curve.count; ++i)
                if (!(keys[i - 1].time <= keys[i].time)) return error = "face keys out of order in " + clip.name, false;
            // 0x013a8c60. A curve without keys counts as a place at zero.
            clip.start = std::min(clip.start, curve.count ? keys[0].time : 0.f);
            clip.end = std::max(clip.end, curve.count ? keys[curve.count - 1].time : 0.f);
        }
        if (clip.curves.empty()) clip.start = 0.f, clip.end = 1.f;
        in.skip(8);  // blend times, which nothing reads at play
        in.skip(size_t(in.count(8)) * 8);
        in.text(), in.text();
        clip.sound = int(in.word());
    }
    return in.ok || (error = "face clips end early", false);
}

float face_curve(const FaceKey* keys, size_t count, float time) {
    if (!count) return 0.f;
    if (count == 1 || !(keys[0].time < time)) return keys[0].value;
    if (keys[count - 1].time <= time) return keys[count - 1].value;
    const auto* next = std::upper_bound(keys, keys + count, time, [](float t, const FaceKey& key) { return t < key.time; });
    const auto &a = next[-1], &b = *next;
    const float span = b.time - a.time;
    const float s = float((double(time) - a.time) / span);
    const float out = a.out * span, in = b.in * span;
    const double v = a.value, w = b.value;
    return float((((2. * v - 2. * w + out + in) * s + (3. * w - 3. * v - 2. * out - in)) * s + out) * s + v);
}

void face_graph(const FaceRig& rig, std::vector<float>& value) {
    for (size_t i = 0; i < rig.nodes.size(); ++i) {
        const auto& node = rig.nodes[i];
        float sum = node.product && node.count ? 1.f : 0.f;
        for (uint32_t k = 0; k < node.count; ++k) {
            const auto& link = rig.links[node.first + k];
            const float from = value[link.node];
            const float part = link.negative ? -from : float(double(from) * link.scale + link.offset);
            sum = node.product ? sum * part : sum + part;
        }
        sum = value[i] + sum;
        if (node.most < sum) sum = node.most;
        if (node.least > sum) sum = node.least;
        value[i] = sum;
    }
}

// The order of the sums is that of the PC, so the numbers are the same to the last bit.
FaceMove face_move(const FaceRig& rig, const FaceRig::Bone& bone, const std::vector<float>& weight) {
    Vec3 place = bone.place;
    float all[4], rest[4];  // w, x, y, z
    std::copy(bone.rest, bone.rest + 4, all);
    std::copy(bone.rest, bone.rest + 4, rest);
    const float* u = bone.undo;
    for (uint32_t i = 0; i < bone.count; ++i) {
        const auto& pose = rig.poses[bone.first + i];
        const float w = weight[pose.node];
        if (w < kSmall && w > -kSmall) continue;
        const float* e = pose.turn;
        place = {place.x + pose.shift.x * w, place.y + pose.shift.y * w, place.z + pose.shift.z * w};
        const auto square = [](float v) { return v * v; };
        const float apart = ((square(rest[0] - e[0]) + square(rest[3] - e[3])) + square(rest[2] - e[2])) + square(rest[1] - e[1]);
        const float across = ((square(rest[0] + e[0]) + square(rest[3] + e[3])) + square(rest[2] + e[2])) + square(rest[1] + e[1]);
        if (apart > across) for (float& v : rest) v = -v;  // it stays so for the poses after this one
        const float dot = ((e[3] * rest[3] + e[2] * rest[2]) + e[1] * rest[1]) + rest[0] * e[0];
        float q[4];
        if (dot > .55f) {
            const float left = 1.f - w;
            for (int k = 0; k < 4; ++k) q[k] = e[k] * w + rest[k] * left;
        } else {
            const double angle = detmath::atan2(detmath::sqrt(1. - double(dot) * dot), double(dot));
            const double part = 1. / detmath::sin_double(angle);
            const double a = detmath::sin_double((1. - w) * angle) * part, b = detmath::sin_double(w * angle) * part;
            for (int k = 0; k < 4; ++k) q[k] = float(e[k] * b + rest[k] * a);
        }
        const float dw = ((q[0] * u[0] - q[1] * u[1]) - q[2] * u[2]) - q[3] * u[3];
        const float dx = ((q[3] * u[2] + q[1] * u[0]) + q[0] * u[1]) - q[2] * u[3];
        const float dy = ((q[2] * u[0] - q[3] * u[1]) + q[1] * u[3]) + q[0] * u[2];
        const float dz = ((q[2] * u[1] + q[3] * u[0]) - q[1] * u[2]) + q[0] * u[3];
        const float aw = all[0], ax = all[1], ay = all[2], az = all[3];
        all[0] = ((dw * aw - dx * ax) - dy * ay) - dz * az;
        all[1] = ((dx * aw + dw * ax) + dz * ay) - dy * az;
        all[2] = ((dy * aw - dz * ax) + dw * ay) + dx * az;
        all[3] = ((dy * ax + dz * aw) - dx * ay) + dw * az;
    }
    const float square = ((all[1] * all[1] + all[2] * all[2]) + all[3] * all[3]) + all[0] * all[0];
    if (!(square - 1.f < kSmall && square - 1.f > -kSmall)) {
        const float length = detmath::sqrt(square);
        if (length < kSmall) all[0] = 1.f, all[1] = all[2] = all[3] = 0.f;
        else for (float& v : all) v = 1.f / length * v;
    }
    // The archive has the Y axis the other way.
    const Quat now{all[1], -all[2], all[3], all[0]};
    const Quat back{-bone.rest[1], bone.rest[2], -bone.rest[3], bone.rest[0]};
    FaceMove move;
    move.turn = pc_multiply(now, back);
    move.shift = {place.x - bone.place.x, -place.y - -bone.place.y, place.z - bone.place.z};
    return move;
}

float FaceClock::tick(double now) {
    if (!started_) {
        started_ = true;
        start_ = now;
        lead_ = clip_->start < 0.f ? -clip_->start : 0.f;
    }
    const float at = float(now - start_) - lead_;
    if (clip_->end <= at) stop();
    return at;
}

// ---------------------------------------------------------------------------------------------------------------------

namespace {
// The array of bytes after the properties of the asset.
template<class T, class Read>
bool read_asset(Object* asset, T& out, std::string& error, Read read) {
    CookedBody body;
    if (!asset->package || asset->export_index < 0 || asset->package->released())
        return error = "its package is closed", false;
    if (!read_cooked_body(*asset->package, size_t(asset->export_index), &body)) return error = body.error, false;
    uint32_t size = 0;
    if (body.size - body.tail < sizeof size) return error = "no archive", false;
    std::memcpy(&size, body.data + body.tail, sizeof size);
    if (size > body.size - body.tail - sizeof size) return error = "the archive ends early", false;
    return read(body.data + body.tail + sizeof size, size, out, error);
}

Object* face_asset(Object* component, Object** mesh) {
    *mesh = me_cast_mesh(component);
    return *mesh ? apt::property(*mesh, "FaceFXAsset").object() : nullptr;
}
}  // namespace

MeFaces::Rig* MeFaces::rig(Object* asset) {
    if (!asset) return nullptr;
    auto [it, fresh] = rigs_.try_emplace(asset);
    if (fresh) {
        auto read = std::make_shared<FaceRig>();
        if (read_asset(asset, *read, it->second.error, read_face_rig)) it->second.rig = std::move(read);
    }
    return it->second.rig ? &it->second : nullptr;
}

const FaceRig* MeFaces::rig_of(Object* asset, std::string* error) {
    const auto* held = rig(asset);
    if (!held && asset && error) *error = rigs_[asset].error;
    return held ? held->rig.get() : nullptr;
}

std::shared_ptr<const FaceClips> MeFaces::clips(Object* set) {
    if (!set) return nullptr;
    auto [it, fresh] = sets_.try_emplace(set);
    if (fresh) {
        auto read = std::make_shared<FaceClips>();
        std::string error;
        if (read_asset(set, *read, error, read_face_clips)) it->second = std::move(read);
        else std::fprintf(stderr, "face: %s: %s\n", set->path().c_str(), error.c_str());
    }
    return it->second;
}

void MeFaces::keep(Linker& linker, const std::vector<Object*>& exports) {
    size_t cursor = 0;
    keep(linker, exports, cursor, [](const char*) { return false; });
}

bool MeFaces::keep(Linker& linker, const std::vector<Object*>& exports, size_t& cursor,
                   const std::function<bool(const char*)>& expired) {
    if (faces_still) return true;
    const auto *asset = linker.find_class("Engine.FaceFXAsset"), *set = linker.find_class("Engine.FaceFXAnimSet");
    if (!asset || !set) return true;
    while (cursor < exports.size()) {
        auto* o = exports[cursor++];
        if (!o || !o->cls || !o->props || o->kind != ObjKind::Object || (o->flags & RF_ClassDefaultObject)) continue;
        if (o->is_a(asset)) rig(o);
        else if (o->is_a(set)) clips(o);
        else continue;
        if (expired("faces")) return false;
    }
    return true;
}

// UFaceFXAsset::MountFaceFXAnimSet 0x00da6520. A second set with the same name of its group is not taken.
void MeFaces::mount(Object* asset, Object* set) {
    if (faces_still) return;
    auto* face = rig(asset);
    auto held = face ? clips(set) : nullptr;
    if (!held) return;
    for (const auto& other : face->mounted) if (other->group == held->group) return;
    face->mounted.push_back(std::move(held));
}

bool MeFaces::play(Object* component, Object* set, const std::string& clip, const std::string& group) {
    if (faces_still) return false;
    Object* mesh = nullptr;
    auto* asset = face_asset(component, &mesh);
    if (set) mount(asset, set);
    auto* held = rig(asset);
    if (!held) {
        if (asset) std::fprintf(stderr, "face: %s does not move: %s\n", asset->path().c_str(), rigs_[asset].error.c_str());
        return false;
    }
    for (const auto& clips : held->mounted) {
        if (clips->group != group) continue;
        const auto* found = clips->find(clip);
        if (!found) break;
        auto& face = faces_[component] = {};
        face.owner = component->outer;
        face.mesh = mesh;
        face.rig = held->rig;
        face.clips = clips;
        face.clock.play(found);
        for (const auto& curve : found->curves) face.nodes.push_back(face.rig->find(curve.node));
        return true;
    }
    stop(component);
    return false;
}

bool MeFaces::playing(Object* component) const {
    const auto it = faces_.find(component);
    return it != faces_.end() && it->second.clock.clip() && it->second.mesh == me_cast_mesh(component);
}

const std::vector<FaceMove>* MeFaces::moves(World& world, Object* component, const SkelMesh& mesh) {
    if (faces_.empty()) return nullptr;
    const auto it = faces_.find(component);
    if (it == faces_.end()) return nullptr;
    auto& face = it->second;
    const float now = world.audio_time();
    if (face.mesh != me_cast_mesh(component) || (!face.clock.clip() && now != face.shown)) {
        faces_.erase(it);
        return nullptr;
    }
    if (face.bound != &mesh) {
        face.bound = &mesh;
        face.bones.clear();
        for (const auto& bone : face.rig->bones) {
            const auto name = NameTable::lower(bone.name);
            const auto found = std::find_if(mesh.bones.begin(), mesh.bones.end(),
                                            [&](const auto& other) { return NameTable::lower(other.name) == name; });
            face.bones.push_back(found == mesh.bones.end() ? -1 : int(found - mesh.bones.begin()));
        }
        face.shown = -1.f;
    }
    if (now == face.shown || !face.clock.clip()) return &face.moves;
    face.shown = now;
    const auto& clip = *face.clock.clip();
    const float at = face.clock.tick(now);
    face.weights.assign(face.rig->nodes.size(), 0.f);
    for (size_t i = 0; i < clip.curves.size(); ++i)
        if (face.nodes[i] >= 0)
            face.weights[size_t(face.nodes[i])] = face_curve(clip.keys.data() + clip.curves[i].first, clip.curves[i].count, at);
    face_graph(*face.rig, face.weights);
    face.moves.clear();
    for (size_t i = 0; i < face.bones.size(); ++i) {
        if (face.bones[i] < 0) continue;
        face.moves.push_back(face_move(*face.rig, face.rig->bones[i], face.weights));
        face.moves.back().bone = size_t(face.bones[i]);
    }
    return &face.moves;
}

void MeFaces::remove(const ObjectSet& gone) {
    const auto left = [&](const Object* object) { return gone.count(const_cast<Object*>(object)) != 0; };
    for (auto it = faces_.begin(); it != faces_.end();)
        it = left(it->first) || left(it->second.owner) || left(it->second.mesh) ? faces_.erase(it) : std::next(it);
    for (auto it = rigs_.begin(); it != rigs_.end();) it = left(it->first) ? rigs_.erase(it) : std::next(it);
    for (auto it = sets_.begin(); it != sets_.end();) it = left(it->first) ? sets_.erase(it) : std::next(it);
}

void MeFaces::remove(const Object* actor) {
    for (auto it = faces_.begin(); it != faces_.end();) it = it->second.owner == actor ? faces_.erase(it) : std::next(it);
}
}  // namespace amr
