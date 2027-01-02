#include "core/vfs.h"
#include "ui_layout.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace amr {
namespace {

uint16_t le16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
uint32_t le32(const uint8_t* p) { return uint32_t(le16(p)) | uint32_t(le16(p + 2)) << 16; }
float le_float(const uint8_t* p) {
    const uint32_t bits = le32(p);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
bool read_at(std::FILE* file, uint32_t offset, void* data, size_t size) {
    return std::fseek(file, long(offset), SEEK_SET) == 0 && std::fread(data, 1, size, file) == size;
}
bool power_of_two(uint16_t n) { return n && !(n & (n - 1)); }

} // namespace

UiLayout::~UiLayout() { close(); }

void UiLayout::close() {
    if (file_) std::fclose(file_);
    file_ = nullptr;
    pages_.clear();
    quads_.clear();
    states_.clear();
}

bool UiLayout::load(const std::string& path, std::string* error) {
    close();
    auto fail = [&](const char* reason) {
        if (error) *error = reason;
        close();
        return false;
    };
    file_ = amr::vfs::open_stdio(path.c_str());
    if (!file_) return fail("image unavailable");
    uint8_t header[48];
    if (!read_at(file_, 0, header, sizeof header) || std::memcmp(header, "AUI1", 4) ||
        le16(header + 4) != 1 || le16(header + 6) != sizeof header)
        return fail("invalid AUI1 header");
    const uint32_t metadata_size = le32(header + 8);
    const uint32_t payload_size = le32(header + 12);
    if (uint64_t(metadata_size) + payload_size > 128u * 1024 * 1024)
        return fail("AUI1 exceeds the supported extent");
    payload_ = sizeof header + metadata_size;
    const uint32_t end = payload_ + payload_size;
    if (std::fseek(file_, 0, SEEK_END) || std::ftell(file_) != long(end))
        return fail("AUI1 length mismatch");

    uint8_t footer[20];
    if (payload_size < sizeof footer || !read_at(file_, end - sizeof footer, footer, sizeof footer) ||
        std::memcmp(footer, "UID1", 4)) return fail("native display lists missing");
    const uint32_t directory = le32(footer + 4);
    const uint32_t page_count = le32(footer + 8);
    const uint32_t state_count = le32(footer + 12);
    const uint32_t quad_count = le32(footer + 16);
    if (page_count > 256 || state_count > 512 || quad_count > 200000 ||
        uint64_t(directory) + page_count * 16u + state_count * 48u + quad_count * 48u +
            sizeof footer != payload_size) return fail("invalid display list directory");

    // Verify the exact file delivered to the render owner without keeping a
    // second in-memory copy of its atlas payload.
    Sha256 sha;
    std::vector<uint8_t> window(64 * 1024);
    if (std::fseek(file_, sizeof header, SEEK_SET)) return fail("AUI1 seek failed");
    for (uint32_t left = end - sizeof header; left;) {
        const size_t size = std::min<size_t>(left, window.size());
        if (std::fread(window.data(), 1, size, file_) != size) return fail("AUI1 read failed");
        sha.update(window.data(), size);
        left -= uint32_t(size);
    }
    const auto digest = sha.digest();
    if (std::memcmp(header + 16, digest.data(), digest.size())) return fail("AUI1 hash mismatch");

    if (std::fseek(file_, long(payload_ + directory), SEEK_SET)) return fail("directory seek failed");
    uint8_t row[48];
    for (uint32_t i = 0; i < page_count; ++i) {
        if (std::fread(row, 1, 16, file_) != 16) return fail("truncated atlas table");
        UiAtlasPage page{le32(row), le32(row + 4), le16(row + 8), le16(row + 10), row[12], row[13] == 1};
        if (!power_of_two(page.width) || !power_of_two(page.height) || page.width > 1024 ||
            page.height > 1024 ||
            (page.format != 4 && (page.width < 4 || page.height < 4)) || (page.format != 1 && page.format != 3 && page.format != 4) ||
            unsigned(page.width) * page.height / (page.format == 1 ? 2 : 1) != page.bytes ||
            uint64_t(page.offset) + page.bytes > directory) return fail("invalid atlas extent");
        pages_.push_back(page);
    }
    for (uint32_t i = 0; i < state_count; ++i) {
        if (std::fread(row, 1, sizeof row, file_) != sizeof row) return fail("truncated state table");
        const auto* stop = static_cast<const uint8_t*>(std::memchr(row, 0, 40));
        Range range{le32(row + 40), le32(row + 44)};
        if (!stop || stop == row || uint64_t(range.first) + range.count > quad_count ||
            !states_.emplace(std::string(reinterpret_cast<const char*>(row), size_t(stop - row)), range).second) return fail("invalid state range");
    }
    quads_.reserve(quad_count);
    for (uint32_t i = 0; i < quad_count; ++i) {
        if (std::fread(row, 1, sizeof row, file_) != sizeof row) return fail("truncated quad table");
        UiQuad q{le16(row), le16(row + 2), le_float(row + 4), le_float(row + 8),
                 le_float(row + 12), le_float(row + 16), le_float(row + 20), le_float(row + 24),
                 le_float(row + 28), le_float(row + 32), le_float(row + 36), le_float(row + 40),
                 {row[44], row[45], row[46], row[47]}};
        if (q.page >= pages_.size() || !std::isfinite(q.x) || !std::isfinite(q.y) ||
            !std::isfinite(q.ux) || !std::isfinite(q.uy) || !std::isfinite(q.vx) ||
            !std::isfinite(q.vy) || !(q.u0 >= 0 && q.u0 < q.u1 && q.u1 <= 1) ||
            !(q.v0 >= 0 && q.v0 < q.v1 && q.v1 <= 1)) return fail("invalid atlas quad");
        quads_.push_back(q);
    }
    return true;
}

bool UiLayout::read_page(uint16_t index, void* dest) const {
    if (!file_ || index >= pages_.size()) return false;
    const auto& p = pages_[index];
    return read_at(file_, payload_ + p.offset, dest, p.bytes);
}

std::vector<uint16_t> UiLayout::pinned_pages() const {
    auto pinned = movie_pages(UiAsset::Hud, "INT");
    for (uint16_t id = 0; id < pages_.size(); ++id)
        if (pages_[id].pinned && std::find(pinned.begin(), pinned.end(), id) == pinned.end())
            pinned.push_back(id);
    return pinned;
}

std::vector<uint16_t> UiLayout::movie_pages(UiAsset asset, const std::string& language) const {
    std::vector<uint16_t> pages;
    if (asset == UiAsset::Unknown) return pages;
    for (int n = asset == UiAsset::Hud ? 0 : 1; n <= 4; ++n) {
        const auto range = state(asset, language, n);
        for (uint32_t i = range.first; i < range.first + range.count; ++i) {
            const auto id = quads_[i].page;
            if (std::find(pages.begin(), pages.end(), id) == pages.end()) pages.push_back(id);
        }
        if (asset == UiAsset::Hud) break;
    }
    return pages;
}

UiLayout::Range UiLayout::state(UiAsset asset, const std::string& language, int n) const {
    std::string key = ui_asset_name(asset);
    if (asset == UiAsset::Hud) {
        auto it = states_.find(key);
        return it == states_.end() ? Range{} : it->second;
    }
    const std::string variant = ":" + std::to_string(n);
    auto it = states_.find(key + ":" + language + variant);
    if (it == states_.end() && language != "INT") it = states_.find(key + ":INT" + variant);
    return it == states_.end() ? Range{} : it->second;
}

void UiLayout::draws(const std::vector<UiView>& views, const std::string& language,
                     std::vector<UiDraw>& out) const {
    out.clear();
    if (!loaded()) return;
    for (const UiView& v : views) {
        const Range current = state(v.asset, language, v.page);
        if (v.asset == UiAsset::Hud) {
            const int roses = int(std::clamp((int64_t(v.hud.health_max) + 15) / 16, int64_t(0), int64_t(8)));
            const std::string teeth = std::to_string(std::max(0, v.hud.teeth));
            for (uint32_t i = current.first; i < current.first + current.count; ++i) {
                const auto& q = quads_[i];
                float alpha = 1;
                if (q.group >= 30 && q.group <= 39) continue;
                if (q.group >= 21 && q.group <= 24) {
                    if (q.group - 20 != v.hud.weapon) continue;
                } else if (q.group >= 1 && q.group <= 8) {
                    if (q.group > roses) continue;
                    const float fill = float(int64_t(v.hud.health) - 16 * (q.group - 1)) / 16;
                    alpha = 0.25f + 0.75f * std::clamp(fill, 0.f, 1.f);
                }
                out.push_back({&q, 0, 0, alpha, v.asset});
            }
            float x = 0;
            for (char digit : teeth) {
                for (uint32_t i = current.first; i < current.first + current.count; ++i)
                    if (quads_[i].group == 30 + digit - '0') out.push_back({&quads_[i], x, 0, 1, v.asset});
                x += 8.f;
            }
            continue;
        }
        const float y = 544.f * v.slide;
        if (v.asset == UiAsset::Journal || v.asset == UiAsset::Weapons || v.asset == UiAsset::Title) {
            for (uint32_t i = current.first; i < current.first + current.count; ++i) {
                const auto& q = quads_[i];
                float alpha = v.alpha;
                if (q.group >= 50 && q.group < 60 && q.group - 50 != v.selection) alpha *= 0.6f;
                if (q.group == 60) alpha *= !v.continue_enabled ? 0.28f : (v.selection ? 1.f : 0.6f);
                if (q.group == 61 && v.selection) alpha *= 0.6f;
                if (alpha <= 0) continue;
                const bool weapon_art = q.group >= 90 && q.group <= 93;
                if (weapon_art && q.group - 90 != v.selection) continue;
                if (q.group >= 70 && !weapon_art) {
                    const unsigned place = q.group / 10;
                    const int value = place == 7 ? v.hud.teeth :
                        (place == 8 || int(place) - 10 == v.selection ? v.cost : -1);
                    if (value < 0) continue;
                    float x = 0;
                    for (char digit : std::to_string(value)) {
                        if (digit - '0' == q.group % 10) out.push_back({&q, x, y, alpha, v.asset});
                        x += 8.f;
                    }
                } else {
                    out.push_back({&q, 0, y, alpha, v.asset});
                }
            }
            continue;
        }
        auto add = [&](Range range, int group, float alpha) {
            if (alpha <= 0) return;
            for (uint32_t i = range.first; i < range.first + range.count; ++i)
                if (quads_[i].group == group) out.push_back({&quads_[i], 0, y, alpha, v.asset});
        };
        add(current, 0, v.base_alpha);
        if (v.outgoing_alpha > 0) add(state(v.asset, language, v.outgoing_page), 1, v.outgoing_alpha);
        add(current, 1, v.alpha);
    }
}

} // namespace amr
