// The private names of a package reader: one block of text against the strings
// of the ordinary table. Same names, same indices, same order.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "core/package.h"
#include "core/package_load_context.h"
#include "core/stream.h"
#include "test.h"

using namespace amr;

namespace {
struct Side {
    explicit Side(bool block) : names(false, block), load(names, false) { load.blob_enabled = false; }
    NameTable names;
    PackageLoadContext load;
};

bool same(const NameTable& a, const NameTable& b) {
    if (a.size() != b.size()) return false;
    for (uint32_t i = 0; i < a.size(); ++i)
        if (a.view(i) != b.view(i) || a.str(Name{i, 7}) != b.str(Name{i, 7})) return false;
    return a.str(Name{uint32_t(a.size()), 0}) == b.str(Name{uint32_t(b.size()), 0});
}
}  // namespace

TEST(name_block_gives_the_indices_of_the_table) {
    NameTable strings(false), block(false, true), owner(false);
    CHECK(block.in_block() && !strings.in_block());
    std::mt19937 random(5);
    std::string key;
    for (int i = 0; i < 20000; ++i) {
        std::string s;
        // Few letters, both cases, some bytes above 127 and a few zeros.
        for (int n = int(random() % 9) + (i % 50 ? 0 : 40); n > 0; --n) s += "abABzZ_\xe9\xc9\0"[random() % 10];
        const auto want = strings.intern(s);
        CHECK_EQ(block.intern(s), want);
        CHECK_EQ(owner.intern(std::string_view(s), key), want);
        CHECK(block.view(want) == strings.text(want));
    }
    CHECK(strings.size() > 2000);
    CHECK(same(strings, block) && same(strings, owner));
    for (const char* s : {"None", "nONE", "StructProperty", "structproperty", "", "never seen"}) {
        CHECK_EQ(block.find(s), strings.find(s));
        CHECK_EQ(block.make(s, 3).index, strings.make(s, 3).index);
        CHECK_EQ(block.make(s).index, strings.make(s).index);  // Now the literal's memo.
        CHECK_EQ(block.find(s), strings.find(s));
    }
}

TEST(name_block_reads_the_text_of_the_file) {
    std::vector<uint8_t> file;
    auto word = [&](int32_t v) { for (int i = 0; i < 4; ++i) file.push_back(uint8_t(uint32_t(v) >> (8 * i))); };
    auto text = [&](std::string s) { word(int32_t(s.size())); file.insert(file.end(), s.begin(), s.end()); };
    text(std::string("Plain\0", 6));
    text(std::string("Two\0\0", 5));
    text("No end");
    text(std::string("In\0side\0", 8));
    word(0);
    word(-5);
    for (int c : {0x57, 0xe9, 0x4e2d, 0x64, 0}) { file.push_back(uint8_t(c)); file.push_back(uint8_t(c >> 8)); }
    word(99);  // More than is left.
    file.push_back('x');
    Reader a(file.data(), file.size(), false), b = a;
    std::string wide;
    for (int i = 0; i < 9; ++i) {
        const auto want = a.fstring();
        CHECK(b.fstring_view(wide) == want);
        CHECK_EQ(a.pos(), b.pos());
        CHECK_EQ(a.ok(), b.ok());
    }
    CHECK(!a.ok());
}

TEST(name_block_opens_every_package_like_the_strings) {
    std::vector<std::filesystem::path> files;
    for (const char* variable : {"ME_PLAZA_PLAIN", "ME_CAMPAIGN_PLAIN", "ME_SP01_DATA"}) {
        const char* root = std::getenv(variable);
        if (!root) continue;
        for (const auto& file : std::filesystem::directory_iterator(root))
            if (NameTable::lower(file.path().extension().string()) == ".upk") files.push_back(file.path());
    }
    if (files.empty()) return amrtest::skip("set ME_PLAZA_PLAIN to the unpacked packages of the game");
    std::sort(files.begin(), files.end());
    // The game's own table takes the names of all of them, one after the other.
    NameTable owner_strings(false), owner_block(false);
    std::string key;
    size_t opened = 0, names = 0;
    uint64_t before = 0, after = 0;
    for (const auto& file : files) {
        Side a(false), b(true);
        std::string why_a, why_b;
        auto p = Package::load_stream(file.string(), &why_a, a.load);
        auto q = Package::load_stream(file.string(), &why_b, b.load);
        CHECK(why_a == why_b);
        CHECK_EQ(bool(p), bool(q));
        CHECK(same(a.names, b.names));
        for (uint32_t i = 0; i < a.names.size(); ++i)
            CHECK_EQ(owner_strings.intern(a.names.text(i)), owner_block.intern(b.names.view(i), key));
        if (!p || !q) continue;
        ++opened;
        names += p->name_map().size();
        before += a.names.memory().total();
        after += b.names.memory().total();
        CHECK(p->name_map() == q->name_map());
        CHECK_EQ(p->imports().size(), q->imports().size());
        CHECK_EQ(p->exports().size(), q->exports().size());
        for (size_t i = 0; i < p->imports().size(); ++i) {
            const auto &x = p->imports()[i], &y = q->imports()[i];
            CHECK(x.class_package == y.class_package && x.class_name == y.class_name && x.name == y.name);
            CHECK(p->path_of(-int32_t(i) - 1) == q->path_of(-int32_t(i) - 1));
        }
        for (size_t i = 0; i < p->exports().size(); ++i) {
            CHECK(p->exports()[i].name == q->exports()[i].name);
            if (i % 53 == 0) {  // How much of a body is read depends on the name of its class.
                (void)p->export_reader(i);
                (void)q->export_reader(i);
                CHECK_EQ(p->body_bytes_loaded(i), q->body_bytes_loaded(i));
            }
            CHECK(p->class_name_of_export(i) == q->class_name_of_export(i));
        }
    }
    CHECK(opened > 0 && same(owner_strings, owner_block));
    CHECK(after * 2 < before);
    std::printf("packages=%zu of %zu names=%zu owner=%zu bytes %llu -> %llu\n", opened, files.size(), names,
                owner_block.size(), (unsigned long long)before, (unsigned long long)after);
}
