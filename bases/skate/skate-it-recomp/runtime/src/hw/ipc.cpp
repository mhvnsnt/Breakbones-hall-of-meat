// IOS IPC emulation. The SDK's IPC/IOS client code is recompiled unchanged;
// requests arrive through the Hollywood IPC registers and are answered by the
// high-level device implementations below.
#include "ipc.h"

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "../log.h"
#include "../memory.h"
#include "hw.h"

namespace fs = std::filesystem;
extern volatile uint32_t g_irq_pending;

namespace ipc {

Config config;

enum Cmd : uint32_t { OPEN = 1, CLOSE = 2, READ = 3, WRITE = 4, SEEK = 5, IOCTL = 6, IOCTLV = 7, REPLY = 8 };

constexpr int32_t IPC_SUCCESS = 0, IPC_EACCES = -1, IPC_EEXIST = -2, IPC_EINVAL = -4, IPC_ENOENT = -6;
constexpr int32_t FS_EINVAL = -101, FS_EACCESS = -102, FS_EEXIST = -105, FS_ENOENT = -106;
constexpr uint32_t IRQ_IPC = 1u << 30;

// ---------------- request helpers ----------------
struct Request {
    uint32_t addr;  // physical
    uint32_t cmd() const { return mem::pr32(addr); }
    uint32_t fd() const { return mem::pr32(addr + 8); }
    uint32_t arg(int i) const { return mem::pr32(addr + 0xC + i * 4); }
};

struct Vec { uint32_t addr, size; };

static std::vector<Vec> vectors(const Request& r, uint32_t& nin, uint32_t& nio) {
    nin = r.arg(1);
    nio = r.arg(2);
    uint32_t va = r.arg(3);
    std::vector<Vec> v;
    for (uint32_t i = 0; i < nin + nio; i++) v.push_back({mem::pr32(va + i * 8), mem::pr32(va + i * 8 + 4)});
    return v;
}

static std::string read_cstr(uint32_t pa, size_t max = 256) {
    std::string s;
    if (!pa) return s;
    for (size_t i = 0; i < max; i++) {
        char c = (char)*mem::phys(pa + (uint32_t)i);
        if (!c) break;
        s += c;
    }
    return s;
}

static void wr32(uint32_t pa, uint32_t v) { mem::pw32(pa, v); }
static void wr64(uint32_t pa, uint64_t v) { wr32(pa, (uint32_t)(v >> 32)); wr32(pa + 4, (uint32_t)v); }

// ---------------- devices ----------------
struct Device {
    virtual ~Device() = default;
    std::string name;
    // Returning false means "no reply now" (request stays pending).
    virtual int32_t open(uint32_t mode) { (void)mode; return IPC_SUCCESS; }
    virtual int32_t close() { return IPC_SUCCESS; }
    virtual int32_t read(uint32_t pa, uint32_t len) { (void)pa; (void)len; return IPC_EINVAL; }
    virtual int32_t write(uint32_t pa, uint32_t len) { (void)pa; (void)len; return IPC_EINVAL; }
    virtual int32_t seek(int32_t where, uint32_t whence) { (void)where; (void)whence; return IPC_EINVAL; }
    virtual bool ioctl(const Request& r, int32_t& result) {
        LOG_WARN("ios: %s ioctl %X unhandled", name.c_str(), r.arg(0));
        result = IPC_SUCCESS;
        return true;
    }
    virtual bool ioctlv(const Request& r, int32_t& result) {
        LOG_WARN("ios: %s ioctlv %X unhandled", name.c_str(), r.arg(0));
        result = IPC_SUCCESS;
        return true;
    }
};

// ---- /dev/stm ----
struct StmImmediate : Device {
    bool ioctl(const Request& r, int32_t& result) override {
        LOG_DBG("stm/immediate ioctl %X", r.arg(0));
        result = 0;
        return true;
    }
};
struct StmEventHook : Device {
    bool ioctl(const Request& r, int32_t& result) override {
        (void)result;
        if (r.arg(0) == 0x1000) return false;  // held until a power/reset event
        result = 0;
        return true;
    }
};

// ---- /dev/di ----
// Disc reads run on their own thread (as on the console, where the drive works
// in the background): a slow host read must not stop the game. Finished
// requests are answered from the game thread (update()).
struct DiscRead { uint32_t request; uint64_t offset; uint32_t dst, len; };
static std::mutex& g_disc_mutex = *new std::mutex;
// (never destroyed: the thread still waits on it when the program exits)
static std::condition_variable& g_disc_cv = *new std::condition_variable;
static std::deque<DiscRead>& g_disc_reads = *new std::deque<DiscRead>;
static std::vector<uint32_t> g_disc_done;
static std::atomic<bool> g_disc_any_done{false};

static void disc_thread() {
    for (;;) {
        DiscRead r;
        {
            std::unique_lock<std::mutex> lk(g_disc_mutex);
            g_disc_cv.wait(lk, [] { return !g_disc_reads.empty(); });
            r = g_disc_reads.front();
            g_disc_reads.pop_front();
        }
        disc::read(r.offset, mem::phys(r.dst), r.len);
        {
            std::lock_guard<std::mutex> lk(g_disc_mutex);
            g_disc_done.push_back(r.request);
        }
        g_disc_any_done.store(true, std::memory_order_release);
        g_irq_pending = 1;
    }
}

static void queue_disc_read(const DiscRead& r) {
    static bool started = false;
    if (!started) {
        started = true;
        std::thread(disc_thread).detach();
    }
    std::lock_guard<std::mutex> lk(g_disc_mutex);
    g_disc_reads.push_back(r);
    g_disc_cv.notify_one();
}

struct DI : Device {
    bool ioctl(const Request& r, int32_t& result) override {
        uint32_t in = r.arg(1), out = r.arg(3), outlen = r.arg(4);
        uint32_t cmd = mem::pr32(in) >> 24;
        result = 1;  // DI success
        switch (cmd) {
        case 0x12: {  // Inquiry
            uint8_t data[0x20] = {0x00, 0x02, 0x00, 0x01, 0x20, 0x06, 0x05, 0x26, 0x41};
            memcpy(mem::phys(out), data, std::min<uint32_t>(outlen, sizeof(data)));
            break;
        }
        case 0x70: {  // ReadDiskID
            disc::read(0, mem::phys(out), std::min<uint32_t>(outlen, 0x20));
            break;
        }
        case 0x71: {  // Read (partition)
            uint32_t len = mem::pr32(in + 4);
            uint64_t ofs = (uint64_t)mem::pr32(in + 8) << 2;
            if (!mem::valid_phys(out, len)) { result = 2; break; }
            queue_disc_read({r.addr, ofs, out, len});
            LOG_TRACE("DI read ofs=%llX len=%X -> %08X", (unsigned long long)ofs, len, out);
            return false;  // answered when done
        }
        case 0x8D: {  // UnencryptedRead (raw disc)
            uint32_t len = mem::pr32(in + 4);
            uint64_t ofs = (uint64_t)mem::pr32(in + 8) << 2;
            uint8_t* dst = mem::phys(out);
            memset(dst, 0, len);
            if (ofs == 0) {
                disc::read(0, dst, std::min<uint32_t>(len, 0x440));
            } else if (ofs == 0x40000) {
                // Partition info: 1 group with 2 partitions at 0x40020.
                uint8_t t[0x40] = {};
                auto put = [&](int o, uint32_t v) { t[o] = v >> 24; t[o + 1] = v >> 16; t[o + 2] = v >> 8; t[o + 3] = v; };
                put(0x00, 2); put(0x04, 0x40020 >> 2);
                put(0x20, 0x50000 >> 2); put(0x24, 1);
                put(0x28, 0xF800000 >> 2); put(0x2C, 0);
                memcpy(dst, t, std::min<uint32_t>(len, sizeof(t)));
            } else if (ofs == 0x4E000) {
                std::ifstream f(config.disc_root + "/disc/region.bin", std::ios::binary);
                f.read((char*)dst, std::min<uint32_t>(len, 0x20));
            }
            break;
        }
        case 0x7A:  // GetCoverRegister
        case 0x88:  // GetCoverStatus
            if (outlen >= 4) wr32(out, cmd == 0x88 ? 2 : 0);  // cover closed, disc present
            break;
        case 0x95: case 0x96:
            if (outlen >= 4) wr32(out, 0);
            break;
        case 0xE0:  // RequestError
            if (outlen >= 4) wr32(out, 0);
            break;
        case 0xDA:  // ReadDiskBca
            memset(mem::phys(out), 0, outlen);
            break;
        case 0x79: case 0x7E: case 0x85: case 0x86: case 0x87: case 0x89: case 0x8A: case 0x8C:
        case 0xA4: case 0xAB: case 0xDD: case 0xE3: case 0xE4: case 0xD9:
            break;
        default:
            LOG_WARN("DI ioctl cmd %02X unhandled", cmd);
            break;
        }
        return true;
    }
    bool ioctlv(const Request& r, int32_t& result) override {
        uint32_t nin, nio;
        auto v = vectors(r, nin, nio);
        uint32_t cmd = nin ? mem::pr32(v[0].addr) >> 24 : r.arg(0);
        result = 1;
        if (cmd == 0x8B || r.arg(0) == 0x8B) {  // OpenPartition
            if (nio >= 1) {
                std::ifstream f(config.disc_root + "/tmd.bin", std::ios::binary);
                std::vector<char> tmd((std::istreambuf_iterator<char>(f)), {});
                memset(mem::phys(v[nin].addr), 0, v[nin].size);
                memcpy(mem::phys(v[nin].addr), tmd.data(), std::min<size_t>(tmd.size(), v[nin].size));
            }
            if (nio >= 2) wr32(v[nin + 1].addr, 0);
            return true;
        }
        LOG_WARN("DI ioctlv %X unhandled", r.arg(0));
        return true;
    }
};

// ---- /dev/es ----
struct ES : Device {
    std::vector<uint8_t> load(const char* n) {
        std::ifstream f(config.disc_root + "/" + n, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), {});
    }
    bool ioctlv(const Request& r, int32_t& result) override {
        uint32_t nin, nio;
        auto v = vectors(r, nin, nio);
        uint32_t code = r.arg(0);
        result = 0;
        auto out = [&](int i) { return v[nin + i]; };
        switch (code) {
        case 0x20:  // GetTitleID
            wr64(out(0).addr, config.title_id);
            break;
        case 0x1D: {  // GetTitleDir
            uint64_t tid = ((uint64_t)mem::pr32(v[0].addr) << 32) | mem::pr32(v[0].addr + 4);
            char buf[64];
            snprintf(buf, sizeof(buf), "/title/%08x/%08x/data", (uint32_t)(tid >> 32), (uint32_t)tid);
            memset(mem::phys(out(0).addr), 0, out(0).size);
            memcpy(mem::phys(out(0).addr), buf, strlen(buf));
            break;
        }
        case 0x12:  // GetViewCount
            wr32(out(0).addr, 1);
            break;
        case 0x13: {  // GetViews -> ticket view (0xD8)
            auto tik = load("ticket.bin");
            uint8_t* d = mem::phys(out(0).addr);
            memset(d, 0, out(0).size);
            if (tik.size() >= 0x2A4) {
                // view: version(4) ticket_id(8 @0x1D0) device_id(4 @0x1D8) title_id(8 @0x1DC) ...
                memcpy(d + 4, &tik[0x1D0], 8);
                memcpy(d + 12, &tik[0x1D8], 4);
                memcpy(d + 16, &tik[0x1DC], 8);
                memcpy(d + 24, &tik[0x1E4], 0xD8 - 24);
            }
            break;
        }
        case 0x14: {  // GetTMDViewSize
            auto tmd = load("tmd.bin");
            uint32_t n = tmd.size() > 0x1DE ? (tmd[0x1DE] << 8 | tmd[0x1DF]) : 0;
            wr32(out(0).addr, 0x5C + n * 16);
            break;
        }
        case 0x15: {  // GetTMDViews
            auto tmd = load("tmd.bin");
            uint8_t* d = mem::phys(out(0).addr);
            memset(d, 0, out(0).size);
            if (tmd.size() > 0x1E4) {
                memcpy(d, &tmd[0x180], std::min<size_t>(0x5C, out(0).size));
            }
            break;
        }
        case 0x16:  // GetConsumption
            if (nio >= 2) wr32(out(1).addr, 0);
            break;
        case 0x1B: {  // DIGetTicketView
            uint8_t* d = mem::phys(out(0).addr);
            memset(d, 0, out(0).size);
            auto tik = load("ticket.bin");
            if (tik.size() >= 0x2A4) {
                memcpy(d + 4, &tik[0x1D0], 8);
                memcpy(d + 16, &tik[0x1DC], 8);
            }
            break;
        }
        case 0x0E: case 0x0C:  // GetTitleCount / GetOwnedTitleCount
            wr32(out(0).addr, 1);
            break;
        case 0x0F: case 0x0D:
            wr64(out(0).addr, config.title_id);
            break;
        case 0x07:  // GetDeviceID
            wr32(out(0).addr, 0x0403AC68);
            break;
        default:
            LOG_WARN("ES ioctlv %X unhandled (in %u io %u)", code, nin, nio);
            break;
        }
        return true;
    }
};

