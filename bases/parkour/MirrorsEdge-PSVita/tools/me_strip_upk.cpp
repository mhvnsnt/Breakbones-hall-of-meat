// Post-cook, out-of-place only. Input is a complete chapter or a single expanded UPK.
#include "upk_stripper.h"
#include "core/body_blob.h"
#include "core/body_blob_cook.h"
#include "core/level_collision.h"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::strip;

namespace {
struct Source {
    uint64_t original, size;
    Sha256Digest digest;
    fs::path file;
};
using Sources = std::map<Sha256Digest, Source>;

void save(const fs::path& file, const Bytes& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    require(bool(out), "cannot write " + file.string());
}

uint64_t checksum(const Bytes& b, size_t end) {
    CacheHash hash;
    hash.update(b.data(), 128);
    hash.update(b.data()+136, end-136);
    return hash.digest();
}

// Version 7 covers the front only. The shared mesh data and its individual
// checksums are copied verbatim. Never bless a key for a different source.
void rekey(const fs::path& file, const fs::path& out, const Sources& sources) {
    constexpr size_t header = alc3::kHeader;
    Bytes b(fs::file_size(file));
    require(bool(std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(b.data()), b.size())) &&
            b.size() >= header && !std::memcmp(b.data(), "ALC3", 4) &&
            get<uint32_t>(b,4) == alc3::kSolidsVersion && get<uint32_t>(b,8) == b.size(),
            "expected ALC3 v7 " + file.string());
    size_t end = header + get<uint32_t>(b,12);
    size_t front = get<uint32_t>(b,end);
    require(front >= end + sizeof(alc3::Front) && front <= b.size() &&
            checksum(b,front) == get<uint64_t>(b,128), "bad ALC front checksum");
    size_t pos = header;
    auto skip_name = [&] {
        pos += 4ull + get<uint32_t>(b,pos);
        require(pos <= end, "invalid collision name");
    };
    skip_name(); skip_name(); skip_name(); // algorithm, placement scheme, level
    pos += 40; // config
    const auto count = get<uint32_t>(b,pos);
    pos += 4;
    for (unsigned i = 0; i < count; ++i) {
        skip_name();
        require(pos+40 <= end, "bad source list");
        auto it = sources.find(get<Sha256Digest>(b,pos+8));
        require(it != sources.end() && it->second.original == get<uint64_t>(b,pos),
                "missing original UPK for " + file.string());
        put(b,pos,it->second.size);
        put(b,pos+8,it->second.digest);
        pos += 40;
    }
    // Older cooks appended this length-prefixed marker before 8-byte padding.
    const std::string marker = "kdop-u16-1";
    const size_t suffix = end >= pos+8 && !std::memcmp(b.data()+end-8,"MEVOL001",8) ? 8 : 0;
    end -= suffix;
    for (size_t pad = 0; pad < 8 && end >= pos+14+pad; ++pad) {
        const auto at = end-pad-14;
        if (get<uint32_t>(b,at) == marker.size() && !std::memcmp(b.data()+at+4,marker.data(),10)) {
            const size_t next = (at+7)&~size_t(7);
            std::fill(b.begin()+at,b.begin()+next,0);
            b.erase(b.begin()+next,b.begin()+end);
            front -= end-next;
            put(b,8,uint32_t(b.size()));
            put(b,12,uint32_t(next+suffix-header));
            put(b,next+suffix,uint32_t(front));
            break;
        }
        if (b[end-pad-1]) break;
    }
    put(b,128,checksum(b,front));
    save(out,b);
}

void strip_file(const fs::path& file, const fs::path& out, bool keep) {
    std::string why;
    auto pkg = Package::load_file(file, Package::Mode::kStream, &why);
    require(bool(pkg), file.string() + " " + why);
    save(out, compact(*pkg,keep));
}
} // namespace

