#include "core/vfs.h"
#include "particle_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

#include "cache_hash.h"
#include "package.h"
#include "objects.h"

namespace amr::apt {
namespace {

constexpr uint32_t kVersion = 2;
constexpr uint32_t kHeader = 32 + 8 * SectionCount;
constexpr uint32_t kMaxImage = 32 * 1024 * 1024;

uint64_t digest(const uint8_t* data, size_t size) {
    CacheHash hash;
    hash.update(data, size);
    return hash.digest();
}

bool read_fields(const Image& image, Reader& r, unsigned depth);

bool read_value(const Image& image, Reader& r, unsigned depth) {
    if (depth > 24) return false;
    auto ref = [&](Section section) { return r.u32() <= image.count(section); };
    switch (PropKind(r.u8())) {
    case PropKind::Byte: r.u8(); break;
    case PropKind::Bool: if (r.u8() > 1) return false; break;
    case PropKind::Int: case PropKind::Float: r.u32(); break;
    case PropKind::Name: case PropKind::Str: return ref(Strings) && r.ok();
    case PropKind::Object: case PropKind::Component: case PropKind::Class:
        return ref(Assets) && ref(Strings) && r.ok();
    case PropKind::Struct: {
        if (!ref(Strings)) return false;
        const uint8_t raw = r.u8();
        if (raw > 1) return false;
        if (raw) {
            if (!ref(Tables)) return false;
            r.u32(); // Type, operation, element count, chunk size.
            r.u32(); // Scale.
            r.u32(); // Start.
            if (!ref(Strings)) return false;
        }
        return read_fields(image, r, depth + 1);
    }
    case PropKind::Array: {
        const uint32_t count = r.u32();
        if (count > r.remaining()) return false;
        for (uint32_t i = 0; i < count; ++i)
            if (!read_value(image, r, depth + 1)) return false;
        break;
    }
    default: return false;
    }
    return r.ok();
}

bool read_elements(const Image& image, Reader& r, unsigned depth) {
    const uint32_t dimension = r.u32();
    if (dimension == 0 || dimension > r.remaining()) return false;
    for (uint32_t i = 0; i < dimension; ++i)
        if (!read_value(image, r, depth)) return false;
    return r.ok();
}

bool read_fields(const Image& image, Reader& r, unsigned depth) {
    const uint32_t count = r.u32();
    if (!r.ok() || count > r.remaining() / 9) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t name = r.u32();
        if (!name || name > image.count(Strings) || !read_elements(image, r, depth))
            return false;
    }
    return r.ok();
}

bool read_trail2(Reader& r, Trail2* out) {
    Trail2 result;
    const auto flags = r.u32();
    if (flags > 7) return false;
    result.render_as_blade = flags & 1;
    result.use_min_particle_distance = flags & 2;
    result.loop_spawn = flags & 4;
    for (auto& point : result.local_base_points)
        for (auto& v : point) {
            v = r.f32();
            if (!std::isfinite(v)) return false;
        }
    result.min_particle_distance = r.f32();
    result.min_tessellation_distance = r.f32();
    result.max_trails = r.u32();
    result.max_particles_per_trail = r.u32();
    if (!r.ok() || !std::isfinite(result.min_particle_distance) ||
        !std::isfinite(result.min_tessellation_distance)) return false;
    if (out) *out = result;
    return true;
}

bool read_mesh_triangles(Reader& r, MeshTriangles* out) {
    const auto count = r.u32();
    if (!r.ok() || count == 0 || count > mesh_triangle_limit) return false;
    if (out) out->reserve(count*3);
    for (uint32_t i = 0; i < count*3; ++i) {
        MeshVertex vertex{{r.f32(),r.f32(),r.f32()},r.f32(),r.f32()};
        for (float value : {vertex.position[0],vertex.position[1],vertex.position[2],vertex.u,vertex.v})
            if (!std::isfinite(value)) return false;
        if (out) out->push_back(vertex);
    }
    return r.ok();
}

} // namespace

