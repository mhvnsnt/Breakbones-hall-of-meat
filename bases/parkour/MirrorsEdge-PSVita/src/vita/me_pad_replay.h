#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "vita/me_pad.h"

namespace amr::vita {

// MEP1, seed, frame count (little-endian uint32), then eight
// bytes per frame: four axes, button bits, duration in 1/60000 s (0 = live).
// MEP2 inserts an 8-bit length and a checkpoint name before the first
// sample. It uses the normal SP01 Continue path, with no saved game writes.
// Load the whole bounded stream before opening the scene to avoid I/O in play.
class MePadReplay {
public:
    static constexpr unsigned limit = 32768;

    explicit MePadReplay(uint32_t seed = 0) : seed_(seed) {}

    bool load(const char* path) {
        data_.clear();
        checkpoint_.clear();
        cursor_ = 0;
        auto* file = std::fopen(path, "rb");
        if (!file) return false;
        uint8_t header[12];
        bool ok = std::fread(header, 1, sizeof header, file) == sizeof header &&
                  std::memcmp(header, "MEP", 3) == 0 && (header[3] == '1' || header[3] == '2');
        if (ok && header[3] == '2') {
            const int length = std::fgetc(file);
            ok = length > 0 && length <= int(kMeCheckpointNameMax);
            if (ok) {
                std::string name(size_t(length), '\0');
                ok = std::fread(name.data(), 1, name.size(), file) == name.size() && set_checkpoint(name);
            }
        }
        if (ok) {
            seed_ = get32(header + 4);
            const auto count = get32(header + 8);
            ok = count > 0 && count <= limit;
            if (ok) {
                data_.resize(count * 8);
                ok = std::fread(data_.data(), 8, count, file) == count &&
                     std::fgetc(file) == EOF && !std::ferror(file);
                for (unsigned i = 0; ok && i < count; ++i) {
                    const auto* p = &data_[i * 8];
                    ok = valid(get16(p + 4), get16(p + 6));
                }
            }
        }
        std::fclose(file);
        if (!ok) {
            data_.clear();
            checkpoint_.clear();
        }
        return ok;
    }

    bool append(uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint32_t buttons, unsigned ticks) {
        if (size() >= limit || !valid(buttons, ticks)) return false;
        data_.insert(data_.end(), {lx, ly, rx, ry, uint8_t(buttons), uint8_t(buttons >> 8),
                                   uint8_t(ticks), uint8_t(ticks >> 8)});
        return true;
    }

    bool set_checkpoint(const std::string& name) {
        if (name.size() > kMeCheckpointNameMax) return false;
        for (char c : name) {
            if (c != '_' && !(c >= '0' && c <= '9') &&
                !(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z')) return false;
        }
        checkpoint_ = name;
        return true;
    }

    const std::string& checkpoint() const { return checkpoint_; }

    bool save(const char* path) const {
        if (data_.empty()) return false;
        auto* file = std::fopen(path, "wb");
        if (!file) return false;
        uint8_t header[12] = {'M','E','P','1'};
        if (!checkpoint_.empty()) header[3] = '2';
        put32(header + 4, seed_);
        put32(header + 8, size());
        bool ok = std::fwrite(header, 1, sizeof header, file) == sizeof header;
        if (ok && !checkpoint_.empty())
            ok = std::fputc(int(checkpoint_.size()), file) != EOF &&
                 std::fwrite(checkpoint_.data(), 1, checkpoint_.size(), file) == checkpoint_.size();
        if (ok) ok = std::fwrite(data_.data(), 1, data_.size(), file) == data_.size();
        return std::fclose(file) == 0 && ok;
    }

    template<class Sample>
    bool next(Sample& sample, float& dt) {
        if (cursor_ >= size()) return false;
        const auto* p = &data_[cursor_++ * 8];
        sample.timeStamp = cursor_;
        sample.lx = p[0];
        sample.ly = p[1];
        sample.rx = p[2];
        sample.ry = p[3];
        sample.buttons = get16(p + 4);
        const auto ticks = get16(p + 6);
        if (ticks) dt = float(ticks) / 60000.f;
        return true;
    }

    unsigned size() const { return unsigned(data_.size() / 8); }
    unsigned cursor() const { return cursor_; }
    uint32_t seed() const { return seed_; }

private:
    static bool valid(uint32_t buttons, unsigned ticks) {
        return !(buttons & ~me_key::all) &&
               (buttons & (me_key::start | me_key::select)) != (me_key::start | me_key::select) &&
               (!ticks || (ticks >= 250 && ticks <= 3000));
    }
    static uint32_t get16(const uint8_t* in) { return in[0] | (uint32_t(in[1]) << 8); }
    static uint32_t get32(const uint8_t* in) { return get16(in) | (get16(in + 2) << 16); }
    static void put32(uint8_t* out, uint32_t x) {
        for (int i = 0; i < 4; ++i) out[i] = uint8_t(x >> (i * 8));
    }
    std::vector<uint8_t> data_;
    std::string checkpoint_;
    uint32_t seed_;
    unsigned cursor_ = 0;
};

}  // namespace amr::vita