int main(int argc, char** argv) try {
    fs::path input, output, alc;
    bool keys = false, keep = false, refresh = false;
    for (int i = 1; i < argc; ++i) {
        const std::string opt = argv[i];
        if (opt == "--in" && i+1 < argc) input = argv[++i];
        else if (opt == "--out" && i+1 < argc) output = argv[++i];
        else if (opt == "--keep-static-mesh") keep = true;
        else if (opt == "--refresh-only") refresh = true;
        else if (opt == "--rekey-alc") {
            keys = true;
            if (i+1 < argc && argv[i+1][0] != '-') alc = argv[++i];
        } else throw std::runtime_error("invalid option " + opt);
    }
    require(!input.empty() && !output.empty() && !fs::exists(fs::symlink_status(output)),
            "usage: me_strip_upk --in FILE|DIR --out NEW_PATH [--rekey-alc [DIR]] [--keep-static-mesh] [--refresh-only]");
    package_body_blob_enabled(false);
    if (fs::is_regular_file(input)) {
        require(!keys && !refresh, "use a directory for staged cooks");
        strip_file(input,output,keep);
        return 0;
    }
    input = fs::canonical(input);
    auto relative = fs::weakly_canonical(fs::absolute(output)).lexically_relative(input);
    require(!relative.empty() && *relative.begin() == "..", "output must be outside input");
    std::vector<fs::path> paths;
    for (const auto& entry : fs::recursive_directory_iterator(input))
        if (entry.is_regular_file()) paths.push_back(entry.path().lexically_relative(input));
    std::sort(paths.begin(),paths.end());
    if (!alc.empty()) {
        alc = fs::canonical(alc).lexically_relative(input);
        require(!alc.empty() && *alc.begin() != "..", "ALC directory must be under input");
    }
    Sources sources;
    std::map<fs::path,Sha256Digest> packages;
    Sha256 identity;
    for (auto& path : paths) {
        const auto dst = output/path;
        fs::create_directories(dst.parent_path());
        if (path.extension() != ".upk") continue;
        Sha256Digest digest;
        uint64_t n;
        require(sha256_file(input/path,&n,&digest), "cannot hash " + path.string());
        auto [it,added] = sources.try_emplace(digest);
        auto& src = it->second;
        if (added) {
            src.original = n;
            src.file = dst;
            if (refresh) fs::copy_file(input/path,dst);
            else strip_file(input/path,dst,keep);
            require(sha256_file(dst,&src.size,&src.digest), "cannot hash output");
        } else fs::copy_file(src.file,dst);
        packages[dst] = digest;
        identity.update(src.digest.data(),src.digest.size());
    }
    require(!packages.empty(), "no UPKs in stage");
    const auto id = sha256_hex(identity.digest());
    // A WSN1 path starts with the package name. Identical UPK bytes
    // under different names can share stripped bytes but need their own keys.
    std::map<std::pair<Sha256Digest, fs::path>, fs::path> cooked;
    for (const auto& [path,digest] : packages) {
        auto body = fs::path(path).replace_extension(".amb");
        auto [it,first] = cooked.emplace(std::make_pair(digest, path.filename()), body);
        if (!first) fs::copy_file(it->second,body);
        else {
            BodyCookInfo info;
            std::string why;
            if (!body_cook_package(path,id,"",body,true,&info,&why)) throw std::runtime_error(why);
        }
        require(bool(std::ofstream(path.parent_path()/"me-boot.id") << id << '\n'), "stamp");
    }
    for (auto& path : paths) {
        const auto dst = output/path;
        const auto ext = path.extension();
        if (ext == ".upk" || path.filename() == "me-boot.id") continue;
        if (ext == ".amb") {
            if (!fs::exists(dst)) {
                auto src = fs::path(path).replace_extension(".upk").filename();
                auto match = cooked.end();
                for (auto& [pkg,digest] : packages) if (pkg.filename() == src) {
                    require(match == cooked.end() || match->first.first == digest,"ambiguous " + src.string());
                    match = cooked.find({digest, src});
                }
                require(match != cooked.end(), "missing " + src.string());
                fs::copy_file(match->second,dst);
                std::ofstream(dst.parent_path()/"me-boot.id") << id << '\n';
            }
        } else if (ext == ".alc") {
            require(keys && (alc.empty() || alc == "." || path.parent_path() == alc), "use --rekey-alc for complete stage");
            rekey(input/path,dst,sources);
        } else if (path.filename() == "alc3.sources") {
            std::ofstream(dst) << '@' << body_blob_revision() << '\n';
            for (auto& [_,s] : sources)
                require(LevelCollisionSourceHashes::append_sample(dst,s.file,s.digest), "cannot sign sample");
        } else fs::copy_file(input/path,dst);
    }
    std::cout << packages.size() << " packages, " << sources.size() << " unique, id " << id << '\n';
} catch (const std::exception& e) {
    std::cerr << "me_strip_upk: " << e.what() << '\n';
    return 1;
}