const char* completion_name(Completion completion) {
    switch (completion) {
    case Completion::TimeBound: return "TIME_BOUND";
    case Completion::LifetimeScalar: return "LIFETIME_SCALAR";
    case Completion::FullScalar: return "FULL_SCALAR";
    case Completion::NeverUnlessDeactivated: return "NEVER_UNLESS_DEACTIVATED";
    case Completion::Unclassified: return "UNCLASSIFIED";
    }
    return "invalid";
}

void Writer::u32(uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) u8(uint8_t(value >> shift));
}

void Writer::f32(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    u32(bits);
}

uint64_t source_key(const Package& package) {
    CacheHash hash;
    const auto& guid = package.summary().guid;
    hash.update(guid.data(), guid.size());
    hash.update(package.name().data(), package.name().size());
    Writer fields;
    fields.u32(uint32_t(package.file_size()));
    fields.u32(uint32_t(package.file_size() >> 32));
    fields.u32(uint32_t(package.exports().size()));
    fields.u32(uint32_t(package.summary().version));
    fields.u32(uint32_t(package.summary().licensee));
    hash.update(fields.bytes.data(), fields.bytes.size());
    return hash.digest();
}

Bytes encode(uint64_t source, const Records& sections) {
    Writer payload, directory;
    for (const auto& records : sections) {
        uint64_t offset = kHeader + payload.bytes.size() + (uint64_t(records.size()) + 1) * 4;
        if (offset > kMaxImage) return {};
        directory.u32(kHeader + uint32_t(payload.bytes.size()));
        directory.u32(uint32_t(records.size()));
        for (const auto& record : records) {
            payload.u32(uint32_t(offset));
            offset += record.size();
            if (offset > kMaxImage) return {};
        }
        payload.u32(uint32_t(offset));
        for (const auto& record : records) payload.append(record);
    }
    directory.append(payload.bytes);
    const uint64_t hash = digest(directory.bytes.data(), directory.bytes.size());
    Writer header;
    header.bytes = {'A', 'P', 'T', '1'};
    header.u32(kVersion);
    header.u32(kHeader + uint32_t(payload.bytes.size()));
    header.u32(0);
    header.u32(uint32_t(source));
    header.u32(uint32_t(source >> 32));
    header.u32(uint32_t(hash));
    header.u32(uint32_t(hash >> 32));
    header.append(directory.bytes);
    return std::move(header.bytes);
}

bool Image::open(const std::string& path, const Package& package, std::string* error) {
    auto fail = [&](const char* why) {
        if (error) *error = path + ": " + why;
        return false;
    };
    std::unique_ptr<FILE, decltype(&std::fclose)> file(amr::vfs::open_stdio(path.c_str()), std::fclose);
    if (!file || std::fseek(file.get(), 0, SEEK_END) != 0) return fail("cannot open image");
    const long size = std::ftell(file.get());
    if (size < long(kHeader) || size > long(kMaxImage)) return fail("image size");
    std::rewind(file.get());
    Bytes bytes(static_cast<size_t>(size));
    if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size())
        return fail("short image read");
    std::string why;
    Image image;
    if (!image.decode(std::move(bytes), source_key(package), &why)) return fail(why.c_str());
    for (uint32_t id = 1; id <= image.count(Omitted); ++id) {
        const uint32_t index = image.record(Omitted, id).u32();
        if (index > package.exports().size()) return fail("omitted export index");
        const auto& exp = package.exports()[index - 1];
        const std::string type = package.class_name_of_export(index - 1);
        if ((exp.object_flags & RF_ClassDefaultObject) || exp.class_index == 0 ||
            !(type.find("ParticleModule") == 0 || type.find("Distribution") == 0 ||
              type == "ParticleLODLevel" || type == "ParticleEmitter" ||
              type == "ParticleSpriteEmitter"))
            return fail("omitted export class");
    }
    for (uint32_t id = 1; id <= image.count(Templates); ++id) {
        const uint32_t index = image.record(Templates, id).u32();
        if (index > package.exports().size() ||
            package.class_name_of_export(index - 1) != "ParticleSystem")
            return fail("template export class");
    }
    *this = std::move(image);
    return true;
}

