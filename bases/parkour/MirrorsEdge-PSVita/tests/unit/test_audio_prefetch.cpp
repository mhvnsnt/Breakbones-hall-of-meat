#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "core/audio_prefetch.h"
#include "core/cache_hash.h"
#include "read_progress.h"
#include "test.h"

namespace {
namespace fs = std::filesystem;
using amr::AudioPrefetch;

std::string digest(const std::string& bytes) {
    amr::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return amr::sha256_hex(hash.digest());
}

void write_bytes(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), data.size());
    CHECK(out.good());
}

struct Fixture {
    const fs::path root = fs::temp_directory_path() /
        ("amr-ima-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path audio = root / "vita-audio";
    const std::string stamp = std::string(64, 'a');
    const bool created = fs::create_directory(root);

    Fixture() {
        CHECK(created);
        if (!created) return;
        fs::create_directories(audio / "files");
        write_bytes(root / "pack-id", stamp + "\n");
    }
    ~Fixture() {
        std::error_code ec;
        if (created) fs::remove_all(root, ec);
    }
    void plan(const std::string& rows) const {
        write_bytes(audio / "w1-prefetch.txt",
                    "AMR-IMA1 Chapter1_W1_P " + stamp + " " + digest(rows) + "\n" + rows);
    }
    std::string path(const std::string& file) const { return audio.string() + "/" + file; }
    std::shared_ptr<AudioPrefetch> start() const { return AudioPrefetch::start(audio.string()); }
};

std::string row(const std::string& path, const std::string& data) {
    return std::to_string(data.size()) + " " + digest(data) + " " + path + "\n";
}

bool completed(const std::shared_ptr<AudioPrefetch>& reads) {
    CHECK(reads != nullptr);
    if (!reads) return false;
    const bool finished = amrtest::wait_for_reads([&] { return reads->finished(); });
    CHECK(finished);
    return finished;
}
}  // namespace

#ifndef __APPLE__  // needs the read count per thread, which macOS does not give
TEST(audio_prefetch_wait_accepts_a_slow_reader_and_rejects_a_stuck_one) {
    using namespace std::chrono_literals;
    std::atomic<bool> done{false}, release{false};
    std::thread slow([&] {
        const int zero = ::open("/dev/zero", O_RDONLY);
        char byte;
        for (int i = 0; i < 40; ++i) {
            if (::read(zero, &byte, 1) != 1) break;
            std::this_thread::sleep_for(20ms);
        }
        ::close(zero);
        done = true;
    });
    // 800 ms of reads against 200 ms of patience.
    CHECK(amrtest::wait_for_reads([&] { return done.load(); }, 200ms));
    slow.join();
    done = false;
    std::thread stuck([&] {
        while (!release) std::this_thread::sleep_for(1ms);
    });
    CHECK(!amrtest::wait_for_reads([&] { return done.load(); }, 200ms));
    release = true;
    stuck.join();
}
#endif

TEST(audio_prefetch_requires_a_bounded_pack_bound_plan) {
    Fixture f;
    if (!f.created) return;
    CHECK(!f.start());
    const auto valid = row("files/test.ima", "abc");
    f.plan("");
    CHECK(!f.start());
    f.plan(valid + valid);
    CHECK(!f.start());
    f.plan(row("files/../oops.ima", "abc"));
    CHECK(!f.start());
    f.plan(row("files/test.ogg", "abc"));
    CHECK(!f.start());
    f.plan("10485760 " + digest("a") + " files/large.ima\n" + valid);
    CHECK(!f.start());
    std::string too_many;
    for (int i = 0; i < 33; ++i) too_many += row("files/w" + std::to_string(i) + ".ima", "x");
    f.plan(too_many);
    CHECK(!f.start());
    write_bytes(f.audio / "w1-prefetch.txt",
                "AMR-IMA1 Chapter1_W1_P " + f.stamp + " " + digest("wrong") + "\n" + valid);
    CHECK(!f.start());
    f.plan(valid);
    write_bytes(f.root / "pack-id", std::string(64, 'b') + "\n");
    CHECK(!f.start());
}

TEST(audio_prefetch_only_publishes_exact_complete_bytes_once) {
    Fixture f;
    if (!f.created) return;
    const std::string data = std::string(65536, 'q') + std::string("\0xy", 3);
    write_bytes(f.path("files/full.ima"), data);
    write_bytes(f.path("files/short.ima"), "ab");
    write_bytes(f.path("files/long.ima"), "abcd");
    write_bytes(f.path("files/stale.ima"), "abd");
    write_bytes(f.path("files/size.ima"), "abc");
    std::string body = row("files/full.ima", data);
    for (const char* path : {"short", "long", "stale", "missing", "size"})
        body += row(std::string("files/") + path + ".ima", "abc");
    f.plan(body);
    auto reads = f.start();
    if (!completed(reads)) return;
    std::vector<uint8_t> out{1, 2, 3};
    const auto before = out;
    for (const char* path : {"short", "long", "stale", "missing", "unknown"}) {
        CHECK(!reads->take(f.path(std::string("files/") + path + ".ima"), 3, out));
        CHECK(out == before);
    }
    CHECK(!reads->take(f.path("files/size.ima"), 4, out));
    CHECK(out == before);
    CHECK(reads->take(f.path("files/full.ima"), uint32_t(data.size()), out));
    CHECK(std::string(out.begin(), out.end()) == data);
    CHECK(!reads->take(f.path("files/full.ima"), uint32_t(data.size()), out));
    CHECK(reads->summary().find("invalid=4") != std::string::npos);
}

TEST(audio_prefetch_closing_early_never_republishes_unclaimed_buffers) {
    Fixture f;
    if (!f.created) return;
    const std::string data(131072, 's');
    const auto path = f.path("files/loop.ima");
    write_bytes(path, data);
    f.plan(row("files/loop.ima", data));
    std::vector<uint8_t> out;
    for (int i = 0; i < 8; ++i) {
        auto reads = f.start();
        CHECK(reads != nullptr);
        if (!reads) return;
        if (i == 0 && !completed(reads)) return;
        reads->discard();
        reads->discard();
        if (!completed(reads)) return;
        CHECK(!reads->take(path, uint32_t(data.size()), out));
        CHECK(out.empty());
        if (i == 0) CHECK(reads->summary().find("unused=1") != std::string::npos);
    }
}