// ---- /dev/fs and NAND files ----
static std::string host_path(const std::string& nand) {
    std::string p = config.nand_root;
    for (char c : nand) p += c == ':' ? '-' : c;
    return p;
}

struct FsFile : Device {
    std::string path;
    std::fstream f;
    uint32_t mode = 0;
    int32_t open(uint32_t m) override {
        mode = m;
        std::string hp = host_path(path);
        if (!fs::exists(hp) || fs::is_directory(hp)) return FS_ENOENT;
        std::ios::openmode om = std::ios::binary | std::ios::in;
        if (m & 2) om |= std::ios::out;
        f.open(hp, om);
        if (!f) return FS_EACCESS;
        return 0;
    }
    int32_t read(uint32_t pa, uint32_t len) override {
        f.clear();
        f.read((char*)mem::phys(pa), len);
        return (int32_t)f.gcount();
    }
    int32_t write(uint32_t pa, uint32_t len) override {
        f.clear();
        f.write((const char*)mem::phys(pa), len);
        f.flush();
        return (int32_t)len;
    }
    int32_t seek(int32_t where, uint32_t whence) override {
        f.clear();
        std::ios::seekdir d = whence == 0 ? std::ios::beg : whence == 1 ? std::ios::cur : std::ios::end;
        f.seekg(where, d);
        f.seekp(f.tellg());
        return (int32_t)f.tellg();
    }
    bool ioctl(const Request& r, int32_t& result) override {
        if (r.arg(0) == 0x0B) {  // GetFileStats
            f.clear();
            auto cur = f.tellg();
            f.seekg(0, std::ios::end);
            uint32_t size = (uint32_t)f.tellg();
            f.seekg(cur);
            wr32(r.arg(3), size);
            wr32(r.arg(3) + 4, (uint32_t)cur);
            result = 0;
            return true;
        }
        result = FS_EINVAL;
        return true;
    }
};

