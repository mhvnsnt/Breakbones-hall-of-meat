#include "decode_ahead.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include <zstd.h>

#include "detmath.h"
#include "engine_clock.h"
#include "objects.h"
#include "object_set.h"

namespace amr {
bool decode_ahead_slow = std::getenv("ME_DECODE_AHEAD_SLOW") != nullptr;
bool decode_ahead_check = std::getenv("ME_DECODE_AHEAD_CHECK") != nullptr;
bool decode_ahead_late = std::getenv("ME_DECODE_AHEAD_LATE") != nullptr;
int decode_ahead_ticks = std::getenv("ME_DECODE_AHEAD_TICKS") ? std::atoi(std::getenv("ME_DECODE_AHEAD_TICKS")) : 0;

namespace {
using Decoder = std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)>;

bool unpack(const Package::KeptExport& kept, Decoder& decoder, std::vector<uint8_t>& bytes) {
    const auto& stored = *kept.bytes;
    if (stored.size() == kept.size) {
        bytes = stored;
        return true;
    }
    if (!decoder) decoder.reset(ZSTD_createDCtx());
    if (!decoder) return false;
    bytes.resize(kept.size);
    const auto size = ZSTD_decompressDCtx(decoder.get(), bytes.data(), bytes.size(), stored.data(), stored.size());
    return !ZSTD_isError(size) && size == kept.size;
}

// Reads the input only, and writes the output only.
void decode(const DecodeInput& input, Decoder& decoder, DecodeOutput& output) {
    if (input.mesh) {
        std::vector<uint8_t> bytes;
        output.ok = unpack(input.kept, decoder, bytes) &&
                    read_skeletal_mesh(bytes.data(), bytes.size(), input.mesh_tail, nullptr, nullptr, &output.mesh,
                                       nullptr, input.platform);
        return;
    }
    output.clip_source = input.clip;
    auto source = input.clip;
    output.ok = unpack(input.kept, decoder, source.cooked) &&
                read_anim_sequence(std::move(source), &output.clip, nullptr);
}

size_t storage(const DecodeOutput& output) {
    const auto& mesh = output.mesh;
    size_t bytes = mesh.vertices.capacity() * sizeof(SkelVertex) + mesh.indices.capacity() * sizeof(uint16_t) +
                   mesh.extra_uvs.capacity() * sizeof(mesh.extra_uvs[0]) + mesh.bones.capacity() * sizeof(SkelBone) +
                   output.clip.tracks.capacity() * sizeof(AnimTrack);
    for (const auto& track : output.clip.tracks)
        bytes += track.pos.capacity() * sizeof(Vec3) + track.rot.memory();
    return bytes;
}

bool same_bits(float a, float b) { return !std::memcmp(&a, &b, sizeof a); }
bool same_bits(const Vec3& a, const Vec3& b) { return same_bits(a.x, b.x) && same_bits(a.y, b.y) && same_bits(a.z, b.z); }
bool same_bits(const Quat& a, const Quat& b) {
    return same_bits(a.x, b.x) && same_bits(a.y, b.y) && same_bits(a.z, b.z) && same_bits(a.w, b.w);
}
bool same_bits(const SkelVertex& a, const SkelVertex& b) {
    return same_bits(a.pos, b.pos) && same_bits(a.normal, b.normal) && same_bits(a.tangent, b.tangent) &&
           same_bits(a.u, b.u) && same_bits(a.v, b.v) && !std::memcmp(a.bone, b.bone, sizeof a.bone) &&
           !std::memcmp(a.weight, b.weight, sizeof a.weight);
}
bool same_bits(const std::array<float, 2>& a, const std::array<float, 2>& b) {
    return same_bits(a[0], b[0]) && same_bits(a[1], b[1]);
}
bool same_bits(const SkelBone& a, const SkelBone& b) {
    return a.name == b.name && a.parent == b.parent && same_bits(a.ref.rot, b.ref.rot) && same_bits(a.ref.pos, b.ref.pos);
}
bool same_bits(const SkelSection& a, const SkelSection& b) {
    return a.material == b.material && a.material_index == b.material_index && a.first_index == b.first_index &&
           a.index_count == b.index_count;
}
bool same_bits(const AnimTrack& a, const AnimTrack& b);
bool same_bits(const BoneTriangles& a, const BoneTriangles& b);
bool same_bits(const BoneTriangles::Node& a, const BoneTriangles::Node& b) {
    return same_bits(a.low, b.low) && same_bits(a.high, b.high) && a.leaf == b.leaf && a.first == b.first &&
           a.second == b.second;
}
bool same_bits(const BoneTriangles::Triangle& a, const BoneTriangles::Triangle& b) {
    return std::equal(a.v, a.v + 3, b.v) && a.material == b.material;
}
template<class T> bool same_list(const std::vector<T>& a, const std::vector<T>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!same_bits(a[i], b[i])) return false;
    return true;
}
bool same_bits(const BoneTriangles& a, const BoneTriangles& b) {
    return same_list(a.nodes, b.nodes) && same_list(a.triangles, b.triangles) && same_list(a.points, b.points);
}
bool same_bits(const AnimTrack& a, const AnimTrack& b) { return same_list(a.pos, b.pos) && a.rot.same_words(b.rot); }
}  // namespace

