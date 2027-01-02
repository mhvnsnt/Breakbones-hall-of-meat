// Exercise the real VLP3 chunk writer without enabling streamed levels in the game.
// Run with tests/check_vlp3_beams.sh with freshly cooked scenes.
#define main stream_pack_cli
#include "me_stream_pack.cpp"
#undef main

namespace {
template<class T> T read_value(std::istream& in) {
    T value;
    in.read(reinterpret_cast<char*>(&value), sizeof value);
    return value;
}

size_t check_chunk(const fs::path& path, const fs::path& scratch) {
    SceneData original;
    SceneLods lod;
    std::string why;
    if (!load_scene_file(path.string(), &original, &why) ||
        !load_scene_lods(path.string()+".vsl", path.string(), original, &lod, &why))
        throw std::runtime_error(why);
    const bool beams = std::any_of(original.materials.begin(), original.materials.end(),
                                   [](const SceneMaterial& m) { return m.is_beam(); });

    // The texture directory and pool placement are independent of vertex packing.
    Pack writer;
    writer.root = path.parent_path();
    writer.d.header.version = '3';
    for (const auto& texture : original.textures)
        writer.ids.emplace(texture, uint32_t(writer.ids.size()));
    writer.d.images.resize(writer.ids.size());
    writer.texture_masks.resize(writer.ids.size());
    Level level{};
    const auto name = path.stem().string();
    if (name.size() >= sizeof level.name) throw std::runtime_error("level name too long");
    std::memcpy(level.name, name.c_str(), name.size()+1);
    writer.out.exceptions(std::ios::failbit | std::ios::badbit);
    writer.out.open(scratch, std::ios::binary);
    writer.chunk(level, 1);
    writer.out.close();

    std::ifstream in(scratch, std::ios::binary);
    in.exceptions(std::ios::failbit | std::ios::badbit);
    in.seekg(level.metadata.file);
    const auto counts = read_value<std::array<uint32_t,4>>(in);
    if (counts[0] != original.draws.size() || counts[1] != original.materials.size())
        throw std::runtime_error("VLP3 draw or material count changed");
    std::vector<SceneDraw> draws;
    for (unsigned i = 0; i < counts[0]; ++i) {
        draws.push_back(read_value<SceneDraw>(in));
        in.ignore(3*sizeof(float) + sizeof(uint32_t)); // centre and original base vertex
    }
    for (const auto& material : original.materials) {
        in.ignore(sizeof(int32_t));
        if (read_value<uint32_t>(in) != material.flags)
            throw std::runtime_error("VLP3 flags changed for " + material.name);
        in.ignore(sizeof material.loi_color);
        for (int field = 0; field < 2; ++field) in.ignore(read_value<uint32_t>(in));
    }

    // Welding may renumber or coalesce vertices. Compare matching corners in
    // every LOD, using the draw-relative indices actually stored in the pack.
    in.seekg(level.vertices.file);
    std::vector<SceneVertex> vertices(level.vertices.bytes / sizeof(SceneVertex));
    in.read(reinterpret_cast<char*>(vertices.data()), vertices.size()*sizeof(SceneVertex));
    if (level.clusters != lod.clusters.size()) throw std::runtime_error("VLP3 cluster count changed");
    in.seekg(level.lod.file + level.groups*sizeof(uint32_t));
    std::vector<SceneLodCluster> clusters(level.clusters);
    in.read(reinterpret_cast<char*>(clusters.data()), clusters.size()*sizeof(SceneLodCluster));
    std::vector<uint16_t> indices(level.words);
    in.read(reinterpret_cast<char*>(indices.data()), indices.size()*sizeof(uint16_t));
    size_t corners = 0;
    for (size_t i = 0; i < clusters.size(); ++i) {
        const auto& src = lod.clusters[i];
        const auto& dst = clusters[i];
        const int material = original.draws.at(src.draw).material_index;
        if (material < 0 || !original.materials.at(material).is_beam()) continue;
        const auto& draw = draws.at(dst.draw);
        if (src.draw != dst.draw || material != draw.material_index)
            throw std::runtime_error("VLP3 beam draw changed");
        for (int l = 0; l < 3; ++l) {
            if (src.count[l] != dst.count[l]) throw std::runtime_error("beam LOD count changed");
            for (unsigned j = 0; j < src.count[l]; ++j) {
                const auto& a = original.vertices.at(lod.indices.at(src.first[l]+j));
                const auto& b = vertices.at(draw.first_vertex + indices.at(dst.first[l]+j));
                static_assert(offsetof(SceneVertex,u) == 12 && sizeof(SceneVertex) == 24);
                if (std::memcmp(reinterpret_cast<const char*>(&a)+12,
                                reinterpret_cast<const char*>(&b)+12,12) != 0)
                    throw std::runtime_error("VLP3 beam payload changed for " + original.materials.at(material).name);
                ++corners;
            }
        }
    }
    if (beams && !corners) throw std::runtime_error("beam scene had no packed beam corners");
    return corners;
}
}

int main(int argc, char** argv) try {
    if (argc < 3) throw std::runtime_error("expected scratch file and scenes");
    size_t total = 0;
    for (int i = 2; i < argc; ++i) {
        auto n = check_chunk(argv[i],argv[1]);
        std::cout << argv[i] << " beam corners=" << n << '\n';
        total += n;
    }
    if (!total) throw std::runtime_error("no beam corners tested");
    std::cout << "VLP3 verified " << total << " corners\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