bool Image::decode(Bytes bytes, uint64_t expected_source, std::string* error) {
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (bytes.size() < kHeader || bytes.size() > kMaxImage ||
        std::memcmp(bytes.data(), "APT1", 4) != 0) return fail("image size or magic");
    Reader header(bytes.data(), bytes.size(), false);
    header.skip(4);
    if (header.u32() != kVersion || header.u32() != bytes.size() || header.u32() != 0)
        return fail("image version or length");
    if (header.u64() != expected_source) return fail("source package identity");
    if (header.u64() != digest(bytes.data() + 32, bytes.size() - 32))
        return fail("image content hash");

    Image image;
    uint32_t next = kHeader;
    for (auto& section : image.sections_) {
        section.index = header.u32();
        section.count = header.u32();
        const uint64_t records = next + (uint64_t(section.count) + 1) * 4;
        if (section.index != next || records > bytes.size())
            return fail("section index");
        Reader index(bytes.data() + next, bytes.size() - next, false);
        next = index.u32();
        if (next != records) return fail("section start");
        for (uint32_t i = 0; i < section.count; ++i) {
            const uint32_t end = index.u32();
            if (end < next || end > bytes.size()) return fail("record bounds");
            next = end;
        }
    }
    if (next != bytes.size()) return fail("section end");
    image.bytes_ = std::move(bytes);

    auto validate = [&](Section section, const auto& check) {
        for (uint32_t id = 1; id <= image.count(section); ++id) {
            Reader r = image.record(section, id);
            if (!check(r) || !r.ok() || r.remaining() != 0) return false;
        }
        return true;
    };
    auto ref = [&](Reader& r, Section section) { return r.u32() <= image.count(section); };
    auto refs = [&](Reader& r, Section section) {
        const uint32_t count = r.u32();
        if (count > r.remaining() / 4) return false;
        for (uint32_t i = 0; i < count; ++i)
            if (!ref(r, section)) return false;
        return true;
    };
    uint32_t previous = 0;
    if (!validate(Omitted, [&](Reader& r) {
            const uint32_t index = r.u32();
            if (index <= previous) return false;
            previous = index;
            return true;
        })) return fail("omitted exports");
    uint32_t param_id = 0;
    if (!validate(Parameters, [&](Reader& r) {
            const uint32_t base = r.u32();
            return base < ++param_id && (!base || image.record(Parameters, base).u32() == 0) &&
                   read_fields(image, r, 0);
        })) return fail("parameter block");
    previous = 0;
    if (!validate(Assets, [&](Reader& r) {
            return ref(r, Strings) && r.u32() != 0 && ref(r, Strings);
        }) ||
        !validate(Tables, [](Reader& r) {
            const uint32_t length = r.u32();
            if (length != r.remaining() / 4) return false;
            r.skip(size_t(length) * 4);
            return true;
        }) ||
        !validate(Operations, [&](Reader& r) {
            return ref(r, Strings) && ref(r, Parameters);
        }) ||
        !validate(Materials, [&](Reader& r) {
            if (!ref(r, Assets) || !ref(r, Assets)) return false;
            r.u32(); // Packed blend, lighting and flags.
            return ref(r, Strings) && refs(r, Textures);
        }) ||
        !validate(Textures, [&](Reader& r) {
            if (!ref(r, Assets)) return false;
            const uint32_t cap = r.u32();
            return cap == 128 || cap == 256;
        }) ||
        !validate(Lods, [&](Reader& r) {
            r.u32(); // LOD number, enabled and detail.
            if (!ref(r, Operations) || !ref(r, Operations) || !ref(r, Operations) ||
                !ref(r, Materials) || !ref(r, Assets) || !refs(r, Operations) ||
                (r.u32() & ~kCompletionDrawMask)) return false;
            const auto trail = r.u32();
            if (trail != 0 && (trail != 1 || !read_trail2(r, nullptr))) return false;
            return !r.remaining() || read_mesh_triangles(r, nullptr);
        }) ||
        !validate(Slots, [&](Reader& r) {
            if (!ref(r, Assets) || r.u32() > 1) return false;
            return ref(r, Strings) && ref(r, Strings) && refs(r, Lods);
        }) ||
        !validate(Templates, [&](Reader& r) {
            const auto index = r.u32();
            if (index <= previous || !ref(r, Strings) || !std::isfinite(r.f32())) return false;
            previous = index;
            const uint32_t classification = r.u32();
            const float done = r.f32();
            if (classification > uint32_t(Completion::Unclassified) ||
                !std::isfinite(done) || done < 0 || !ref(r, Parameters)) return false;
            const uint32_t distances = r.u32();
            if (distances > r.remaining() / 4) return false;
            for (uint32_t i = 0; i < distances; ++i)
                if (!std::isfinite(r.f32())) return false;
            return refs(r, Slots) && !(r.u32() & ~kCompletionDrawMask) && ref(r, Strings);
        })) return fail("record layout or reference");

    *this = std::move(image);
    return true;
}