bool same_decode(const AnimSequence& a, const AnimSequence& b) {
    return same_anim_description(a, b) && same_list(a.tracks, b.tracks) && a.pc_keys == b.pc_keys &&
           a.compressed_bytes == b.compressed_bytes && a.key_bytes == b.key_bytes && a.ok == b.ok && a.error == b.error;
}

bool same_decode(const SkelMesh& a, const SkelMesh& b) {
    return a.name == b.name && same_list(a.bones, b.bones) && same_list(a.vertices, b.vertices) &&
           a.indices == b.indices && same_list(a.sections, b.sections) && a.materials == b.materials &&
           same_list(a.bone_triangles, b.bone_triangles) &&
           same_bits(a.bounds_origin, b.bounds_origin) && same_bits(a.mesh_origin, b.mesh_origin) &&
           std::equal(a.rot_origin, a.rot_origin + 3, b.rot_origin) && a.root_motion_bone == b.root_motion_bone &&
           same_bits(a.bounds_extent, b.bounds_extent) && same_bits(a.bounds_radius, b.bounds_radius) &&
           a.skeletal_depth == b.skeletal_depth && a.levels == b.levels && a.num_uv_sets == b.num_uv_sets &&
           same_list(a.extra_uvs, b.extra_uvs) && a.packed_positions == b.packed_positions &&
           a.full_precision_uvs == b.full_precision_uvs && a.bytes_positions == b.bytes_positions &&
           a.bytes_indices == b.bytes_indices && a.bytes_uvs == b.bytes_uvs &&
           a.bytes_influences == b.bytes_influences && a.bytes_bones == b.bytes_bones && a.ok == b.ok &&
           a.error == b.error;
}

std::optional<DecodeInput> decode_input(Object* asset) {
    if (!asset || !asset->cls || !asset->package || asset->export_index < 0) return {};
    const auto& package = *asset->package;
    const auto index = size_t(asset->export_index);
    DecodeInput input;
    input.kept = package.share_native_export(index);
    if (!input.kept.bytes) return {};
    const auto type = package.index_name(package.exports()[index].class_index);
    if (type == names().make("AnimSequence")) {
        // The end of its properties is known when they were left out. A clip kept whole is a rare one.
        if (!input.kept.omitted_prefix || !describe_anim_sequence(asset, &input.clip, nullptr)) return {};
        return input;
    }
    if (type != names().make("SkeletalMesh") || !input.kept.native_start) return {};
    input.mesh = true;
    input.mesh_tail = input.kept.native_start;
    input.platform = package.summary().is_me() ? SkelPlatform::GogPC : SkelPlatform::Xenon;
    return input;
}

DecodeReader::~DecodeReader() {
    if (!started_) return;
    sync_.lock();
    closing_ = true;
    queue_.clear();
    sync_.signal();
    sync_.unlock();
    thread_.join();
}

bool DecodeReader::start() {
    if (!started_) started_ = sync_.ok() && thread_.launch(ThreadRole::AssetDecode, 64 * 1024, this);
    return started_;
}