struct FsDev : Device {
    bool ioctl(const Request& r, int32_t& result) override {
        uint32_t code = r.arg(0), in = r.arg(1), out = r.arg(3), outlen = r.arg(4);
        result = 0;
        switch (code) {
        case 0x02:  // GetStats
            memset(mem::phys(out), 0, outlen);
            wr32(out + 0, 0x4000);     // cluster size
            wr32(out + 4, 0x5DEC);     // free clusters
            wr32(out + 8, 0x1FD4);     // used clusters
            wr32(out + 0x18, 0x146B);  // free inodes
            break;
        case 0x03: {  // CreateDirectory
            std::string p = read_cstr(in + 6, 64);
            std::error_code ec;
            if (fs::exists(host_path(p))) result = FS_EEXIST;
            else fs::create_directories(host_path(p), ec);
            LOG_DBG("fs mkdir %s -> %d", p.c_str(), result);
            break;
        }
        case 0x05:  // SetAttr
            break;
        case 0x06: {  // GetAttr
            std::string p = read_cstr(in, 64);
            if (!fs::exists(host_path(p))) { result = FS_ENOENT; break; }
            memset(mem::phys(out), 0, outlen);
            wr32(out, 0x1000);  // owner uid
            uint8_t* d = mem::phys(out);
            d[4] = 0x00; d[5] = 0x01;  // gid
            memcpy(d + 6, p.c_str(), std::min<size_t>(p.size(), 63));
            d[0x46] = 3; d[0x47] = 3; d[0x48] = 3;  // rw perms
            break;
        }
        case 0x07: {  // Delete
            std::string p = read_cstr(in, 64);
            std::error_code ec;
            if (!fs::exists(host_path(p))) result = FS_ENOENT;
            else fs::remove_all(host_path(p), ec);
            break;
        }
        case 0x08: {  // Rename
            std::string a = read_cstr(in, 64), b = read_cstr(in + 64, 64);
            std::error_code ec;
            if (!fs::exists(host_path(a))) { result = FS_ENOENT; break; }
            fs::remove_all(host_path(b), ec);
            fs::rename(host_path(a), host_path(b), ec);
            break;
        }
        case 0x09: {  // CreateFile
            std::string p = read_cstr(in + 6, 64);
            if (fs::exists(host_path(p))) { result = FS_EEXIST; break; }
            std::error_code ec;
            fs::create_directories(fs::path(host_path(p)).parent_path(), ec);
            std::ofstream(host_path(p), std::ios::binary);
            LOG_DBG("fs create %s", p.c_str());
            break;
        }
        case 0x0D:  // Shutdown
            break;
        default:
            LOG_WARN("fs ioctl %X unhandled", code);
            break;
        }
        LOG_DBG("fs ioctl %X (%s) -> %d", code, read_cstr(code == 0x03 || code == 0x09 ? in + 6 : in, 64).c_str(), result);
        return true;
    }
    bool ioctlv(const Request& r, int32_t& result) override {
        uint32_t nin, nio;
        auto v = vectors(r, nin, nio);
        uint32_t code = r.arg(0);
        result = 0;
        if (code == 0x04) {  // ReadDirectory
            std::string p = read_cstr(v[0].addr, 64);
            std::string hp = host_path(p);
            LOG_DBG("fs readdir %s (nin %u nio %u)", p.c_str(), nin, nio);
            // IOS: ENOENT if missing, EINVAL for a file. Games list a folder
            // and then use this to tell files from folders.
            if (!fs::exists(hp)) { result = FS_ENOENT; return true; }
            if (!fs::is_directory(hp)) { result = FS_EINVAL; return true; }
            std::vector<std::string> names;
            for (auto& e : fs::directory_iterator(hp)) names.push_back(e.path().filename().string());
            if (nin == 1 && nio == 1) {
                wr32(v[1].addr, (uint32_t)names.size());
            } else {
                uint32_t maxn = mem::pr32(v[1].addr);
                uint8_t* d = mem::phys(v[2].addr);
                memset(d, 0, v[2].size);
                uint32_t n = 0, o = 0;
                for (auto& s : names) {
                    if (n >= maxn) break;
                    memcpy(d + o, s.c_str(), s.size() + 1);
                    o += (uint32_t)s.size() + 1;
                    n++;
                }
                wr32(v[3].addr, n);
            }
            return true;
        }
        if (code == 0x0C) {  // GetUsage
            // Used 16 KiB clusters and inodes (the folder itself and everything below it).
            std::string p = read_cstr(v[0].addr, 64);
            std::string hp = host_path(p);
            if (!fs::exists(hp)) { result = FS_ENOENT; return true; }
            uint32_t clusters = 0, inodes = 1;
            std::error_code ec;
            if (fs::is_directory(hp)) {
                for (auto it = fs::recursive_directory_iterator(hp, ec); !ec && it != fs::recursive_directory_iterator();
                     it.increment(ec)) {
                    inodes++;
                    if (it->is_regular_file(ec)) clusters += (uint32_t)((it->file_size(ec) + 0x3FFF) / 0x4000);
                }
            }
            LOG_DBG("fs usage %s -> %u clusters, %u inodes", p.c_str(), clusters, inodes);
            wr32(v[1].addr, clusters);
            wr32(v[2].addr, inodes);
            return true;
        }
        LOG_WARN("fs ioctlv %X unhandled", code);
        return true;
    }
};

