#include "core/vfs.h"
#include "core/screen_film.h"

#include <algorithm>
#include <cstring>

#include "core/gxm_swizzle.h"
#include "core/lz_block.h"
#include "core/screen_ink.h"

namespace amr {

bool ScreenFilm::open(const std::string& path, std::string& why) {
    close();
    const auto fail = [&](const char* what) {
        why = path + ": " + what;
        close();
        return false;
    };
    file_ = amr::vfs::open_stdio(path.c_str());
    if (!file_) return fail("cannot open");
    std::setvbuf(file_, nullptr, _IONBF, 0);  // whole pictures are read, straight to their place
    if (std::fread(&header_, sizeof header_, 1, file_) != 1 || std::memcmp(header_.magic, "MSF1", 4) != 0) return fail("not a film");
    const auto& h = header_;
    const bool in_rows = h.flags & kScreenFilmRows;
    const auto side = [&](unsigned n) { return n >= 4 && n <= 1024 && !(n & (in_rows ? 3 : n - 1)); };
    if (!side(h.width) || !side(h.height) || !h.pictures || h.pictures > 100000 || !(h.rate > 0 && h.rate <= 60) ||
        !h.path || h.path > 512 || !h.packed || h.packed > h.bytes() * 2) return fail("bad header");
    movie_.resize(h.path);
    offsets_.resize(h.pictures + 1);
    if (std::fread(movie_.data(), 1, movie_.size(), file_) != movie_.size() ||
        std::fread(offsets_.data(), 4, offsets_.size(), file_) != offsets_.size()) return fail("cut");
    place_ = uint32_t(sizeof header_ + movie_.size() + offsets_.size() * 4);
    if (offsets_[0] != place_) return fail("bad table");
    // Each picture has the size of its unpacked form in front.
    for (size_t i = 0; i < h.pictures; ++i)
        if (offsets_[i + 1] < offsets_[i] + 4 || offsets_[i + 1] - offsets_[i] > h.packed) return fail("bad table");
    packed_.resize(h.packed);
    raw_.resize(h.mask() + h.bytes());
    picture_.assign(in_rows ? 0 : h.bytes(), 0);
    at_ = 0;
    return true;
}

void ScreenFilm::close() {
    if (file_) std::fclose(file_);
    file_ = nullptr;
}

bool ScreenFilm::next(std::string& why) {
    const auto fail = [&](const char* what) {
        why = movie_ + ": " + what;
        return false;
    };
    if (!file_) return fail("closed");
    if (at_ == header_.pictures) at_ = 0;
    const uint32_t from = offsets_[at_], bytes = offsets_[at_ + 1] - from;
    if (from != place_ && std::fseek(file_, long(from), SEEK_SET) != 0) return fail("cannot seek");
    if (std::fread(packed_.data(), 1, bytes, file_) != bytes) return fail("cannot read");
    place_ = from + bytes;
    uint32_t size;
    std::memcpy(&size, packed_.data(), 4);
    const size_t mask = header_.mask(), blocks = header_.blocks();
    if (size < mask || size > raw_.size() || !lz4_block_decode(packed_.data() + 4, bytes - 4, raw_.data(), size))
        return fail("damaged picture");
    size_t changed = 0;
    for (size_t i = 0; i < mask; ++i) for (unsigned b = raw_[i]; b; b &= b - 1) ++changed;
    if (size != mask + changed * 8 || (at_ == 0 && changed != blocks)) return fail("damaged picture");
    const uint8_t* from_block = raw_.data() + mask;
    for (size_t i = 0; i < blocks && !picture_.empty(); ++i) {
        if (!(i & 7) && !raw_[i / 8]) { i += 7; continue; }  // blocks are a multiple of 8, or the last byte is short
        if (raw_[i / 8] >> (i & 7) & 1) {
            std::memcpy(picture_.data() + i * 8, from_block, 8);
            from_block += 8;
        }
    }
    ++at_;
    return true;
}

void ScreenFilm::draw(uint32_t* pixels, size_t stride, const ScreenInk* ink) const {
    size_t inked = 0;
    if (!(header_.flags & kScreenFilmRows) || !at_) return;
    const size_t wide = header_.width / 4, blocks = header_.blocks();
    const uint8_t* from = raw_.data() + header_.mask();
    for (size_t i = 0; i < blocks; ++i) {
        if (!(i & 7) && !raw_[i / 8]) { i += 7; continue; }
        if (!(raw_[i / 8] >> (i & 7) & 1)) continue;
        uint16_t c[2];
        uint32_t bits, colour[4];
        std::memcpy(c, from, 4);
        std::memcpy(&bits, from + 4, 4);
        from += 8;
        unsigned part[4][3];
        for (int k = 0; k < 2; ++k) {
            const unsigned r = c[k] >> 11, g = c[k] >> 5 & 63, b = c[k] & 31;
            part[k][0] = r << 3 | r >> 2, part[k][1] = g << 2 | g >> 4, part[k][2] = b << 3 | b >> 2;
        }
        for (int k = 0; k < 3; ++k) {
            const unsigned a = part[0][k], b = part[1][k];
            part[2][k] = c[0] > c[1] ? (2 * a + b) / 3 : (a + b) / 2;
            part[3][k] = c[0] > c[1] ? (a + 2 * b) / 3 : 0;
        }
        for (int k = 0; k < 4; ++k) colour[k] = 0xff000000u | part[k][2] << 16 | part[k][1] << 8 | part[k][0];
        uint32_t* to = pixels + i / wide * 4 * stride + i % wide * 4;
        uint32_t own[16];  // one write to the screen: the words do not blink
        for (int k = 0; k < 16; ++k, bits >>= 2) own[k] = colour[bits & 3];
        if (ink) ink->mix(i, own, &inked);
        for (int y = 0; y < 4; ++y, to += stride) std::memcpy(to, own + y * 4, 16);
    }
}

ScreenFilmWriter::ScreenFilmWriter(int width, int height, float rate, uint32_t flags, std::string movie)
    : movie_(std::move(movie)) {
    header_.width = uint16_t(width);
    header_.height = uint16_t(height);
    header_.rate = rate;
    header_.flags = flags;
    header_.path = uint32_t(movie_.size());
}

namespace {
// The three colours of each pixel of a block, as the GPU shows them.
void pixels(const uint8_t* block, int out[48]) {
    uint16_t c[2];
    uint32_t bits;
    std::memcpy(c, block, 4);
    std::memcpy(&bits, block + 4, 4);
    int colour[4][3];
    for (int i = 0; i < 2; ++i) {
        const int r = c[i] >> 11, g = c[i] >> 5 & 63, b = c[i] & 31;
        colour[i][0] = r << 3 | r >> 2; colour[i][1] = g << 2 | g >> 4; colour[i][2] = b << 3 | b >> 2;
    }
    for (int k = 0; k < 3; ++k) {
        const int a = colour[0][k], b = colour[1][k];
        colour[2][k] = c[0] > c[1] ? (2 * a + b) / 3 : (a + b) / 2;
        colour[3][k] = c[0] > c[1] ? (a + 2 * b) / 3 : 0;
    }
    for (int i = 0; i < 16; ++i) for (int k = 0; k < 3; ++k) out[i * 3 + k] = colour[bits >> (2 * i) & 3][k];
}
}  // namespace

bool ScreenFilmWriter::add(const std::vector<uint8_t>& rows, float kept) {
    const size_t blocks = header_.blocks(), mask = header_.mask();
    std::vector<uint8_t> order;
    std::string why;
    if (rows.size() != header_.bytes() || (!(header_.flags & kScreenFilmRows) &&
        !gxm_swizzle_mip(rows.data(), rows.size(), header_.width / 4, header_.height / 4, 8, &order, &why))) return false;
    if (header_.flags & kScreenFilmRows) order = rows;
    const bool first = shown_.empty();
    if (first) shown_ = order;
    std::vector<uint8_t> raw(mask, 0), packed;
    for (size_t i = 0; i < blocks; ++i) {
        const uint8_t* now = order.data() + i * 8;
        uint8_t* before = shown_.data() + i * 8;
        if (!first) {
            if (!std::memcmp(now, before, 8)) continue;
            int a[48], b[48];
            pixels(now, a);
            pixels(before, b);
            float error = 0;
            for (int k = 0; k < 48; ++k) error += float((a[k] - b[k]) * (a[k] - b[k]));
            if (error < kept * 48) continue;
        }
        raw[i / 8] |= uint8_t(1u << (i & 7));
        raw.insert(raw.end(), now, now + 8);
        std::memcpy(before, now, 8);
    }
    if (!lz4_block_encode(raw.data(), raw.size(), &packed)) return false;
    const uint32_t size = uint32_t(raw.size());
    const auto* head = reinterpret_cast<const uint8_t*>(&size);
    body_.insert(body_.end(), head, head + 4);
    body_.insert(body_.end(), packed.begin(), packed.end());
    ends_.push_back(uint32_t(body_.size()));
    header_.packed = std::max(header_.packed, uint32_t(packed.size()) + 4);
    ++header_.pictures;
    return true;
}

std::vector<uint8_t> ScreenFilmWriter::finish() const {
    std::vector<uint8_t> out;
    const auto put = [&](const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        out.insert(out.end(), p, p + n);
    };
    const uint32_t start = uint32_t(sizeof header_ + movie_.size() + (ends_.size() + 1) * 4);
    put(&header_, sizeof header_);
    put(movie_.data(), movie_.size());
    put(&start, 4);
    for (const uint32_t end : ends_) {
        const uint32_t at = start + end;
        put(&at, 4);
    }
    put(body_.data(), body_.size());
    return out;
}

}  // namespace amr
