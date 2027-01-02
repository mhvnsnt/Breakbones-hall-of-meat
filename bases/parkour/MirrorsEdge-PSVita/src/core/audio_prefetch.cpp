#include "core/vfs.h"
#include "audio_prefetch.h"
#include "audio_data.h"

#include <algorithm>
#include <map>
#include <set>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <utility>

#include "cache_hash.h"
#include "native_retention.h"

#ifdef __vita__
#include "native_thread.h"
#include "thread_layout.h"
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <thread>
#endif

namespace amr {
namespace {

constexpr uint32_t kMaxBytes = 10 * 1024 * 1024;
constexpr size_t kMaxFiles = 32;
constexpr size_t kMaxPlan = 6144;
constexpr size_t kReadBlock = 64 * 1024;
using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

bool valid_path(const std::string& path) {
    if (path.size() < 11 || path.size() > 74 || path.compare(0, 6, "files/") ||
        path.compare(path.size() - 4, 4, ".ima")) return false;
    return path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-",
                                  6) == path.size() - 4;
}

enum class ReadState { Pending, Ready, Invalid, Closed };

struct Entry {
    std::string path, hash;
    uint32_t size = 0;
    std::vector<uint8_t> data;
    std::atomic<ReadState> state{ReadState::Pending};
    std::vector<AudioAsset> same;  // the other names of this payload

    bool named(const std::string& name) const {
        return path == name || std::any_of(same.begin(), same.end(), [&](const auto& a) { return a.key() == name; });
    }
};

}  // namespace

struct AudioPrefetch::Impl {
    std::vector<Entry> entries{kMaxFiles};
    std::shared_ptr<AudioBank> bank;
    std::vector<AudioAsset> assets;
    std::atomic<uint32_t> reserved{0};
    size_t count = 0;
    uint32_t bytes = 0, hits = 0, hit_bytes = 0, misses = 0, discarded = 0;
    std::atomic<uint32_t> invalid{0}, elapsed_ms{0};
    std::atomic<bool> done{false};

    // Parse the small, pack-bound plan before creating any worker. No paths
    // are taken from the audio graph or resolved by the worker.
    bool plan(const std::string& dir) {
        File file(amr::vfs::open_stdio((dir + "/w1-prefetch.txt").c_str()), std::fclose);
        if (!file) return false;
        std::string text(kMaxPlan + 1, '\0');
        const size_t n = std::fread(text.data(), 1, text.size(), file.get());
        if (!n || n > kMaxPlan || std::ferror(file.get()) || text[n - 1] != '\n') return false;
        text.resize(n);
        const size_t slash = dir.find_last_of("/\\");
        if (slash == std::string::npos) return false;
        const std::string pack = read_pack_stamp(dir.substr(0, slash + 1) + "pack-id");
        if (pack.empty()) return false;
        const size_t first = text.find('\n') + 1;
        Sha256 hash;
        hash.update(text.data() + first, n - first);
        if (text.substr(0, first - 1) != "AMR-IMA1 Chapter1_W1_P " + pack + " " +
                                        sha256_hex(hash.digest())) return false;
        for (size_t pos = first; pos < n;) {
            if (count == entries.size()) return false;
            const size_t end = text.find('\n', pos);
            const auto row = text.substr(pos, end - pos);
            pos = end + 1;
            const size_t space = row.find(' ');
            if (!space || space > 8 || row.size() <= space + 66 || row[space + 65] != ' ') return false;
            Entry& entry = entries[count];
            for (size_t j = 0; j < space; ++j) {
                if (row[j] < '0' || row[j] > '9') return false;
                entry.size = entry.size * 10 + uint32_t(row[j] - '0');
            }
            if (!entry.size || entry.size > kMaxBytes - bytes) return false;
            entry.hash = row.substr(space + 1, 64);
            const auto rel = row.substr(space + 66);
            if (entry.hash.find_first_not_of("0123456789abcdef") != std::string::npos ||
                !valid_path(rel)) return false;
            entry.path = dir + "/" + rel;
            for (size_t j = 0; j < count; ++j)
                if (entries[j].path == entry.path) return false;
            bytes += entry.size;
            ++count;
        }
        return count != 0;
    }