// ---------------- IPC register state ----------------
static uint32_t g_ppcmsg = 0, g_armmsg = 0;
static bool X1 = false, Y1 = false, Y2 = false, IY1 = false, IY2 = false;
static std::deque<uint32_t> g_ack_queue;
static std::deque<uint32_t> g_reply_queue;
static std::map<uint32_t, std::unique_ptr<Device>> g_fds;
static uint32_t g_next_fd = 3;

void refresh_irq() {
    bool on = (Y1 && IY1) || (Y2 && IY2);
    hw::hollywood::set_irq(IRQ_IPC, on);
}

static void reply(uint32_t addr, int32_t result) {
    uint32_t cmd = mem::pr32(addr);
    mem::pw32(addr + 4, (uint32_t)result);
    mem::pw32(addr + 8, cmd);
    mem::pw32(addr, REPLY);
    g_reply_queue.push_back(addr);
}

static std::unique_ptr<Device> make_device(const std::string& path) {
    std::unique_ptr<Device> d;
    if (path == "/dev/stm/immediate") d = std::make_unique<StmImmediate>();
    else if (path == "/dev/stm/eventhook") d = std::make_unique<StmEventHook>();
    else if (path == "/dev/di") d = std::make_unique<DI>();
    else if (path == "/dev/es") d = std::make_unique<ES>();
    else if (path == "/dev/fs") d = std::make_unique<FsDev>();
    else if (path.rfind("/dev/", 0) == 0) return nullptr;
    else {
        auto f = std::make_unique<FsFile>();
        f->path = path;
        d = std::move(f);
    }
    d->name = path;
    return d;
}

