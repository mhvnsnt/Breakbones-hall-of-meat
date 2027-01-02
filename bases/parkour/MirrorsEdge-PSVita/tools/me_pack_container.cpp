#include "core/vfs.h"
#include "me_animation_pack.h"
#include "core/body_blob.h"
#include "core/cache_hash.h"
#include <lz4hc.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>

using namespace amr;
using namespace amr::vfs;
namespace fs = std::filesystem;
namespace {
void require(bool ok, const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}
struct Item {
    fs::path file;
    Sha256Digest digest;
    bool raw;
};
bool loose_path(const fs::path& path) {
    auto ext = normalize(path.extension());
    const auto top = normalize(*path.begin());
    return ext == ".mp4" || ext == ".flag" || ext == ".receipt" || ext == ".manifest" ||
           ext == ".mepak" || ext == ".vpk" || ext == ".log" || top == "save" ||
           top == "trial-save" || top == "frames" || top == "eboot.bin" || top == "flight.route";
}
void write_payload(Index& index, MpkPayload& p, const Item& item, std::ofstream& out) {
    std::ifstream in(item.file,std::ios::binary);
    require(bool(in),"cannot open " + item.file.string());
    std::vector<uint8_t> buf(block_size), packed(block_size);
    const auto at = uint64_t(out.tellp());
    const auto first = index.blocks.size();
    uint64_t stored = 0;
    for (uint64_t pos = 0; !item.raw && pos < p.raw; pos += block_size) {
        const int n = int(std::min<uint64_t>(block_size,p.raw-pos));
        require(bool(in.read(reinterpret_cast<char*>(buf.data()),n)),"short source");
        int bytes = LZ4_compress_HC(reinterpret_cast<char*>(buf.data()),
            reinterpret_cast<char*>(packed.data()),n,n,12);
        const auto* data = packed.data();
        if (!bytes || bytes*100 >= n*96) { bytes = n; data = buf.data(); }
        index.blocks.push_back({uint32_t(bytes),body_blob_crc32(data,bytes)});
        out.write(reinterpret_cast<const char*>(data),bytes);
        stored += bytes;
    }
    if (item.raw || stored*100 >= p.raw*96) {
        index.blocks.resize(first);
        p.stored = p.raw;
        out.seekp(at);
        in.clear();
        in.seekg(0);
        if (p.raw) out << in.rdbuf();
    } else {
        p.codec = p.flags = 1;
        p.first = uint32_t(first);
        p.count = uint16_t(index.blocks.size()-first);
        p.stored = stored;
    }
    p.offset = at;
    require(bool(out) && uint64_t(out.tellp()) == at+p.stored,"payload write");
}

void build(const fs::path& root, const fs::path& dest, bool verify) {
    require(fs::is_directory(root) && !fs::exists(fs::symlink_status(dest)) &&
            !fs::exists(fs::symlink_status(dest.string()+".tmp")), "use a fresh output file");
    std::vector<fs::path> paths;
    for (auto& f : fs::recursive_directory_iterator(root)) if (f.is_regular_file()) {
        auto path = f.path().lexically_relative(root);
        if (!loose_path(path)) paths.push_back(path);
    }
    std::sort(paths.begin(),paths.end());
    require(!paths.empty(),"empty input");
    std::map<Sha256Digest,uint32_t> ids;
    std::set<std::string> seen;
    std::vector<Item> items;
    Index index;
    uint64_t total = 0;
    for (auto& path : paths) {
        auto name = path.generic_string();
        const auto key = normalize(name);
        require(name.size() <= UINT16_MAX && seen.insert(key).second,"duplicate or long path: "+name);
        Item item{root/path,{},false};
        uint64_t n;
        require(sha256_file(item.file,&n,&item.digest) && n <= INT32_MAX,"cannot hash "+name);
        total += n;
        auto [it,added] = ids.emplace(item.digest,uint32_t(items.size()));
        if (added) {
            items.push_back(item);
            MpkPayload p{};
            p.raw = n;
            index.payloads.push_back(p);
        }
        const auto ext = normalize(path.extension());
        if (ext == ".amb" || ext == ".anp" || ext == ".vap" || ext == ".vtp") items[it->second].raw = true;
        index.entries.push_back({path_hash(key),uint32_t(index.paths.size()),uint16_t(name.size()),0,
                                 it->second,uint32_t(path_hash(normalize(path.parent_path())))});
        index.paths += name;
        index.paths += '\0';
    }
    std::stable_sort(index.entries.begin(),index.entries.end(),
                     [](auto& a,auto& b){ return a.hash < b.hash; });
    auto& h = index.header;
    h.entries = index.entries.size();
    h.payloads = items.size();
    h.strings = index.paths.size();
    // Reserve the largest possible index. Unused rows become zero padding
    // before the first payload, avoiding a second pass over the archive.
    for (auto& p : index.payloads) h.blocks += (p.raw+block_size-1)/block_size;
    const auto reserve = index.data_start();
    require(reserve <= 16*1024*1024,"index too large");
    const auto temp = dest.string()+".tmp";
    std::ofstream out(temp,std::ios::binary);
    out.exceptions(std::ios::failbit|std::ios::badbit);
    out.seekp(reserve);
    for (size_t i = 0; i < items.size(); ++i) {
        const uint64_t mask = items[i].raw && index.payloads[i].raw >= block_size ? 4095 : 63;
        out.seekp((uint64_t(out.tellp())+mask)&~mask);
        write_payload(index,index.payloads[i],items[i],out);
    }
    h.file_size = out.tellp();
    require(h.file_size <= INT32_MAX,"split this stage into smaller archives");
    h.blocks = index.blocks.size();
    h.payload_offset = index.data_start();
    h.crc = index.checksum();
    out.seekp(0);
    out.write(reinterpret_cast<const char*>(&h),sizeof h);
    auto table = [&](const auto& t) {
        if (!t.empty()) out.write(reinterpret_cast<const char*>(t.data()),t.size()*sizeof(t[0]));
    };
    table(index.entries); table(index.payloads); table(index.blocks); table(index.paths);
    out.close();
    fs::resize_file(temp,h.file_size);
    if (verify) {
        const auto view = temp+".view";
        require(!fs::exists(view) && mount_pack(temp,view),"cannot mount for verification");
        std::vector<uint8_t> buf(block_size);
        for (auto& e : index.entries) {
            const auto path = index.paths.substr(e.path_off,e.length);
            auto f = File::open(view+"/"+path);
            require(bool(f),"missing "+path);
            Sha256 sha;
            while (f->tell() < f->size()) {
                const auto n = f->read(buf.data(),buf.size());
                require(n > 0,"corrupt block: "+path);
                sha.update(buf.data(),n);
            }
            require(sha.digest() == items[e.payload].digest,"SHA-256 mismatch: "+path);
        }
        unmount_pack(temp);
    }
    fs::rename(temp,dest);
    std::cout << h.entries << " files, " << h.payloads << " payloads, " << h.blocks
              << " blocks, " << total << " -> " << h.file_size << " bytes\n";
}
} // namespace
int main(int argc, char** argv) try {
    if (argc == 4 && std::string(argv[1]) == "--animations") {
        const std::string mode = argv[2];
        require(mode == "shared" || mode == "chapter" || mode == "edge", "--animations shared|chapter|edge ROOT");
        cook_animations(argv[3], mode == "shared" ? AnimationSet::Shared :
                                 mode == "edge" ? AnimationSet::Edge : AnimationSet::Chapter);
        return 0;
    }
    fs::path root, dest;
    bool verify = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--root" && i+1 < argc) root = argv[++i];
        else if (arg == "--out" && i+1 < argc) dest = argv[++i];
        else if (arg == "--verify") verify = true;
        else throw std::runtime_error("invalid option "+arg);
    }
    require(!root.empty() && !dest.empty(),"me_pack_container --root DIR --out NEW.mepak [--verify]");
    build(root,dest,verify);
} catch (const std::exception& e) {
    std::cerr << "me_pack_container: " << e.what() << '\n';
    return 1;
}