Reader Image::record(Section section, uint32_t id) const {
    const auto& span = sections_[section];
    if (id == 0 || id > span.count) return {};
    Reader index(bytes_.data() + span.index + (id - 1) * 4, 8, false);
    const uint32_t start = index.u32(), end = index.u32();
    return Reader(bytes_.data() + start, end - start, false);
}

std::string Image::string(uint32_t id) const {
    const Reader r = record(Strings, id);
    if (!r.size()) return {};
    return {reinterpret_cast<const char*>(r.data()), r.size()};
}

Reader Image::parameter(uint32_t block, const std::string& field) const {
    while (block) {
        Reader r = record(Parameters, block);
        block = r.u32();
        const uint32_t fields = r.u32();
        for (uint32_t i = 0; i < fields; ++i) {
            const uint32_t name = r.u32();
            const uint8_t* start = r.here();
            if (!read_elements(*this, r, 0)) return {};
            if (string(name) == field) return Reader(start, r.here() - start, false);
        }
    }
    return {};
}

bool Image::trail2(uint32_t lod, Trail2* out) const {
    Reader r = record(Lods, lod);
    r.skip(6 * 4);
    const auto operations = r.u32();
    if (!r.ok() || operations > r.remaining() / 4) return false;
    r.skip(size_t(operations) * 4);
    r.u32(); // Completion draws.
    return r.u32() == 1 && read_trail2(r, out);
}

MeshTriangles Image::mesh_triangles(uint32_t lod) const {
    Reader r = record(Lods, lod);
    r.skip(6 * 4);
    const auto operations = r.u32();
    if (!r.ok() || operations > r.remaining() / 4) return {};
    r.skip(size_t(operations) * 4);
    r.u32(); // Completion draws.
    if (r.u32() == 1 && !read_trail2(r, nullptr)) return {};
    MeshTriangles result;
    if (r.remaining() && !read_mesh_triangles(r, &result)) return {};
    return result;
}

bool Image::omits(uint32_t export_id) const {
    uint32_t first = 1, end = count(Omitted) + 1;
    while (first < end) {
        const uint32_t mid = first + (end - first) / 2;
        if (record(Omitted, mid).u32() < export_id) first = mid + 1;
        else end = mid;
    }
    return first <= count(Omitted) && record(Omitted, first).u32() == export_id;
}

} // namespace amr::apt