static void execute(uint32_t addr) {
    Request r{addr};
    uint32_t cmd = r.cmd();
    int32_t result = 0;
    bool do_reply = true;
    switch (cmd) {
    case OPEN: {
        std::string path = read_cstr(r.arg(0));
        auto dev = make_device(path);
        if (!dev) {
            LOG_INFO("ios: open %s -> ENOENT", path.c_str());
            result = IPC_ENOENT;
            break;
        }
        result = dev->open(r.arg(1));
        if (result >= 0) {
            uint32_t fd = g_next_fd++;
            g_fds[fd] = std::move(dev);
            result = (int32_t)fd;
        }
        LOG_DBG("ios: open %s mode %u -> %d", path.c_str(), r.arg(1), result);
        break;
    }
    case CLOSE: {
        auto it = g_fds.find(r.fd());
        if (it == g_fds.end()) { result = IPC_EINVAL; break; }
        result = it->second->close();
        g_fds.erase(it);
        break;
    }
    case READ: case WRITE: case SEEK: case IOCTL: case IOCTLV: {
        auto it = g_fds.find(r.fd());
        if (it == g_fds.end()) {
            LOG_WARN("ios: cmd %u on bad fd %u", cmd, r.fd());
            result = IPC_EINVAL;
            break;
        }
        Device& d = *it->second;
        if (cmd == READ) result = d.read(r.arg(0), r.arg(1));
        else if (cmd == WRITE) result = d.write(r.arg(0), r.arg(1));
        else if (cmd == SEEK) result = d.seek((int32_t)r.arg(0), r.arg(1));
        else if (cmd == IOCTL) do_reply = d.ioctl(r, result);
        else do_reply = d.ioctlv(r, result);
        break;
    }
    default:
        LOG_WARN("ios: unknown command %u", cmd);
        result = IPC_EINVAL;
    }
    if (do_reply) reply(addr, result);
}

