#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

#include "core/linker.h"
#include "core/instance.h"
#include "core/texture.h"
#include "particle_cook.h"
#include "particle_material.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::apt;

namespace {

using Fight = std::map<std::string, std::map<int32_t, std::string>>;

Fight read_fight(const std::string& path) {
    std::ifstream input(path);
    std::string line;
    if (!std::getline(input, line) || line.find("template_path,retail_package,template_export,") != 0)
        throw std::runtime_error("invalid fight CSV: " + path);
    Fight result;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        std::string name, package, export_id;
        if (!std::getline(row, name, ',') || !std::getline(row, package, ',') ||
            !std::getline(row, export_id, ','))
            throw std::runtime_error("invalid fight row: " + line);
        result[package].emplace(std::stoi(export_id), name);
    }
    return result;
}

void publish(const fs::path& path, const Bytes& bytes, const Package& source) {
    const fs::path temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        out.close();
        if (!out) throw std::runtime_error("cannot write " + temp.string());
    }
    Image check;
    std::string error;
    if (!check.open(temp.string(), source, &error)) {
        fs::remove(temp);
        throw std::runtime_error(error);
    }
    fs::rename(temp, path);
}

int run(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: amr_particle_cook PACKAGE_DIR OUTPUT_DIR "
                     "[--fight CSV] [--tfc DIRECTORY] [--ps3] [PACKAGE ...]\n"
                     "Without package names, cook every .upk in PACKAGE_DIR. "
                     "Put the always-loaded packages first when specifying a list.\n";
        return 2;
    }
    const fs::path dir = argv[1], output = argv[2];
    std::string tfc;
    bool ps3 = false;
    Fight fight;
    std::vector<std::string> files;
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--fight" && i + 1 < argc) fight = read_fight(argv[++i]);
        else if (arg == "--tfc" && i + 1 < argc) tfc = argv[++i];
        else if (arg == "--ps3") ps3 = true;
        else if (arg.find("--") == 0) throw std::runtime_error("invalid argument: " + arg);
        else files.push_back(arg);
    }
    if (ps3 && !tfc.empty() && !ps3_texture_support())
        throw std::runtime_error("--ps3 textures require a host build with zlib >= 1.2.9");
    if (files.empty()) {
        for (const auto& entry : fs::directory_iterator(dir))
            if (entry.path().extension() == ".upk")
                files.push_back(entry.path().stem().string());
        std::sort(files.begin(), files.end());
    }
    Linker linker;
    for (const auto& file : files) {
        std::string error;
        auto package = Package::load_file((dir / (file + ".upk")).string(),
                                          Package::Mode::kStream, &error);
        if (!package) throw std::runtime_error(error);
        linker.add_package(std::move(package));
    }
    if (linker.packages().empty() || !linker.link() || !instantiate_all(linker, nullptr))
        throw std::runtime_error("package linking or instantiation failed");

    fs::create_directories(output);
    std::map<Object*, ParticleMaterial> materials;
    std::set<Object*> target_materials, textures;
    size_t template_count = 0, target_count = 0, image_bytes = 0;
    std::map<std::string,std::pair<size_t,size_t>> mesh_triangles;
    for (const auto& package : linker.packages()) {
        auto cooked = cook_package(linker, *package, materials);
        mesh_triangles.insert(cooked.mesh_triangles.begin(),cooked.mesh_triangles.end());
        if (!cooked.bytes.empty()) {
            publish(output / (package->name() + ".apt"), cooked.bytes, *package);
            template_count += cooked.templates.size();
            image_bytes += cooked.bytes.size();
            std::cout << "IMAGE\t" << package->name() << '\t' << cooked.templates.size() << '\t'
                      << cooked.omitted << '\t' << cooked.tables << '\t' << cooked.bytes.size() << '\n';
            textures.insert(cooked.textures.begin(), cooked.textures.end());
        }
        auto found = fight.find(package->name());
        if (found == fight.end()) continue;
        for (const auto& target : found->second) {
            Object* source = linker.resolve(package.get(), target.first);
            const auto deadline = cooked.templates.find(target.first);
            if (!source || source->path() != target.second || deadline == cooked.templates.end())
                throw std::runtime_error("fight template mismatch: " + target.second);
            const auto d = deadline->second;
            std::cout << "TEMPLATE\t" << target.second << '\t'
                      << completion_name(d.completion) << '\t' << d.reason << '\t'
                      << d.seconds << '\t' << d.draws << '\n';
            const auto& deps = cooked.template_materials[target.first];
            target_materials.insert(deps.begin(), deps.end());
            ++target_count;
        }
    }
    size_t expected = 0;
    for (const auto& pkg : fight) expected += pkg.second.size();
    if (target_count != expected) throw std::runtime_error("missing fight packages");
    std::map<std::string, Object*> sorted_materials;
    for (auto* material : target_materials) sorted_materials.emplace(material->path(), material);
    size_t resolved = 0;
    for (const auto& entry : sorted_materials) {
        const auto& m = materials.at(entry.second);
        std::cout << "MATERIAL\t" << entry.first << '\t' << unsigned(m.blend) << '\t'
                  << unsigned(m.lighting) << '\t' << m.two_sided << '\t' << m.distortion << '\t'
                  << m.sub_uv << '\t' << m.resource_read << '\t' << m.status;
        for (auto* t : m.textures) std::cout << '\t' << t->path();
        std::cout << '\n';
        resolved += !m.textures.empty();
        auto path = [](const Object* o) { return o ? o->path() : std::string(); };
        std::cout << "MATERIAL_SOURCE\t" << entry.first << '\t' << path(m.parent) << '\t';
        for (size_t i = 0; i < m.resource_textures.size(); ++i) {
            if (i) std::cout << '|';
            std::cout << path(m.resource_textures[i]);
        }
        std::cout << '\t';
        for (size_t i = 0; i < m.overrides.size(); ++i) {
            if (i) std::cout << '|';
            std::cout << m.overrides[i].first << '=' << path(m.overrides[i].second);
        }
        std::cout << '\n';
    }
    for (const auto& entry : mesh_triangles)
        std::cout << "MESH\t" << entry.first << '\t' << entry.second.first << '\t'
                  << entry.second.second << '\n';
    std::cout << "TOTAL\t" << template_count << " templates\t" << image_bytes
              << " image bytes\t" << target_count << " fight templates\t"
              << resolved << '/' << target_materials.size() << " fight materials with textures\n";

    size_t texture_failures = 0;
    if (!tfc.empty()) {
        TextureCacheSet caches(tfc, ps3 ? TexturePlatform::PS3 : TexturePlatform::Xenon);
        for (auto* texture : textures) {
            const auto subdir = output / "textures" / texture->package->name();
            fs::create_directories(subdir);
            const auto path = subdir / (std::to_string(texture->export_index + 1) + ".vtex");
            TextureData data;
            std::string error;
            const auto cap = texture_cap(texture);
            if (!load_texture(texture, caches, int(cap), &data, &error) ||
                !write_vita_texture(data, path.string(), &error)) {
                std::cerr << "TEXTURE_ERROR\t" << texture->path() << '\t' << error << '\n';
                ++texture_failures;
                continue;
            }
            std::cout << "TEXTURE\t" << texture->path() << '\t' << cap << '\t'
                      << data.mips.front().width << 'x' << data.mips.front().height << '\n';
        }
    }
    return texture_failures != 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
