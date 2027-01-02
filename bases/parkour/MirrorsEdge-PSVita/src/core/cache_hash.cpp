#include "core/vfs.h"
#include "cache_hash.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
namespace amr {
namespace {
constexpr uint32_t p1=2654435761u, p2=2246822519u, p3=3266489917u,
                   p4=668265263u, p5=374761393u;
uint32_t rot(uint32_t x, unsigned n) { return (x << n) | (x >> (32-n)); }
uint32_t word(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
uint32_t seed(int lane) { return lane ? 0x9e3779b1u : 0; }
}
CacheHash::CacheHash() {
    for (int l=0;l<2;++l) {
        state_[l][0]=seed(l)+p1+p2; state_[l][1]=seed(l)+p2;
        state_[l][2]=seed(l); state_[l][3]=seed(l)-p1;
    }
}
void CacheHash::block(const uint8_t* p) {
    for (int l=0;l<2;++l) for (int i=0;i<4;++i)
        state_[l][i]=rot(state_[l][i]+word(p+i*4)*p2,13)*p1;
}
void CacheHash::update(const void* data, size_t n) {
    if (!n) return;
    const auto* p=static_cast<const uint8_t*>(data);
    size_+=n;
    if (tail_size_) {
        size_t take=std::min(n,16-tail_size_);
        std::memcpy(tail_+tail_size_,p,take); tail_size_+=take; p+=take; n-=take;
        if (tail_size_==16) { block(tail_); tail_size_=0; }
    }
    while (n>=16) { block(p); p+=16; n-=16; }
    if (n) { std::memcpy(tail_,p,n); tail_size_=n; }
}
uint64_t CacheHash::digest() const {
    uint64_t result=0;
    for (int l=0;l<2;++l) {
        uint32_t h=size_>=16 ? rot(state_[l][0],1)+rot(state_[l][1],7)+
            rot(state_[l][2],12)+rot(state_[l][3],18) : seed(l)+p5;
        h+=uint32_t(size_);
        size_t i=0;
        for (;i+4<=tail_size_;i+=4) h=rot(h+word(tail_+i)*p3,17)*p4;
        for (;i<tail_size_;++i) h=rot(h+tail_[i]*p5,11)*p1;
        h^=h>>15; h*=p2; h^=h>>13; h*=p3; h^=h>>16;
        result|=uint64_t(h)<<(l*32);
    }
    return result;
}
namespace {
uint32_t ror(uint32_t x, unsigned n) { return (x>>n)|(x<<(32-n)); }
constexpr uint32_t sha_k[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
}
void Sha256::block(const uint8_t* p) {
    uint32_t w[64];
    for(int i=0;i<16;++i) w[i]=uint32_t(p[i*4])<<24|uint32_t(p[i*4+1])<<16|
                                uint32_t(p[i*4+2])<<8|p[i*4+3];
    for(int i=16;i<64;++i) {
        uint32_t a=w[i-15],b=w[i-2];
        w[i]=w[i-16]+(ror(a,7)^ror(a,18)^(a>>3))+w[i-7]+(ror(b,17)^ror(b,19)^(b>>10));
    }
    uint32_t a=state_[0],b=state_[1],c=state_[2],d=state_[3],e=state_[4],f=state_[5],g=state_[6],h=state_[7];
    for(int i=0;i<64;++i) {
        uint32_t t1=h+(ror(e,6)^ror(e,11)^ror(e,25))+((e&f)^(~e&g))+sha_k[i]+w[i];
        uint32_t t2=(ror(a,2)^ror(a,13)^ror(a,22))+((a&b)^(a&c)^(b&c));
        h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    const uint32_t v[8]={a,b,c,d,e,f,g,h};
    for(int i=0;i<8;++i) state_[i]+=v[i];
}
void Sha256::update(const void* data, size_t n) {
    if (!n) return;
    const auto* p=static_cast<const uint8_t*>(data); size_+=n;
    while (n) {
        size_t take=std::min(n,64-tail_size_);
        std::memcpy(tail_+tail_size_,p,take);p+=take;n-=take;tail_size_+=take;
        if (tail_size_==64) {block(tail_);tail_size_=0;}
    }
}
Sha256Digest Sha256::digest() const {
    Sha256 copy=*this; uint64_t bits=size_*8; uint8_t padding[128]{}; padding[0]=128;
    size_t n=tail_size_<56 ? 56-tail_size_ : 120-tail_size_;
    for(int i=0;i<8;++i) padding[n+i]=uint8_t(bits>>(56-i*8));
    copy.update(padding,n+8); Sha256Digest result;
    for(int i=0;i<8;++i) for(int j=0;j<4;++j) result[i*4+j]=uint8_t(copy.state_[i]>>(24-j*8));
    return result;
}
bool sha256_file(const std::string& path,uint64_t* size,Sha256Digest* hash) {
    std::FILE* f=amr::vfs::open_stdio(path.c_str()); if (!f) return false;
    Sha256 h; uint64_t total=0; uint8_t buf[65536]; size_t n;
    while ((n=std::fread(buf,1,sizeof buf,f))!=0) {h.update(buf,n);total+=n;}
    bool ok=!std::ferror(f);std::fclose(f);*size=total;*hash=h.digest();return ok;
}
std::string sha256_hex(const Sha256Digest& hash) {
    const char* digits="0123456789abcdef"; std::string out;
    for(uint8_t b:hash) {out.push_back(digits[b>>4]);out.push_back(digits[b&15]);} return out;
}
bool cache_hash_file(const std::string& path, uint64_t* size, uint64_t* hash) {
    std::FILE* f=amr::vfs::open_stdio(path.c_str());
    if (!f) return false;
    CacheHash h; uint64_t total=0; uint8_t buf[65536];
    size_t n;
    while ((n=std::fread(buf,1,sizeof buf,f))!=0) { h.update(buf,n); total+=n; }
    bool ok=!std::ferror(f); std::fclose(f);
    *size=total; *hash=h.digest(); return ok;
}
}  // namespace amr
