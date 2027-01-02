#include "activation_bundle.h"
#include "engine_clock.h"
#include "package_load_context.h"
#include "cache_hash.h"
#include "lz_block.h"
#include <zstd.h>
#ifndef __vita__
#include <lz4hc.h>
#endif
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <mutex>
#include <sys/stat.h>

namespace amr {
namespace {
std::mutex notes_mutex;
std::vector<std::string> notes;
constexpr size_t block_size=65536, window_size=256*1024, budget=32*1024*1024;
uint64_t clock_us() { return engine_clock_us(); }
std::string digest(const std::string& s) { Sha256 h; h.update(s.data(),s.size()); return sha256_hex(h.digest()); }
bool safe(const std::string& s) { return !s.empty() && s.size()<256 && s.find_first_not_of(
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")==std::string::npos; }
void put(std::vector<uint8_t>& v,uint32_t n) { for(int i=0;i<4;++i)v.push_back(uint8_t(n>>(i*8))); }
void set(std::vector<uint8_t>& v,size_t at,uint32_t n) { for(int i=0;i<4;++i)v[at+i]=uint8_t(n>>(i*8)); }
// One forward-only media stream. The final EOF pull may be shorter than 256KiB.
struct Input {
    std::unique_ptr<FILE,decltype(&std::fclose)> file;
    std::vector<uint8_t> window=std::vector<uint8_t>(window_size);
    size_t at=0, end=0; BundleImage& image;
    IoCounters& io;
    std::string filename;
    Input(const std::string& p, BundleImage& i, IoCounters& io)
        : file(std::fopen(p.c_str(),"rb"),std::fclose), image(i), io(io), filename(p.substr(p.find_last_of("/\\:") + 1)) {
        if(file)std::setvbuf(file.get(),nullptr,_IONBF,0);
    }
    bool read(void* dst,size_t n) {
        auto* p=static_cast<uint8_t*>(dst);
        while(n) {
            if(at==end) { if(!file)return false;const auto begin=clock_us();end=std::fread(window.data(),1,window.size(),file.get());
                package_account_read(io, end,clock_us()-begin,filename.c_str());
                at=0;image.bytes+=end;++image.reads;if(!end)return false; }
            size_t take=std::min(n,end-at);std::memcpy(p,window.data()+at,take);at+=take;p+=take;n-=take;
        } return true;
    }
};
}
uint32_t bundle_word(const uint8_t* p) { return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24; }
BundleConfig bundle_config(){return owner_package_context().bundles;}
void bundle_config(BundleConfig c){owner_package_context().bundles = std::move(c);}

static bool bundle_read(const std::string& path, const std::string& key, BundleImage* out,
                        std::string* error, IoCounters& io) {
    *out={};auto fail=[&](const char* why){out->data.reset();if(error)*error=why;return false;};
    Input input(path, *out, io);uint8_t first[40];
    if(!input.read(first,sizeof first) || std::memcmp(first,"ABN1",4) || bundle_word(first+4)!=1)return fail("ABN1 header/version");
    uint32_t codec=bundle_word(first+8), raw=bundle_word(first+12), reserve=bundle_word(first+16),
        count=bundle_word(first+20), nk=bundle_word(first+24), total=bundle_word(first+28), crc=bundle_word(first+32);
    struct stat st{};
    if((codec!=1&&codec!=2) || !raw || uint64_t(raw)+reserve+window_size+block_size>budget ||
       count!=(uint64_t(raw)+block_size-1)/block_size || nk!=key.size() || nk>1024 ||
       stat(path.c_str(),&st) || uint64_t(st.st_size)!=total || total>budget || bundle_word(first+36)!=0)
        return fail("ABN1 lengths/budget");
    const size_t header=40+nk+size_t(count)*16;
    if(header>total)return fail("ABN1 index size");
    std::vector<uint8_t> h(header);std::memcpy(h.data(),first,40);
    if(!input.read(h.data()+40,header-40))return fail("ABN1 truncated index");
    set(h,32,0);
    if(body_blob_crc32(h.data(),h.size())!=crc || std::memcmp(h.data()+40,key.data(),nk))return fail("ABN1 identity/index CRC");
    uint64_t stored=header;
    for(size_t i=0;i<count;++i) {
        const auto* b=h.data()+40+nk+i*16;uint32_t n=bundle_word(b), s=bundle_word(b+4);
        if(n!=std::min(block_size,size_t(raw)-i*block_size) || !s || s>n)return fail("ABN1 block lengths");stored+=s;
    }
    if(stored!=total)return fail("ABN1 file length");
    out->data.reset(new uint8_t[size_t(raw)+reserve]);out->size=raw;out->capacity=size_t(raw)+reserve;out->key=key;
    std::vector<uint8_t> packed(block_size);
    for(size_t i=0;i<count;++i) {
        const auto* b=h.data()+40+nk+i*16;uint32_t n=bundle_word(b), s=bundle_word(b+4);
        if(!input.read(packed.data(),s) || body_blob_crc32(packed.data(),s)!=bundle_word(b+8))return fail("ABN1 block CRC/read");
        auto* dst=out->data.get()+i*block_size;const auto start=clock_us();bool ok=true;
        if(s==n)std::memcpy(dst,packed.data(),n);
        else if(codec==1)ok=lz4_block_decode(packed.data(),s,dst,n);
        else {auto got=ZSTD_decompress(dst,n,packed.data(),s);ok=!ZSTD_isError(got)&&got==n;}
        out->decode_us+=clock_us()-start;
        if(!ok || body_blob_crc32(dst,n)!=bundle_word(b+12))return fail("ABN1 decoded CRC/codec");
    }
    return true;
}
bool bundle_read(const std::string& path, const std::string& key, BundleImage* out, std::string* error) {
    return bundle_read(path, key, out, error, owner_package_context().io);
}
bool bundle_load(char kind, const std::string& name, uint64_t source_size,
                 BundleImage* image, std::string* error) {
    auto& owner = owner_package_context();
    return bundle_load(kind, name, source_size, image, error, owner.bundles, owner.io);
}
bool bundle_load(char kind, const std::string& name, uint64_t source_size,
                 BundleImage* image, std::string* error, const BundleConfig& config, IoCounters& io) {
    *image={};
    auto fail=[&](const char* why){if(error)*error=why;return false;};
    if(!config.enabled || !safe(name))return fail("disabled/unsafe name");
    std::unique_ptr<FILE,decltype(&std::fclose)> f(std::fopen((config.directory+"/bundles.idx").c_str(),"rb"),std::fclose);
    if(!f)return fail("catalog absent");
    char data[65537];const auto begin=clock_us();size_t n=std::fread(data,1,sizeof data,f.get());
    package_account_read(io, n,clock_us()-begin,"bundles.idx");
    if(n>=sizeof data)return fail("catalog budget");
    std::istringstream input(std::string(data,n));std::string magic,id,hash,line,rows;
    std::getline(input,magic);std::getline(input,id);std::getline(input,hash);
    if(magic!="AMR-ACTIVATION-1" || id.size()!=64 || id!=config.pack_id)return fail("catalog pack identity");
    std::string found, found_key;size_t entries=0;
    while(std::getline(input,line)) {
        rows+=line+'\n';std::istringstream row(line);char k;std::string level,file,key,extra;uint64_t bytes;
        if(++entries>256 || !(row>>k>>level>>file>>bytes>>key) || row>>extra || !safe(level) ||
           (k!='p'&&k!='c') || file!=level+"-"+k+"-"+digest("activation-bundle-1\n"+std::string(1,k)+"\n"+level+"\n"+std::to_string(bytes)+"\n"+key)+".abn" || key.size()!=64 ||
           key.find_first_not_of("0123456789abcdef")!=std::string::npos)return fail("catalog row");
        if(k==kind&&level==name) {
            if(!found.empty() || bytes!=source_size)return fail("catalog duplicate/source size");
            found=file;found_key=key;
        }
    }
    if(digest(rows)!=hash)return fail("catalog checksum");
    if(found.empty())return fail("catalog level absent");
    const std::string key="activation-bundle-1\n"+std::string(1,kind)+"\n"+name+"\n"+std::to_string(source_size)+"\n"+found_key;
    bool ok=bundle_read(config.directory+"/"+found,key,image,error,io);
    image->bytes+=n;image->reads+=1;
    if(ok)bundle_note("load bundle " + std::string(1,kind) + " " + name +
        " raw="+std::to_string(image->size)+" card="+std::to_string(image->bytes)+
        " reads="+std::to_string(image->reads)+" decode_us="+std::to_string(image->decode_us));
    return ok;
}
void bundle_note(std::string line) {
    std::lock_guard<std::mutex> lock(notes_mutex);
    notes.push_back(std::move(line));
}
std::vector<std::string> bundle_diagnostics() {
    std::lock_guard<std::mutex> lock(notes_mutex);
    std::vector<std::string> result;
    result.swap(notes);
    return result;
}
bool bundle_write(const std::string& source,char kind,const std::string& name,const std::vector<uint8_t>& raw,
                  uint32_t reserve,const std::string& directory,std::string* row,std::string* error) {
#ifdef __vita__
    if(error)*error="host-only encoder";return false;
#else
    auto fail=[&](const char* why){if(error)*error=why;return false;};
    uint64_t size=0;Sha256Digest sha;
    if(!safe(name)||(kind!='p'&&kind!='c')||!sha256_file(source,&size,&sha)||raw.empty()||raw.size()+reserve+window_size+block_size>budget)return fail("cook source/budget");
    const auto key="activation-bundle-1\n"+std::string(1,kind)+"\n"+name+"\n"+std::to_string(size)+"\n"+sha256_hex(sha);
    size_t count=(raw.size()+block_size-1)/block_size;
    std::vector<uint8_t> h;h.insert(h.end(),{'A','B','N','1'});put(h,1);put(h,kind=='p'?1:2);put(h,uint32_t(raw.size()));
    put(h,reserve);put(h,uint32_t(count));put(h,uint32_t(key.size()));put(h,0);put(h,0);put(h,0);
    h.insert(h.end(),key.begin(),key.end());std::vector<uint8_t> payload,packed;
    for(size_t at=0;at<raw.size();at+=block_size) {
        const size_t n=std::min(block_size,raw.size()-at);const uint8_t* p=raw.data()+at;
        if(kind=='p'){packed.resize(LZ4_compressBound(int(n)));int got=LZ4_compress_HC(reinterpret_cast<const char*>(p),reinterpret_cast<char*>(packed.data()),int(n),int(packed.size()),12);if(!got)return fail("LZ4HC encode");packed.resize(size_t(got));}
        else {packed.resize(ZSTD_compressBound(n));auto got=ZSTD_compress(packed.data(),packed.size(),p,n,3);
            if(ZSTD_isError(got))return fail("zstd encode");packed.resize(got);}
        bool compressed=packed.size()<n;const auto* bytes=compressed?packed.data():p;size_t stored=compressed?packed.size():n;
        put(h,uint32_t(n));put(h,uint32_t(stored));put(h,body_blob_crc32(bytes,stored));put(h,body_blob_crc32(p,n));
        payload.insert(payload.end(),bytes,bytes+stored);
    }
    set(h,28,uint32_t(h.size()+payload.size()));set(h,32,body_blob_crc32(h.data(),h.size()));
    const auto file=name+"-"+kind+"-"+digest(key)+".abn";
    std::unique_ptr<FILE,decltype(&std::fclose)> f(std::fopen((directory+"/"+file+".part").c_str(),"wb"),std::fclose);
    if(!f||std::fwrite(h.data(),1,h.size(),f.get())!=h.size()||std::fwrite(payload.data(),1,payload.size(),f.get())!=payload.size())return fail("cook write");
    if(std::fclose(f.release()) || std::rename((directory+"/"+file+".part").c_str(),(directory+"/"+file).c_str()))return fail("cook publish");
    *row=std::string(1,kind)+" "+name+" "+file+" "+std::to_string(size)+" "+sha256_hex(sha);return true;
#endif
}
}
