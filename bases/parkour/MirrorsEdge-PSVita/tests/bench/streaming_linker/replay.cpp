// ARM only, -fno-access-control on this driver alone. Populate from load.cpp's
// snapshot outside the measured interval. One emulator instance per trace.
#include "core/linker.h"
#include "core/package_load_context.h"
#include <cstring>

using namespace amr;
Object::~Object() = default;
static unsigned cursor = 0x3000000;
extern "C" { unsigned allocations; }
void* operator new(size_t n) {
    ++allocations;
    auto offset = cursor;
    cursor += (n + 7) & ~7u;
    if (cursor >= 0x6f00000) __builtin_trap();
    return reinterpret_cast<void*>(offset);
}
void operator delete(void*) noexcept {}
void operator delete(void*, size_t) noexcept {}

static Package* pkg;
static Object* objects;
static const unsigned char* slots;
extern "C" void setup(const unsigned char* p) {
    auto word = [&]() {
        unsigned x;
        std::memcpy(&x,p,4);
        p += 4;
        return x;
    };
    auto& table = names();
    unsigned count = word();
    table.text_.clear();
    table.text_.reserve(count);
    while (count--) {
        unsigned n = word();
        table.text_.emplace_back(reinterpret_cast<const char*>(p), n);
        p += n;
    }
    pkg = new Package(owner_package_context());
    pkg->imports_.resize(word());
    pkg->exports_.resize(word());
    auto entry = [&](auto& row) {
        row.name.index = word();
        row.name.number = word();
        row.outer = word();
    };
    for (auto& im : pkg->imports_) entry(im);
    for (auto& ex : pkg->exports_) entry(ex);
    count = word();
    objects = new Object[count];
    for (unsigned i = 0; i < count; ++i) {
        objects[i].name.index = word();
        objects[i].name.number = word();
        unsigned outer = word();
        objects[i].outer = outer == UINT32_MAX ? nullptr : objects + outer;
    }
    slots = p;
    allocations = 0;
}
extern "C" unsigned replay(unsigned char* out) {
    auto begin = out;
    auto emit = [&](const std::string& path) {
        unsigned n = path.size();
        std::memcpy(out, &n, 4);
        std::memcpy(out + 4, path.data(), n);
        out += 4 + n;
    };
    for (size_t i = 0; i < pkg->imports_.size(); ++i)
        emit(pkg->path_of(-int(i)-1));
    PathIndex paths;
#ifdef RESERVE_ARRIVALS
    paths.reserve_arrivals(1 + pkg->imports_.size() + pkg->exports_.size());
#endif
    std::string key;
    for (size_t e = 0; e < pkg->exports_.size(); ++e) {
        unsigned id;
        std::memcpy(&id, slots + e * 4, 4);
        Linker::lowered_path(objects + id, &key);
        paths.add(key, objects + id);
        emit(key);
    }
    return out - begin;
}