    static bool read(Entry& entry) {
        File file(amr::vfs::open_stdio(entry.path.c_str()), std::fclose);
        if (!file) return false;
        Sha256 hash;
        entry.data.resize(entry.size);
        for (size_t pos = 0; pos < entry.size;) {
            if (entry.state.load(std::memory_order_acquire) != ReadState::Pending) return false;
            const size_t n = std::min(kReadBlock, entry.size - pos);
            if (std::fread(entry.data.data() + pos, 1, n, file.get()) != n) return false;
            hash.update(entry.data.data() + pos, n);
            pos += n;
        }
        return std::fgetc(file.get()) == EOF && !std::ferror(file.get()) &&
               sha256_hex(hash.digest()) == entry.hash;
    }

    // Only the transition out of Pending/Ready releases a reservation.
    // An Invalid entry has already been charged back by the worker.
    ReadState close(Entry& e) {
        const auto old = e.state.exchange(ReadState::Closed, std::memory_order_acq_rel);
        if (bank && (old == ReadState::Pending || old == ReadState::Ready))
            reserved.fetch_sub(e.size, std::memory_order_relaxed);
        return old;
    }

    void run() {
        const auto start = std::chrono::steady_clock::now();
        for (size_t i = 0; i < count; ++i) {
            Entry& e = entries[i];
            auto cancelled = [&e] { return e.state.load(std::memory_order_acquire) != ReadState::Pending; };
            if (cancelled()) {
                std::vector<uint8_t>().swap(e.data);
                continue;
            }
            bool ok = false;
            try {
                ok = bank ? bank->read(assets[i], e.data, cancelled) : read(e);
            } catch (...) { /* Fall back to the original loader. */ }
            ReadState expected = ReadState::Pending;
            // Only a successful release transfers ownership of data. If a
            // request arrived during I/O the consumer closed the slot already.
            if (e.state.compare_exchange_strong(expected, ok ? ReadState::Ready : ReadState::Invalid,
                                                std::memory_order_release) && ok) continue;
            if (expected == ReadState::Pending) {
                if (bank) reserved.fetch_sub(e.size, std::memory_order_relaxed);
                ++invalid;
            }
            std::vector<uint8_t>().swap(e.data);
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        elapsed_ms.store(uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
        done.store(true, std::memory_order_release);
    }

#ifdef __vita__
    SceUID thread = -1;
    static int entry(SceSize, void* arg) {
        NativeThreadScope cleanup;
        (**static_cast<Impl**>(arg)).run();
        return 0;
    }
    bool launch() {
        thread = create_thread(ThreadRole::SoundRead, entry, 64 * 1024);
        if (thread < 0) return false;
        auto* self = this;
        if (sceKernelStartThread(thread, sizeof self, &self) >= 0) return true;
        sceKernelDeleteThread(thread);
        thread = -1;
        return false;
    }
    ~Impl() {
        if (thread < 0) return;
        sceKernelWaitThreadEnd(thread, nullptr, nullptr);
        sceKernelDeleteThread(thread);
    }
#else
    std::thread thread;
    bool launch() {
        thread = std::thread([this] { run(); });
        return true;
    }
    ~Impl() { if (thread.joinable()) thread.join(); }
#endif
};

AudioPrefetch::AudioPrefetch(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AudioPrefetch::~AudioPrefetch() { discard(); }

std::shared_ptr<AudioPrefetch> AudioPrefetch::start(const std::string& directory) {
    if (directory.empty()) return {};
    try {
        auto impl = std::make_unique<Impl>();
        if (!impl->plan(directory)) return {};
        auto result = std::shared_ptr<AudioPrefetch>(new AudioPrefetch(std::move(impl)));
        return result->impl_->launch() ? result : nullptr;
    } catch (...) {
        return {};
    }
}

bool AudioPrefetch::plan_bank(std::vector<AudioAsset>& candidates,
                              const std::set<std::string>& required, size_t resident, bool share) {
    // Without `share` the mixer owns one encoded buffer per key, even when two
    // distinct exports have identical offsets. A shared key inherits the highest tier.
    std::set<std::string> seen;
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(), [&](const AudioAsset& a) {
        return !a.resident() || !seen.insert(a.key()).second;
    }), candidates.end());
    auto extras = candidates.begin();
    if (!required.empty()) {
        extras = std::stable_partition(candidates.begin(), candidates.end(), [&](const AudioAsset& a) {
            return required.count(a.key());
        });
        if (size_t(extras - candidates.begin()) != required.size()) {
            candidates.clear();
            return false;
        }
    }
    std::stable_sort(extras, candidates.end(), [](const auto& a, const auto& b) {
        return a.resident() < b.resident();
    });
    size_t remaining = kMaxBankWarm - std::min<size_t>(resident, kMaxBankWarm);
    std::set<uint64_t> payloads;
    for (auto it = candidates.begin(); it != candidates.end(); ++it) {
        if (share && !payloads.insert(it->payload()).second) continue;
        if (it->resident() > remaining) {
            const bool fit = it >= extras;
            candidates.erase(fit ? it : candidates.begin(), candidates.end());
            return fit;
        }
        remaining -= it->resident();
    }
    return true;
}

std::shared_ptr<AudioPrefetch> AudioPrefetch::start_bank(std::shared_ptr<AudioBank> bank,
                                                         std::vector<AudioAsset> assets, bool share) {
    if (!bank || assets.empty()) return {};
    try {
        auto impl = std::make_unique<Impl>();
        impl->bank = std::move(bank);
        impl->entries = std::vector<Entry>(assets.size());
        std::set<std::string> keys;
        std::map<uint64_t, size_t> payloads;
        for (const auto& a : assets) {
            if (!a.resident() || !keys.insert(a.key()).second) return {};
            if (share) {
                const auto [found, added] = payloads.try_emplace(a.payload(), impl->count);
                if (!added) {
                    impl->entries[found->second].same.push_back(a);
                    continue;
                }
            }
            if (a.resident() > kMaxBankWarm - impl->bytes) return {};
            impl->assets.push_back(a);
            auto& e = impl->entries[impl->count++];
            e.path = a.key();
            e.size = a.resident();
            impl->bytes += e.size;
        }
        impl->reserved = impl->bytes;
        auto result = std::shared_ptr<AudioPrefetch>(new AudioPrefetch(std::move(impl)));
        return result->impl_->launch() ? result : nullptr;
    } catch (...) {
        return {};
    }
}

uint32_t AudioPrefetch::reserved() const { return impl_->reserved.load(std::memory_order_relaxed); }

bool AudioPrefetch::contains(const std::string& path) const {
    for (size_t i = 0; i < impl_->count; ++i) {
        const auto& e = impl_->entries[i];
        if (!e.named(path)) continue;
        const auto state = e.state.load(std::memory_order_acquire);
        return state == ReadState::Pending || state == ReadState::Ready;
    }
    return false;
}

bool AudioPrefetch::take(const std::string& path, uint32_t bytes, std::vector<uint8_t>& output) {
    for (size_t i = 0; i < impl_->count; ++i) {
        Entry& e = impl_->entries[i];
        if (!e.named(path)) continue;
        if (impl_->close(e) == ReadState::Ready) {
            if (e.size == bytes) {
                output = std::move(e.data);
                ++impl_->hits;
                impl_->hit_bytes += bytes;
                return true;
            }
            std::vector<uint8_t>().swap(e.data);
        }
        ++impl_->misses;
        break;
    }
    return false;
}

void AudioPrefetch::discard() {
    for (size_t i = 0; i < impl_->count; ++i) {
        Entry& e = impl_->entries[i];
        if (impl_->close(e) == ReadState::Ready) {
            ++impl_->discarded;
            std::vector<uint8_t>().swap(e.data);
        }
    }
}

size_t AudioPrefetch::release(const std::function<bool(const AudioAsset&)>& keep) {
    size_t bytes = 0;
    if (!impl_->bank) return bytes;
    for (size_t i = 0; i < impl_->count; ++i) {
        Entry& e = impl_->entries[i];
        const auto state = e.state.load(std::memory_order_acquire);
        if ((state != ReadState::Pending && state != ReadState::Ready) || keep(impl_->assets[i]) ||
            std::any_of(e.same.begin(), e.same.end(), keep)) continue;
        // The worker frees a wave that it is still reading.
        if (impl_->close(e) == ReadState::Ready) std::vector<uint8_t>().swap(e.data);
        ++impl_->discarded;
        bytes += e.size;
    }
    return bytes;
}

bool AudioPrefetch::finished() const { return impl_->done.load(std::memory_order_acquire); }

std::string AudioPrefetch::summary() const {
    return "IMA prefetch planned=" + std::to_string(impl_->count) +
           " bytes=" + std::to_string(impl_->bytes) +
           " hits=" + std::to_string(impl_->hits) +
           " hit_bytes=" + std::to_string(impl_->hit_bytes) +
           " misses=" + std::to_string(impl_->misses) +
           " invalid=" + std::to_string(impl_->invalid.load()) +
           " unused=" + std::to_string(impl_->discarded) +
           " worker_ms=" + std::to_string(impl_->elapsed_ms.load());
}

}  // namespace amr
