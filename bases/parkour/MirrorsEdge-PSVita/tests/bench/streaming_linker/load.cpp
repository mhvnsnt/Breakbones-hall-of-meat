// Linux host. Run once per file in a fresh process for a cold name table.
// No package bytes or traces are checked in.
#include "core/linker.h"
#include "core/mesh.h"
#include "core/texture.h"
#include <chrono>
#include <cstddef>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <new>
using namespace amr;

namespace {
size_t live, peak, calls;
struct alignas(std::max_align_t) Header { size_t size; };
using Clock = std::chrono::steady_clock;
long long ns(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();
}
}

#ifndef SANITIZED
void* operator new(size_t n) {
    Header* h = static_cast<Header*>(std::malloc(sizeof(Header) + n));
    if (!h) throw std::bad_alloc();
    h->size = n;
    ++calls;
    live += n;
    if (peak < live) peak = live;
    return h + 1;
}
void operator delete(void* ptr) noexcept {
    if (!ptr) return;
    auto h = static_cast<Header*>(ptr) - 1;
    live -= h->size;
    std::free(h);
}
void operator delete(void* p, size_t) noexcept { ::operator delete(p); }
#endif

namespace {
FILE* dump;
void word(uint32_t x) {
    if (std::fwrite(&x, sizeof(x), 1, dump) != 1) std::abort();
}
void spelling(const std::string& s) {
    word(s.size());
    if (std::fwrite(s.data(), 1, s.size(), dump) != s.size()) std::abort();
}
void name(Name n) { word(n.index); word(n.number); }
void id(const Object* o) { word(o ? o->id : UINT32_MAX); }

// This prefix also supplies the ARM replay with the exact outer chains.
void snapshot(Linker& lk, Package& p) {
    word(names().size());
    for (size_t i = 0; i < names().size(); ++i) spelling(names().text(i));
    word(p.imports().size());
    word(p.exports().size());
    for (const auto& im : p.imports()) { name(im.name); word(im.outer); }
    for (const auto& ex : p.exports()) { name(ex.name); word(ex.outer); }
    word(lk.objects().size());
    for (auto o : lk.objects()) { name(o ? o->name : Name{}); id(o ? o->outer : nullptr); }
    for (auto o : lk.package_exports(lk.packages().size()-1)) id(o);
    for (size_t i = 0; i < p.imports().size(); ++i) spelling(p.path_of(-int32_t(i)-1));
    for (auto o : lk.package_exports(lk.packages().size()-1)) spelling(NameTable::lower(o->path()));
    word(p.name_map().size());
    for (Name n : p.name_map()) name(n);
    for (const auto& im : p.imports()) { name(im.class_package); name(im.class_name); }
    for (const auto& ex : p.exports()) {
        word(ex.class_index); word(ex.super_index); word(ex.archetype);
        word(ex.object_flags); word(ex.object_flags >> 32);
        word(ex.serial_size); word(ex.serial_offset); word(ex.export_flags);
    }
    for (int i = -int(p.imports().size()); i <= int(p.exports().size()); ++i) {
        id(lk.resolve(&p, i));
        spelling(p.path_of(i));
    }
    for (auto o : lk.objects()) {
        if (!o) continue;
        id(o); id(o->cls); id(o->archetype); word(o->export_index);
        word(uint32_t(o->kind)); word(o->synthesized); word(o->parsed);
        word(o->flags); word(o->flags >> 32); spelling(o->path()); id(lk.find(o->path()));
    }
    for (const auto& error : lk.errors()) spelling(error);
}
void assets(Linker& lk, Package& p) {
    TextureCacheSet caches(".", TexturePlatform::GogPC);
    int meshes = 0, textures = 0, rejected = 0;
    long long mesh_ns = 0, tex_ns = 0;
    std::string error;
    for (auto o : lk.package_exports(lk.packages().size()-1)) {
        auto cls = p.class_name_of_export(o->export_index);
        if (cls == "StaticMesh") {
            RenderMesh mesh;
            auto start = Clock::now();
            bool ok = load_static_mesh(lk, o, &mesh, &error);
            mesh_ns += ns(start, Clock::now());
            if (ok) ++meshes;
            else ++rejected;
        } else if (cls == "Texture2D" || cls == "LightMapTexture2D") {
            TextureData tex;
            auto start = Clock::now();
            bool ok = load_texture(o, caches, 0, &tex, &error);
            tex_ns += ns(start, Clock::now());
            if (ok) ++textures;
            else ++rejected;
        }
    }
    std::fprintf(stderr,"mesh %d %lld ns, texture %d %lld ns, rejected %d (%s)\n",
                 meshes,mesh_ns,textures,tex_ns,rejected,error.c_str());
}
}
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::string error, path = argv[1];
    Linker lk;
    for (auto s : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        auto script = Package::load_file(std::string("scripts/") + s + ".upk", &error);
        if (!script) return 8;
        lk.add_package(std::move(script));
    }
    if (!lk.link()) return 3;
    std::vector<Object*> exports;
    const auto start_calls = calls, start_live = live;
    peak = live;
    const auto cpu_start = std::clock();
    auto start = Clock::now();
    auto package = Package::load_file(path, Package::Mode::kStream, &error);
    const auto table_calls = calls;
    auto mid = Clock::now();
    if (!package || !lk.link_package(std::move(package), &exports, &error)) {
        std::fprintf(stderr,"%s\n", error.c_str());
        return 4;
    }
    auto finish = Clock::now();
    const auto cpu_ns = (std::clock() - cpu_start) * 1000000000LL / CLOCKS_PER_SEC;
    Package& p = *lk.packages().back();
    std::printf("%s %lld %lld %lld %lld %zu %zu %zu %zu %zu %zu %zu %zu\n", argv[1],
                ns(start,finish),ns(start,mid),ns(mid,finish),cpu_ns,calls-start_calls,table_calls-start_calls,
                peak-start_live,live-start_live,p.name_map().size(),p.imports().size(),exports.size(),lk.errors().size());
    if (argc > 2) {
        dump = std::fopen(argv[2], "wb");
        if (!dump) return 5;
        snapshot(lk, p);
        if (std::fclose(dump)) return 6;
        if (argc > 3) assets(lk,p);
    }
    if (!lk.errors().empty()) std::fprintf(stderr,"%s\n",lk.errors().front().c_str());
    return lk.errors().empty() ? 0 : 7;
}