void DecodeReader::ask(Object* asset, bool soon) {
    free_orphans();
    if (decode_ahead_slow) return;
    if (const auto known = requests_.find(asset); known != requests_.end()) {
        known->second->soon |= soon;
        return;
    }
    auto input = decode_input(asset);
    if (!input || !start()) return;
    auto request = std::make_unique<Request>();
    request->input = std::move(*input);
    request->soon = soon;
    if (soon) looks_ = 0;
    sync_.lock();
    auto place = queue_.end();
    if (soon) for (place = queue_.begin(); place != queue_.end() && (*place)->soon; ) ++place;
    queue_.insert(place, request.get());
    sync_.signal();
    sync_.unlock();
    requests_.emplace(asset, std::move(request));
    ++work_.asked;
}

std::optional<DecodeOutput> DecodeReader::take(const Object* asset) {
    free_orphans();
    const auto found = requests_.find(asset);
    if (found == requests_.end()) return {};
    auto request = std::move(found->second);
    requests_.erase(found);
    sync_.lock();
    const bool done = request->done;
    sync_.unlock();
    if (!done) {
        ++work_.late;
        withdraw(std::move(request));
        return {};
    }
    ++work_.taken;
    return std::move(request->output);
}

void DecodeReader::withdraw(std::unique_ptr<Request> request) {
    sync_.lock();
    for (auto it = queue_.begin(); it != queue_.end(); ++it)
        if (*it == request.get()) {
            queue_.erase(it);
            break;
        }
    const bool running = running_ == request.get();
    sync_.unlock();
    if (running) orphans_.push_back(std::move(request));
}

void DecodeReader::free_orphans() {
    if (orphans_.empty()) return;
    sync_.lock();
    const auto* running = running_;
    sync_.unlock();
    for (auto it = orphans_.begin(); it != orphans_.end();)
        if (it->get() == running) ++it;
        else it = orphans_.erase(it);
}

bool DecodeReader::settled(bool wait) {
    free_orphans();
    if (decode_ahead_ticks && !wait) {
        const bool any = std::any_of(requests_.begin(), requests_.end(), [](const auto& row) { return row.second->soon; });
        return !any || (++looks_ > decode_ahead_ticks && settled(true));
    }
    const auto left = [&] {
        for (const auto& [asset, request] : requests_)
            if (request->soon && !request->done) return true;
        return false;
    };
    sync_.lock();
    while (wait && !decode_ahead_late && left()) sync_.wait_releasing(true, true);
    const bool settled = !left();
    sync_.unlock();
    return settled;
}

void DecodeReader::drop(const ObjectSet& leaving) {
    free_orphans();
    for (auto it = requests_.begin(); it != requests_.end();) {
        if (!leaving.count(const_cast<Object*>(it->first))) {
            ++it;
            continue;
        }
        withdraw(std::move(it->second));
        it = requests_.erase(it);
        ++work_.dropped;
    }
}

AheadWork DecodeReader::work() const {
    auto work = work_;
    sync_.lock();
    work.thread_us = thread_us_;
    for (const auto& [asset, request] : requests_)
        if (request->done) work.waiting_bytes += request->bytes;
    sync_.unlock();
    return work;
}

void DecodeReader::run() {
    // The game computes with the same rounding, so the bits are the same.
    detmath::configure_fp();
    Decoder decoder(nullptr, ZSTD_freeDCtx);
    sync_.lock();
    while (!closing_) {
        if (queue_.empty() || decode_ahead_late) {
            decoder.reset();  // 160 KB that nobody needs until the next level
            sync_.wait_releasing();
            continue;
        }
        auto& request = *queue_.front();
        queue_.pop_front();
        running_ = &request;
        sync_.unlock();
        size_t bytes = 0;
        const auto begin = engine_clock_us();
        try {
            decode(request.input, decoder, request.output);
            bytes = storage(request.output);
        } catch (const std::exception&) {  // no memory: the game thread tries it at the first use
            request.output = {};
        }
        sync_.lock();
        thread_us_ += engine_clock_us() - begin;
        request.bytes = bytes;
        request.done = true;
        running_ = nullptr;
        sync_.signal(true);
    }
    sync_.unlock();
}

}  // namespace amr
