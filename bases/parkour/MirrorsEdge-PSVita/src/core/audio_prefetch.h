#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace amr {

class AudioBank;
struct AudioAsset;

// Optional, one-shot IMA reads. Only the scenario owner calls this interface.
// The worker has no world, mixer or script references.
class AudioPrefetch {
public:
    // Returns null without starting a thread for a missing or invalid W1 plan.
    static std::shared_ptr<AudioPrefetch> start(const std::string& directory);
    // A VAP1 plan reserves budget, not buffers. The worker allocates each
    // wave on demand, using the shared file handle for positional reads.
    static constexpr uint32_t kMaxBankWarm = 16 * 1024 * 1024;
    // Candidates are nonresident, resolved wave keys. Required variants
    // must fit together. Remaining headroom goes to the smallest extras.
    // `share`: the names of one payload count as one wave, read once.
    static bool plan_bank(std::vector<AudioAsset>& candidates,
                          const std::set<std::string>& required, size_t resident, bool share = false);
    static std::shared_ptr<AudioPrefetch> start_bank(std::shared_ptr<AudioBank> bank,
                                                     std::vector<AudioAsset> assets, bool share = false);
    uint32_t reserved() const;
    bool contains(const std::string& path) const;
    ~AudioPrefetch();
    AudioPrefetch(const AudioPrefetch&) = delete;
    AudioPrefetch& operator=(const AudioPrefetch&) = delete;

    // Never waits for a read. On a miss, leave output untouched and let the
    // normal loader open the asset. A successful transfer consumes the entry.
    bool take(const std::string& path, uint32_t bytes, std::vector<uint8_t>& output);
    void discard();
    // Gives back the waves that nobody took and that `keep` refuses.
    size_t release(const std::function<bool(const AudioAsset&)>& keep);
    bool finished() const;
    std::string summary() const;

private:
    struct Impl;
    explicit AudioPrefetch(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace amr
