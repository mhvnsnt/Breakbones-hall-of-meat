#include "core/vfs.h"
#include "core/native_thread.h"
#include "engine_clock.h"
#include "core/thread_layout.h"
#include "async_level_loader.h"
#include "cache_hash.h"
#include "collision_instanced.h"
#include "activation_bundle.h"
#include "package.h"
#include "detmath.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <sys/stat.h>
#ifdef __vita__
#include <psp2/kernel/error.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif
namespace amr {
namespace {
uint64_t clock_us() {
    // Do not touch perf::now_calls, which belongs to the game owner.
    return engine_clock_us();
}
uint32_t word(const uint8_t* p) {
    return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
}
bool safe(const std::string& s) {
    return !s.empty() && s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-. ")==std::string::npos &&
           s.find("..") == std::string::npos && s.find(' ')==std::string::npos;
}
bool file_size(const std::string& p,uint64_t n) {
    uint64_t size;
    return vfs::stat_size(p,&size) && size == n;
}
class CollisionFile {
public:
    explicit CollisionFile(const char* path) : file_(path ? vfs::File::open(path) : nullptr) {}
    explicit operator bool() const { return bool(file_); }
    CollisionFile(const CollisionFile&) = delete;
    CollisionFile& operator=(const CollisionFile&) = delete;
    bool exact(uint8_t* dst, size_t count) {
        while (count) {
            const auto got = read(dst, count);
            if (got <= 0 || size_t(got) > count) return false;
            dst += got;
            count -= size_t(got);
        }
        return true;
    }
    bool eof() {
        uint8_t extra;
        return read(&extra, 1) == 0;
    }
    uint64_t bytes = 0, calls = 0, read_us = 0;
private:
    int64_t read(uint8_t* dst, size_t count) {
        const auto start = clock_us();
        const auto n = file_->read(dst,count);
        const auto got = !n && file_->tell() < file_->size() ? -1 : int64_t(n);
        read_us += clock_us() - start;
        ++calls;
        if (got > 0) bytes += uint64_t(got);
        return got;
    }
    std::unique_ptr<vfs::File> file_;
};
class Signal {
public:
#ifdef __vita__
    Signal() {id=sceKernelCreateSema("amr_load",0,0,1,nullptr);if(id<0)throw std::runtime_error("loader semaphore");}
    ~Signal(){sceKernelDeleteSema(id);}
    void post(){sceKernelSignalSema(id,1);}
    void wait(){sceKernelWaitSema(id,1,nullptr);}
    SceUID id;
#else
    void post(){std::lock_guard<std::mutex> lock(m);ready=true;cv.notify_one();}
    void wait(){std::unique_lock<std::mutex> lock(m);cv.wait(lock,[&]{return ready;});ready=false;}
    std::mutex m;std::condition_variable cv;bool ready=false;
#endif
};
std::string digest(const std::vector<uint8_t>& key) {
    Sha256 h;h.update(key.data(),key.size());std::string s;
    for(uint8_t c:h.digest()){s+="0123456789abcdef"[c>>4];s+="0123456789abcdef"[c&15];}return s;
}

constexpr size_t kSourceChunk = 64 * 1024;
#ifdef __vita__
// A signal is only a wakeup hint. The atomic count owns the slot. On a
// kernel error, both sides can still observe progress and shut down safely.
class HashSignal {
    Signal gate_;
    std::atomic<bool> polling_{false};
public:
    void post() {
        const int rc = sceKernelSignalSema(gate_.id, 1);
        // A notification can already be queued if the waiter saw the
        // completed slot before sleeping.
        if (rc < 0 && rc != int(SCE_KERNEL_ERROR_SEMA_OVF)) polling_.store(true);
    }
    void wait() {
        if (!polling_.load()) {
            SceUInt timeout = 50000;
            const int rc = sceKernelWaitSema(gate_.id, 1, &timeout);
            if (rc >= 0 || rc == int(SCE_KERNEL_ERROR_WAIT_TIMEOUT)) return;
            polling_.store(true);
        }
        sceKernelDelayThread(100);
    }
};
#else
using HashSignal = Signal;
#endif

// The owner keeps reading the original descriptor. Only the SHA-256 update
// moves off-thread. The worker borrows one buffer while the owner fills the
// other, then hands it back before the next submission. No hash tree or
// digest shortcuts: all bytes are consumed once, in file order.
class SourceHashWorker {
    HashSignal wake_, done_;
    Sha256& sha_;
    uint8_t alternate_[kSourceChunk];
    uint8_t* block_ = alternate_;
    std::atomic<size_t> count_{0};
    uint64_t sha_us_ = 0;
    static constexpr size_t stop = size_t(-1);
    void loop() {
        for (;;) {
            wake_.wait();
            const auto count = count_.load(std::memory_order_acquire);
            if (count == stop) return;
            if (!count) continue;
            const auto start = clock_us();
            sha_.update(block_, count);
            sha_us_ += clock_us() - start;
            count_.store(0, std::memory_order_release);
            done_.post();
        }
    }
#ifdef __vita__
    SceUID thread_ = -1;
    bool attached_ = false;
    void join() {
        // Never free borrowed buffers or the semaphores under a live thread.
        if (sceKernelWaitThreadEnd(thread_, nullptr, nullptr) < 0) std::abort();
        sceKernelDeleteThread(thread_);
    }
    static int entry(SceSize, void* arg) {
        auto& self = **static_cast<SourceHashWorker**>(arg);
        auto* slot = static_cast<void* const*>(vitasdk_get_pthread_data(0));
        // Handshake before reading any bytes: if TLS setup fails the owner
        // can join this thread and use serial SHA-256 on the same descriptor.
        const bool ok = detail::attach_native_pte(slot, pte_osInit, pthread_self);
        self.attached_ = ok;
        self.count_.store(0, std::memory_order_release);
        self.done_.post();
        if (!ok) return -1;
        NativeThreadScope cleanup(release_native_tls);
        self.loop();
        return 0;
    }
#else
    std::thread thread_;
#endif
public:
    explicit SourceHashWorker(Sha256& sha) : sha_(sha) {
#ifdef __vita__
        // Same user core and low priority as the ALC loader. There is no
        // dependency on the reserved fourth core or the render owner.
        thread_ = create_thread(ThreadRole::SourceHash, entry, 64*1024);
        if (thread_ < 0) throw std::runtime_error("collision hash thread unavailable");
        auto* self = this;
        count_.store(stop, std::memory_order_relaxed); // non-empty until TLS handshake
        if (sceKernelStartThread(thread_, sizeof self, &self) < 0) {
            sceKernelDeleteThread(thread_);
            throw std::runtime_error("collision hash thread start");
        }
        drain();
        if (!attached_) {
            join();
            throw std::runtime_error("collision hash TLS unavailable");
        }
#else
        thread_ = std::thread([this] { loop(); });
#endif
    }
    uint64_t drain() {
        while (count_.load(std::memory_order_acquire) != 0) done_.wait();
        return sha_us_;
    }
    uint8_t* submit(uint8_t* block, size_t count) {
        drain();
        auto* next = block_;
        block_ = block;
        count_.store(count, std::memory_order_release);
        wake_.post();
        return next;
    }
    ~SourceHashWorker() {
        drain();
        count_.store(stop, std::memory_order_release);
        wake_.post();
#ifdef __vita__
        join();
#else
        thread_.join();
#endif
    }
};
}

bool CollisionSourceRead::run(const std::function<int64_t(uint8_t*,size_t)>& read,
                              uint64_t expected, bool allow_pipeline) {
    *this = {};
    Sha256 sha;
    uint8_t first[kSourceChunk];
    auto* block = first;
    std::unique_ptr<SourceHashWorker> worker;
    const auto start = clock_us();
    // At least sixteen full chunks amortize setup. Receipt hits don't call
    // this routine, so warm loads reserve neither a worker nor extra memory.
    if (allow_pipeline && expected >= 16 * kSourceChunk) {
        try {
            worker = std::make_unique<SourceHashWorker>(sha);
        } catch (const std::exception&) {
            // Setup failed before the first read. Keep the synchronous path.
        }
    }
    pipelined = bool(worker);
    for (;;) {
        const auto read_start = clock_us();
        const int64_t n = read(block, kSourceChunk);
        io_us += clock_us() - read_start;
        if (n < 0 || uint64_t(n) > kSourceChunk || uint64_t(n) > expected - bytes) return false;
        if (!n) break;
        bytes += uint64_t(n);
        if (worker) {
            block = worker->submit(block, size_t(n));
        } else {
            const auto update_start = clock_us();
            sha.update(block, size_t(n));
            sha_us += clock_us() - update_start;
        }
    }
    if (bytes != expected) return false;
    if (worker) {
        sha_us = worker->drain();
        worker.reset();
    }
    const auto final_start = clock_us();
    digest = sha.digest();
    const auto end = clock_us();
    sha_us += end - final_start;
    // Effective overlap after all setup, synchronization and teardown costs.
    if (pipelined && sha_us + io_us > end - start) overlap_us = sha_us + io_us - (end - start);
    return true;
}

struct AsyncLevelLoader::Impl {
    Signal wake,done;
    std::atomic<bool> stop{false},completed{false},published{false};
    bool pending=false, cancelled=false;
    std::string directory,packages,coalesced,level,file;
    size_t expected=0;
    unsigned format;
    bool verify_corners;
    Result result;
    BundleConfig bundles=bundle_config();
    uint64_t previous_finish=0, busy_declines=0;
#ifndef __vita__
    unsigned delay_us=0;
#endif
#ifdef __vita__
    SceUID thread=-1;
    static int entry(SceSize,void* arg){NativeThreadScope cleanup;(**static_cast<Impl**>(arg)).loop();return 0;}
#else
    std::thread thread;
#endif
    Impl(std::string d,std::string p,std::string c,unsigned f,bool verify)
        :directory(std::move(d)),packages(std::move(p)),coalesced(std::move(c)),format(f),verify_corners(verify) {
#ifdef __vita__
        // Lower priority than game/render. Core 2 is the third supported user
        // core; no dependency on the reserved fourth core. Skin lanes may contend.
        // User priorities are 64..191: default (160) + 0x20 = 192 is rejected on
        // hardware (DS kit, 2026-11-16 03:16), so stay at default + 0x10 (176).
        thread=create_thread(ThreadRole::LevelRead,entry,256*1024);
        if(thread<0)throw std::runtime_error("loader thread unavailable: sceKernelCreateThread rc "+std::to_string(int(thread)));
        auto self=this;
        if(sceKernelStartThread(thread,sizeof self,&self)<0){sceKernelDeleteThread(thread);throw std::runtime_error("loader thread start");}
#else
        if(const char* delay=std::getenv("AMR_ASYNC_DELAY_US"))
            delay_us=unsigned(std::min(500000,std::max(0,std::atoi(delay))));
        thread=std::thread([this]{loop();});
#endif
    }
    void wait(){if(pending){done.wait();while(!completed.load(std::memory_order_acquire)){}pending=false;}}
    ~Impl(){wait();stop.store(true,std::memory_order_release);wake.post();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread,nullptr,nullptr);sceKernelDeleteThread(thread);
#else
        thread.join();
#endif
    }
    void read() {
        const uint64_t begin=clock_us();
        const std::string path=directory+"/"+file;
        CollisionFile f(bundles.enabled ? nullptr : path.c_str());
        BundleImage image;std::string bundle_error;
        IoCounters bundle_io;
        if(bundles.enabled && !bundle_load('c',level,expected,&image,&bundle_error,bundles,bundle_io))
            throw std::runtime_error("collision bundle REQUIRED: "+bundle_error);
        uint8_t h[160];
        if(image.data){if(image.size<160)throw std::runtime_error("bundle collision size");std::memcpy(h,image.data.get(),160);}
        if((!image.data && (!f || !f.exact(h, sizeof h))) || std::memcmp(h,format==3 ? "ALC3" : "ALC1",4) || 
           (!alc3::valid_version(format, word(h+4)) && !(format==3 && alc3::old_solids(word(h+4)))) || word(h+8)!=expected)
            throw std::runtime_error("async collision header/size");
        uint32_t nk=word(h+12),ng=word(h+24);
        const uint64_t resident=(uint64_t(expected)+alignof(void*)-1)/alignof(void*)*alignof(void*)+uint64_t(ng)*CollisionGeometry::native_group_size();
        const uint64_t validation_scratch = format==3 ?
            uint64_t(word(h+136))*4 + (uint64_t(word(h+20))+7)/8 + 8192 : 0;
        const uint64_t corner_scratch=verify_corners && format==3 ? 2*uint64_t(word(h+140)) : 0;
        if(nk<8 || nk>2*1024*1024 || uint64_t(nk)+160>expected ||
           resident+uint64_t(nk)*2+65536+std::max(validation_scratch,corner_scratch)>kBudget)
            throw std::runtime_error("async collision memory budget/counts");
        std::vector<uint8_t> key(nk);
        if(image.data){if(image.size<160+uint64_t(nk))throw std::runtime_error("bundle collision key size");std::memcpy(key.data(),image.data.get()+160,nk);}
        if((!image.data && !f.exact(key.data(), nk)) || file!=level+"-"+digest(key)+".alc")
            throw std::runtime_error("async collision key identity");
        size_t at=0;
        auto u32=[&](){if(at+4>key.size())throw std::runtime_error("async key truncated");auto n=word(key.data()+at);at+=4;return n;};
        auto text=[&](){uint32_t n=u32();if(n>key.size()-at)throw std::runtime_error("async key text");std::string s(reinterpret_cast<const char*>(key.data()+at),n);at+=n;return s;};
        auto source_size=[&](){uint64_t n=u32();n|=uint64_t(u32())<<32;if(at+32>key.size())throw std::runtime_error("async source digest");at+=32;return n;};
        const auto algorithm = text();
        const uint32_t version = word(h+4);
        const bool known = format != 3 ? algorithm == "level-collision-1" :
            version == alc3::kSolidsVersion ? algorithm == alc3::kSolidsAlgorithm || algorithm == alc3::kSolidsTerrainAlgorithm :
            algorithm == (version == alc3::kTerrainVersion ? alc3::kTerrainAlgorithm : "level-collision-3");
        if(format == 3 && alc3::old_solids(version))throw std::runtime_error("async collision of " + level + " was cooked as version " + std::to_string(version) + ", this program needs version " + std::to_string(alc3::kSolidsVersion) + ": cook the chapter again");
        if(!known || text()!=level)throw std::runtime_error("async key algorithm/level");
        uint64_t config_bytes=source_size();
        if(coalesced.empty() ? config_bytes!=0 : !file_size(coalesced,config_bytes))
            throw std::runtime_error("async config size");
        uint32_t count=u32();if(count>1024)throw std::runtime_error("async source count");
        for(uint32_t i=0;i<count;++i) {
            auto name=text();auto n=source_size();
            if(!safe(name) || !file_size(packages+"/"+name+".upk",n))throw std::runtime_error("async source size: "+name);
            result.sources.push_back(name);
        }
        uint64_t alloc_us = 0;
        if (!image.data) {
            const auto alloc_begin = clock_us();
            std::unique_ptr<uint8_t[]> bytes(new uint8_t[size_t(resident)]);
            alloc_us = clock_us() - alloc_begin;
            std::memcpy(bytes.get(),h,sizeof h);
            std::memcpy(bytes.get()+sizeof h,key.data(),key.size());
            size_t at=sizeof h+key.size();
            while (at<expected) {
                const size_t count=std::min(expected-at,size_t(64*1024));
                if (!f.exact(bytes.get()+at, count))
                    throw std::runtime_error("async collision payload truncated");
                at+=count;
            }
            if (!f.eof())
                throw std::runtime_error("async collision payload size");
            image={std::move(bytes),expected,size_t(resident)};
        }
        const uint64_t image_done=clock_us();
        auto g=std::make_unique<CollisionGeometry>();std::string error;
        if(!g->prepare_level_cooked(path,key,&error,&result.cost,std::move(image.data),image.size,image.capacity,format))throw std::runtime_error(error);
        result.cost.read_allocate_us+=image_done-begin;
        result.cost.image_alloc_us = alloc_us;
        result.cost.image_read_us = f.read_us;
        result.cost.image_bytes = f.bytes;
        result.cost.image_reads = f.calls;
        if (verify_corners && format==3) {
            const auto corner_start=clock_us();
            if (!g->instanced_corner_hash(result.stored_corners,result.computed_corners,result.contains_corners,&error))
                throw std::runtime_error(error);
            result.corners_us=clock_us()-corner_start;
        }
        if(stop.load(std::memory_order_acquire))return;
        result.geometry=std::move(g);result.key=std::move(key);result.prepare_us=clock_us()-begin;
    }
    void loop() {
        detmath::configure_fp();
        for(;;) {
            wake.wait();if(stop.load(std::memory_order_acquire))break;
            if(!published.exchange(false,std::memory_order_acquire))continue;
#ifndef __vita__
            if(delay_us)std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
#endif
            result.start_us=clock_us(); result.idle_us=previous_finish ? result.start_us-previous_finish : 0;
            try{read();}catch(const std::exception& e){result.error=e.what();}catch(...){result.error="async loader exception";}
            result.finish_us=clock_us(); previous_finish=result.finish_us;
            completed.store(true,std::memory_order_release);done.post();
        }
    }
};
AsyncLevelLoader::AsyncLevelLoader(const std::string& directory,const std::string& packages,
                                 const std::string& coalesced,const std::string& pack_id,unsigned format,
                                 bool verify_corners) {
    // The catalog is only a locator. The owner independently verifies the
    // exact runtime key before any prepared geometry becomes resident.
    std::unique_ptr<FILE,decltype(&std::fclose)> f(amr::vfs::open_stdio((directory+"/async.idx").c_str()),std::fclose);
    auto fail=[&](const char* e){error_=e;};
    if(!f){fail("async catalog absent");return;}
    char line[1024];
    auto get=[&](){if(!std::fgets(line,sizeof line,f.get()))return std::string();std::string s(line);if(!s.empty()&&s.back()=='\n')s.pop_back();return s;};
    if(get()!="AMR-ASYNC-COLLISION-1" || pack_id.size()!=64 || get()!=pack_id){fail("async catalog pack identity");return;}
    const std::string catalog_digest=get();
    if(catalog_digest.size()!=64){fail("async catalog checksum missing");return;}
    std::vector<uint8_t> catalog_bytes;
    while(true) {
        std::string row=get();if(row.empty())break;
        catalog_bytes.insert(catalog_bytes.end(),row.begin(),row.end());catalog_bytes.push_back('\n');
        char name[256],file[512],tail;unsigned long long bytes=0;
        if(entries_.size()>=128 || std::sscanf(row.c_str(),"%255s %511s %llu %c",name,file,&bytes,&tail)!=3 ||
           !safe(name)||!safe(file)||bytes<160||bytes>kBudget || !entries_.emplace(name,std::make_pair(file,size_t(bytes))).second) {
            fail("async catalog row/budget");return;
        }
    }
    if(entries_.empty()){fail("async catalog empty");return;}
    if(digest(catalog_bytes)!=catalog_digest){fail("async catalog checksum");return;}
    impl_=std::make_unique<Impl>(directory,packages,coalesced,format,verify_corners);
}
AsyncLevelLoader::~AsyncLevelLoader()=default;
bool AsyncLevelLoader::prefetch(const std::string& level, bool demand) {
#ifndef __vita__
    if (!demand) if (const char* enabled = std::getenv("AMR_ASYNC_PREFETCH"))
        if (std::string(enabled) == "0") return false;
#endif
    if(!impl_)return false;
    if(impl_->pending && impl_->cancelled && impl_->completed.load(std::memory_order_acquire)) {
        impl_->wait();impl_->result={};
    }
    // A completed speculative payload for another level must not monopolize
    // the slot while the owner prepares its current demand. Never wait here.
    if(demand && impl_->pending && impl_->level!=level && impl_->completed.load(std::memory_order_acquire)) {
        impl_->wait(); impl_->result={};
    }
    if(impl_->pending){++impl_->busy_declines;return false;}
    auto it=entries_.find(level);if(it==entries_.end())return false;
    impl_->result={};impl_->result.request_us=clock_us();impl_->level=level;impl_->file=it->second.first;impl_->expected=it->second.second;
    impl_->pending=true;impl_->cancelled=false;impl_->completed.store(false,std::memory_order_relaxed);impl_->published.store(true,std::memory_order_release);impl_->wake.post();return true;
}
AsyncLevelLoader::Result AsyncLevelLoader::take(const std::string& level) {
    if(!impl_){Result r;r.error=error_;return r;}
    if(impl_->pending && (impl_->level!=level || impl_->cancelled)){impl_->wait();impl_->result={};}
    if(!impl_->pending && !prefetch(level, true)){Result r;r.error="async catalog level absent: "+level;return r;}
    const uint64_t begin=clock_us();impl_->wait();Result result=std::move(impl_->result); result.take_us=begin; result.overlap_us=begin > result.start_us ? std::min(begin,result.finish_us)-result.start_us : 0; result.busy_declines=impl_->busy_declines; impl_->busy_declines=0;result.wait_us=clock_us()-begin;return result;
}
void AsyncLevelLoader::cancel(const std::string& level) {
    // Nonblocking logical cancellation; no published objects can outlive unload.
    if(impl_ && impl_->pending && impl_->level==level)impl_->cancelled=true;
}
}