void update() {
    if (g_disc_any_done.exchange(false, std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(g_disc_mutex);
        for (uint32_t addr : g_disc_done) reply(addr, 1);  // DI success
        g_disc_done.clear();
    }
    // Deliver one ack, then replies one at a time as the PPC consumes them.
    if (!Y2 && !g_ack_queue.empty()) {
        g_ack_queue.pop_front();
        Y2 = true;
        refresh_irq();
    }
    if (!Y1 && !Y2 && !g_reply_queue.empty()) {
        g_armmsg = g_reply_queue.front();
        g_reply_queue.pop_front();
        Y1 = true;
        refresh_irq();
    }
}

uint32_t read32(uint32_t ofs) {
    switch (ofs) {
    case 0x0: return g_ppcmsg;
    case 0x4: return (X1 ? 1 : 0) | (Y2 ? 2 : 0) | (Y1 ? 4 : 0) | (IY1 ? 0x10 : 0) | (IY2 ? 0x20 : 0);
    case 0x8: return g_armmsg;
    case 0xC: return 0;
    }
    return 0;
}

void write32(uint32_t ofs, uint32_t v) {
    switch (ofs) {
    case 0x0: g_ppcmsg = v; break;
    case 0x4: {
        if (v & 2) Y2 = false;
        if (v & 4) Y1 = false;
        IY1 = v & 0x10;
        IY2 = v & 0x20;
        if (v & 1) {
            execute(g_ppcmsg);
            g_ack_queue.push_back(g_ppcmsg);
        }
        update();
        refresh_irq();
        break;
    }
    case 0x8: break;
    default: break;
    }
}

// ---------------- SYSCONF ----------------
static void write_sysconf(const std::string& path) {
    std::vector<uint8_t> buf(0x4000, 0);
    struct Entry { const char* name; uint8_t type; std::vector<uint8_t> data; };
    auto u8v = [](uint8_t v) { return std::vector<uint8_t>{v}; };
    auto u32v = [](uint32_t v) { return std::vector<uint8_t>{(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; };
    std::vector<uint8_t> sadr(0x1007, 0);
    sadr[0] = 110;  // United Kingdom
    std::vector<uint8_t> nik(0x16, 0);
    const char* nick = "Player";
    for (int i = 0; nick[i]; i++) nik[i * 2 + 1] = (uint8_t)nick[i];
    std::vector<uint8_t> pc(0x4A, 0);
    std::vector<uint8_t> dinf(0x461, 0);
    std::vector<Entry> entries = {
        {"IPL.LNG", 3, u8v(1)},  // English
        {"IPL.AR", 3, u8v(1)},   // 16:9
        {"IPL.E60", 3, u8v(1)},  // EuRGB60
        {"IPL.PGS", 3, u8v(1)},  // progressive
        {"IPL.SND", 3, u8v(1)},  // stereo
        {"IPL.CD", 7, u8v(1)},
        {"IPL.CD2", 7, u8v(1)},
        {"IPL.EULA", 7, u8v(1)},
        {"IPL.SSV", 3, u8v(0)},
        {"IPL.IDL", 2, {0, 1}},
        {"IPL.UPT", 3, u8v(2)},
        {"IPL.CB", 5, u32v(0)},
        {"IPL.DH", 5, u32v(0)},
        {"IPL.INC", 5, u32v(0)},
        {"IPL.FRC", 5, u32v(0)},
        {"IPL.NIK", 2, nik},
        {"IPL.SADR", 1, sadr},
        {"IPL.PC", 2, pc},
        {"BT.SENS", 5, u32v(3)},
        {"BT.SPKV", 3, u8v(0x58)},
        {"BT.MOT", 3, u8v(1)},
        {"BT.BAR", 3, u8v(0)},
        {"BT.DINF", 2, dinf},
        {"DEV.BTM", 3, u8v(0)},
        {"DEV.VIM", 3, u8v(0)},
        {"DEV.CTC", 3, u8v(0)},
        {"DEV.DSM", 3, u8v(0)},
        {"NET.CTPC", 5, u32v(0)},
    };
    memcpy(&buf[0], "SCv0", 4);
    uint16_t n = (uint16_t)entries.size();
    buf[4] = n >> 8;
    buf[5] = n & 0xFF;
    uint32_t pos = 6 + 2 * (n + 1);
    for (size_t i = 0; i < entries.size(); i++) {
        auto& e = entries[i];
        buf[6 + i * 2] = pos >> 8;
        buf[7 + i * 2] = pos & 0xFF;
        size_t nl = strlen(e.name);
        buf[pos++] = (uint8_t)((e.type << 5) | (nl - 1));
        memcpy(&buf[pos], e.name, nl);
        pos += (uint32_t)nl;
        if (e.type == 1) {
            uint16_t l = (uint16_t)(e.data.size() - 1);
            buf[pos++] = l >> 8;
            buf[pos++] = l & 0xFF;
        } else if (e.type == 2) {
            buf[pos++] = (uint8_t)(e.data.size() - 1);
        }
        memcpy(&buf[pos], e.data.data(), e.data.size());
        pos += (uint32_t)e.data.size();
    }
    buf[6 + n * 2] = pos >> 8;
    buf[7 + n * 2] = pos & 0xFF;
    memcpy(&buf[0x3FFC], "SCed", 4);
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream(path, std::ios::binary).write((const char*)buf.data(), (std::streamsize)buf.size());
}

void init() {
    std::error_code ec;
    fs::create_directories(config.nand_root + "/tmp", ec);
    fs::create_directories(config.nand_root + "/shared2/sys", ec);
    char tdir[64];
    snprintf(tdir, sizeof(tdir), "/title/%08x/%08x/data", (uint32_t)(config.title_id >> 32), (uint32_t)config.title_id);
    fs::create_directories(config.nand_root + tdir, ec);
    std::string sysconf = config.nand_root + "/shared2/sys/SYSCONF";
    if (!fs::exists(sysconf)) write_sysconf(sysconf);
}

}  // namespace ipc
