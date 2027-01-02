// Private data adapter for tools/amr_uicook.py. Uses the engine's package,
// config, texture and GXM readers to keep host and Vita encodings in agreement.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include "core/config.h"
#include "core/gxm_swizzle.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"
#include "core/texture.h"

namespace fs = std::filesystem;
using namespace amr;

namespace {

void write(std::ostream& out, const void* data, size_t size) {
    out.write(static_cast<const char*>(data), size);
    if (!out) throw std::runtime_error("cannot write UI source data");
}

void write_u32(std::ostream& out, uint32_t value) {
    const uint8_t bytes[] = {uint8_t(value), uint8_t(value >> 8),
                             uint8_t(value >> 16), uint8_t(value >> 24)};
    write(out, bytes, sizeof(bytes));
}

void write_string(std::ostream& out, const std::string& value) {
    write_u32(out, value.size());
    write(out, value.data(), value.size());
}

const ScriptArray* array(const Object* obj, const char* field) {
    if (!obj->cls || !obj->props) return nullptr;
    Property* prop = obj->cls->find_prop(names().make(field));
    return prop && prop->pk == PropKind::Array ?
        reinterpret_cast<const ScriptArray*>(obj->props + prop->offset) : nullptr;
}

void add_package(Linker& linker, const fs::path& dir, const std::string& name) {
    std::string error;
    auto pkg = Package::load_file((dir / (name + ".upk")).string(), &error);
    if (!pkg) throw std::runtime_error(name + ": " + error);
    linker.add_package(std::move(pkg));
}

// Cooked packages can export another package's object tree. Prefix its on-disk
// outer path with the physical package so duplicates never shadow each other.
std::string export_path(const Object& obj) {
    const Package& package = *obj.package;
    const auto& exports = package.exports();
    const auto& imports = package.imports();
    std::string path;
    int32_t index = obj.export_index + 1;
    for (int depth = 0; index != 0 && depth < 64; ++depth) {
        const auto append = [&](Name name) { path = "." + names().str(name) + path; };
        if (index > 0) {
            const auto& entry = exports.at(index - 1);
            append(entry.name);
            index = entry.outer;
        } else {
            const auto& entry = imports.at(-int64_t(index) - 1);
            append(entry.name);
            index = entry.outer;
        }
    }
    return package.name() + path;
}

void extract(int argc, char** argv) {
    const fs::path packages = argv[2], output = argv[4];
    const bool ps3 = std::string(argv[5]) == "--ps3";
    if (ps3 && argc < 7) throw std::runtime_error("expected at least one source package");
    if (ps3 && !ps3_texture_support())
        throw std::runtime_error("--ps3 requires a host build with zlib >= 1.2.9");
    TextureCacheSet caches(argv[3], ps3 ? TexturePlatform::PS3 : TexturePlatform::Xenon);
    Linker linker;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse"})
        add_package(linker, packages, name);
    for (int i = ps3 ? 6 : 5; i < argc; ++i) add_package(linker, packages, argv[i]);
    if (!linker.link()) throw std::runtime_error("cannot link UI source packages");
    InstanceStats stats;
    instantiate_all(linker, &stats);

    std::unordered_map<std::string, const Object*> movies;
    for (const Object* obj : linker.objects()) {
        if (!obj || !obj->package || !obj->cls || obj->export_index < 0) continue;
        const auto name = names().str(obj->cls->name);
        if (name == "SwfMovie" || name == "GFxMovieInfo")
            movies.emplace(export_path(*obj), obj);
    }
    std::string path;
    while (std::getline(std::cin, path)) {
        const auto match = movies.find(path);
        if (match == movies.end()) throw std::runtime_error("missing movie " + path);
        const Object* movie = match->second;
        const ScriptArray* raw = array(movie, "RawData");
        if (!raw || raw->num <= 0) throw std::runtime_error("empty RawData for " + path);
        std::ofstream data(output / (path + ".gfx"), std::ios::binary);
        write(data, raw->data, raw->num);

        std::ofstream refs(output / (path + ".refs"));
        const ScriptArray* references = array(movie, "References");
        if (!references) continue;
        const auto* objects = static_cast<Object* const*>(references->data);
        for (int i = 0; i < references->num; ++i) {
            Object* object = objects[i];
            if (!is_texture_object(object)) continue;
            const std::string name = export_path(*object);
            refs << name << '\n';
            const fs::path image = output / (name + ".rgba");
            if (fs::exists(image)) continue;
            std::string error;
            TextureData texture;
            std::vector<uint8_t> pixels;
            if (!load_texture(object, caches, 0, &texture, &error) || texture.mips.empty() ||
                !decode_texture_mip(texture.mips.front(), texture.format, &pixels, &error))
                throw std::runtime_error(name + ": " + error);
            std::ofstream out(image, std::ios::binary);
            write_u32(out, texture.mips.front().width);
            write_u32(out, texture.mips.front().height);
            write(out, pixels.data(), pixels.size());
        }
        if (!refs) throw std::runtime_error("cannot write texture references for " + path);
    }
}

void strings(const char* path) {
    ConfigDb db;
    std::string error;
    if (!load_coalesced(path, &db, &error)) throw std::runtime_error(error);
    for (const auto& file : db.files) {
        for (const auto& section : file.sections) {
            for (const auto& entry : section.keys) {
                if (entry.key.compare(0, 8, "FlashUI_") != 0) continue;
                write_string(std::cout, file.stem);
                write_string(std::cout, section.name);
                write_string(std::cout, entry.key);
                write_string(std::cout, entry.value);
            }
        }
    }
}

void swizzle(char** argv, bool inverse) {
    const auto width = static_cast<uint32_t>(std::stoul(argv[2]));
    const auto height = static_cast<uint32_t>(std::stoul(argv[3]));
    const auto stride = static_cast<uint32_t>(std::stoul(argv[4]));
    if (width > 1024 || height > 1024 || stride > 16 || stride == 0 ||
        !gxm_pot_size(width) || !gxm_pot_size(height))
        throw std::runtime_error("invalid swizzle dimensions");
    const size_t size = size_t(width) * height * stride;
    std::vector<uint8_t> input(size), output;
    if (!std::cin.read(reinterpret_cast<char*>(input.data()), size) || std::cin.peek() != EOF)
        throw std::runtime_error("wrong swizzle input size");
    if (inverse) {
        output.resize(size);
        for (uint32_t i = 0; i < width * height; ++i) {
            uint32_t x, y;
            if (!gxm_swizzle_element(i, width, height, &x, &y))
                throw std::runtime_error("invalid GXM element");
            std::copy_n(input.data() + size_t(i) * stride, stride,
                        output.data() + (size_t(y) * width + x) * stride);
        }
    } else {
        std::string error;
        if (!gxm_swizzle_mip(input.data(), input.size(), width, height, stride, &output, &error))
            throw std::runtime_error(error);
    }
    write(std::cout, output.data(), output.size());
}

} // namespace

int main(int argc, char** argv) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "";
        if (mode == "extract" && argc >= 6) extract(argc, argv);
        else if (mode == "strings" && argc == 3) strings(argv[2]);
        else if ((mode == "swizzle" || mode == "unswizzle") && argc == 5)
            swizzle(argv, mode == "unswizzle");
        else throw std::runtime_error("expected extract, strings, swizzle or unswizzle");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "amr_ui_source: %s\n", e.what());
        return 1;
    }
}
