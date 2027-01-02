#include "core/vfs.h"
#include "texture.h"
#include "mesh.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef AMR_TEXTURE_PS3_ZLIB
#include <zlib.h>
#endif
#ifdef ME_TEXTURE_LZO
#include <lzo/lzo1x.h>
#endif

#include "props.h"

namespace amr {

bool ps3_texture_support() {
#ifdef AMR_TEXTURE_PS3_ZLIB
    return true;
#else
    return false;
#endif
}

namespace {

constexpr uint32_t kBulkStoreInSeparateFile = 0x01;
constexpr uint32_t kBulkCompressedZlib = 0x02;
constexpr uint32_t kBulkCompressedLzo = 0x10;
constexpr uint32_t kBulkUnused = 0x20;
constexpr uint32_t kBulkSeparateData = 0x40;
constexpr uint32_t kBulkCompressedLzx = 0x80;
constexpr uint32_t kBulkCompressedMask =
    kBulkCompressedZlib | kBulkCompressedLzo | kBulkCompressedLzx;

constexpr uint32_t kChunkTag = 0x9E2A83C1u;
constexpr int kLzxWindowBits = 17;
constexpr int kLzxWindowSize = 1 << kLzxWindowBits;
constexpr int kLzxPositionSlots = kLzxWindowBits * 2;

struct FormatInfo {
    int block_w = 0;
    int block_h = 0;
    int bytes_per_block = 0;
    int align_x = 0;
    int align_y = 0;
};

FormatInfo format_info(TextureFormat f) {
    switch (f) {
    case TextureFormat::DXT1:
        return {4, 4, 8, 128, 128};
    case TextureFormat::DXT3:
    case TextureFormat::DXT5:
        return {4, 4, 16, 128, 128};
    case TextureFormat::A8R8G8B8:
    case TextureFormat::B8G8R8A8:
        return {1, 1, 4, 32, 32};
    case TextureFormat::G8:
        return {1, 1, 1, 64, 64};
    case TextureFormat::RGBA16F:
        return {1, 1, 8, 8, 8};
    case TextureFormat::RGB9E5:
        return {1, 1, 4, 8, 8};
    default:
        return {};
    }
}

// EPixelFormat values for a cooked enum byte. PF_A8R8G8B8 was renamed
// PF_B8G8R8A8 and shares its value.
TextureFormat format_from_epixel(uint8_t v) {
    switch (v) {
    case 2: return TextureFormat::B8G8R8A8;
    case 3: return TextureFormat::G8;
    case 5: return TextureFormat::DXT1;
    case 6: return TextureFormat::DXT3;
    case 7: return TextureFormat::DXT5;
    default: return TextureFormat::Unknown;
    }
}

int align_up(int v, int a) { return (v + a - 1) / a * a; }

// ---------------------------------------------------------------------------
// LZX
// ---------------------------------------------------------------------------

// LZX bitstream: 16-bit little-endian words, bits taken from the top of each
// word. This is the layout documented for Microsoft's LZX (CAB) format.
class LzxBits {
public:
    LzxBits(const uint8_t* data, size_t size) : d_(data), n_(size) {}

    bool ok() const { return ok_; }

    bool need(int n) {
        while (bits_ < n) {
            if (pos_ + 1 >= n_) {
                ok_ = false;
                return false;
            }
            uint32_t w = uint32_t(d_[pos_]) | (uint32_t(d_[pos_ + 1]) << 8);
            pos_ += 2;
            buf_ = (buf_ << 16) | w;
            bits_ += 16;
        }
        return true;
    }

    uint32_t read(int n) {
        if (n <= 0) return 0;
        if (!need(n)) return 0;
        uint32_t v = uint32_t((buf_ >> (bits_ - n)) & ((uint64_t(1) << n) - 1));
        bits_ -= n;
        if (bits_ == 0) {
            buf_ = 0;
        } else {
            buf_ &= (uint64_t(1) << bits_) - 1;
        }
        return v;
    }



    // Drops the rest of the current 16-bit word (used by uncompressed blocks).
    void align_word() {
        bits_ = 0;
        buf_ = 0;
    }

    void skip_byte() {
        align_word();
        if (pos_ < n_) ++pos_;
    }



    bool read_bytes(uint8_t* dst, size_t n) {
        align_word();
        if (pos_ + n > n_) {
            ok_ = false;
            return false;
        }
        std::memcpy(dst, d_ + pos_, n);
        pos_ += n;
        return true;
    }

private:
    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    size_t pos_ = 0;
    uint64_t buf_ = 0;
    int bits_ = 0;
    bool ok_ = true;
};

struct HuffTable {
    uint32_t count[17]{};
    uint32_t first_code[17]{};
    uint32_t first_symbol[17]{};
    std::vector<uint16_t> symbols;  // sorted by (code length, symbol index)
    bool empty = true;

    bool build(const uint8_t* lens, int symbols_count) {
        std::memset(count, 0, sizeof count);
        std::memset(first_code, 0, sizeof first_code);
        std::memset(first_symbol, 0, sizeof first_symbol);
        symbols.clear();
        for (int i = 0; i < symbols_count; ++i) {
            if (lens[i] > 16) return false;
            if (lens[i]) ++count[lens[i]];
        }
        // Kraft check: over-subscribed trees are invalid, incomplete ones are
        // allowed (the LENGTH tree is often empty and the main tree may leave
        // unused codes).
        int left = 1;
        for (int len = 1; len <= 16; ++len) {
            left <<= 1;
            left -= int(count[len]);
            if (left < 0) return false;
        }
        uint32_t code = 0, index = 0;
        for (int len = 1; len <= 16; ++len) {
            first_code[len] = code;
            first_symbol[len] = index;
            code = (code + count[len]) << 1;
            for (int sym = 0; sym < symbols_count; ++sym)
                if (lens[sym] == len) symbols.push_back(uint16_t(sym));
            index += count[len];
        }
        empty = symbols.empty();
        return true;
    }

    int decode(LzxBits& bits) const {
        uint32_t code = 0;
        for (int len = 1; len <= 16; ++len) {
            code = (code << 1) | bits.read(1);
            if (!bits.ok()) return -1;
            if (code >= first_code[len] && code - first_code[len] < count[len]) {
                const size_t i = first_symbol[len] + (code - first_code[len]);
                return i < symbols.size() ? symbols[i] : -1;
            }
        }
        return -1;
    }
};

// Reads a run of code lengths with the pretree delta encoding. `lens` keeps
// the previous block's values, because each entry is encoded as a delta
// modulo 17.
bool read_lzx_lengths(LzxBits& bits, uint8_t* lens, int first, int last) {
    uint8_t pretree_lens[20];
    for (int i = 0; i < 20; ++i) pretree_lens[i] = uint8_t(bits.read(4));
    if (!bits.ok()) return false;
    HuffTable pretree;
    if (!pretree.build(pretree_lens, 20)) return false;
    if (pretree.empty) return false;

    int x = first;
    while (x < last) {
        const int z = pretree.decode(bits);
        if (z < 0) return false;
        if (z == 17) {
            const int run = int(bits.read(4)) + 4;
            if (x + run > last) return false;
            for (int i = 0; i < run; ++i) lens[x++] = 0;
        } else if (z == 18) {
            const int run = int(bits.read(5)) + 20;
            if (x + run > last) return false;
            for (int i = 0; i < run; ++i) lens[x++] = 0;
        } else if (z == 19) {
            const int run = int(bits.read(1)) + 4;
            const int z2 = pretree.decode(bits);
            if (z2 < 0 || x + run > last) return false;
            int v = int(lens[x]) - z2;
            if (v < 0) v += 17;
            for (int i = 0; i < run; ++i) lens[x++] = uint8_t(v);
        } else {
            int v = int(lens[x]) - z;
            if (v < 0) v += 17;
            lens[x++] = uint8_t(v);
        }
    }
    return bits.ok();
}

const uint32_t kPositionBase[51] = {
    0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256,
    384, 512, 768, 1024, 1536, 2048, 3072, 4096, 6144, 8192, 12288,
    16384, 24576, 32768, 49152, 65536, 98304, 131072, 196608, 262144,
    393216, 524288, 655360, 786432, 917504, 1048576, 1179648, 1310720,
    1441792, 1572864, 1703936, 1835008, 1966080, 2097152};

const uint8_t kExtraBits[51] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16,
    17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17};

uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}

}  // namespace

const char* texture_format_name(TextureFormat f) {
    switch (f) {
    case TextureFormat::DXT1: return "PF_DXT1";
    case TextureFormat::DXT3: return "PF_DXT3";
    case TextureFormat::DXT5: return "PF_DXT5";
    case TextureFormat::A8R8G8B8: return "PF_A8R8G8B8";
    case TextureFormat::B8G8R8A8: return "PF_B8G8R8A8";
    case TextureFormat::G8: return "PF_G8";
    case TextureFormat::RGBA16F: return "RGBA16F";
    case TextureFormat::RGB9E5: return "RGB9E5";
    default: return "PF_Unknown";
    }
}

TextureFormat texture_format_from_name(const std::string& name) {
    if (name == "PF_DXT1") return TextureFormat::DXT1;
    if (name == "PF_DXT3") return TextureFormat::DXT3;
    if (name == "PF_DXT5") return TextureFormat::DXT5;
    if (name == "PF_A8R8G8B8") return TextureFormat::A8R8G8B8;
    if (name == "PF_B8G8R8A8") return TextureFormat::B8G8R8A8;
    if (name == "PF_G8") return TextureFormat::G8;
    if (name == "RGBA16F") return TextureFormat::RGBA16F;
    if (name == "RGB9E5") return TextureFormat::RGB9E5;
    return TextureFormat::Unknown;
}

bool lzx_decompress(const uint8_t* src, size_t src_size, size_t out_size,
                    std::vector<uint8_t>* out, std::string* error) {
    if (!out) return false;
    if (out_size == 0) {
        out->clear();
        return true;
    }
    // LZX decoders fake two zero bytes at end of input (libmspack's
    // read_input does the same): the final Huffman code may run into them.
    std::vector<uint8_t> padded;
    const uint8_t* data = src;
    size_t size = src_size;
    if (src && src_size) {
        padded.assign(src, src + src_size);
        padded.push_back(0);
        padded.push_back(0);
        data = padded.data();
        size = padded.size();
    }
    LzxBits bits(data, size);
    uint8_t main_lens[656];
    uint8_t length_lens[249];
    uint8_t aligned_lens[8];
    std::memset(main_lens, 0, sizeof main_lens);
    std::memset(length_lens, 0, sizeof length_lens);
    std::memset(aligned_lens, 0, sizeof aligned_lens);

    // Stream header: one bit (Intel E8 translation present) and, when set,
    // a 32-bit file size. Textures do not use the translation, but the bits
    // are still part of the stream.
    if (bits.read(1)) {
        bits.read(16);
        bits.read(16);
    }

    std::vector<uint8_t> window(kLzxWindowSize, 0);
    uint32_t window_pos = 0;
    uint32_t r0 = 1, r1 = 1, r2 = 1;
    uint32_t block_remaining = 0;
    uint32_t block_length = 0;
    uint32_t block_type = 0;
    const uint32_t main_symbols = 256 + uint32_t(kLzxPositionSlots) * 8;

    out->assign(out_size, 0);
    size_t produced = 0;
    HuffTable main, length, aligned;

    while (produced < out_size) {
        if (block_remaining == 0) {
            if (block_type == 3 && (block_length & 1)) bits.skip_byte();
            block_type = bits.read(3);
            const uint32_t hi = bits.read(16);
            const uint32_t lo = bits.read(8);
            block_length = (hi << 8) | lo;
            block_remaining = block_length;
            if (!bits.ok() || block_length == 0) {
                if (error) *error = "LZX: bad block header";
                return false;
            }
            if (block_type == 1 || block_type == 2) {
                if (block_type == 2) {
                    for (int i = 0; i < 8; ++i) aligned_lens[i] = uint8_t(bits.read(3));
                    if (!aligned.build(aligned_lens, 8)) {
                        if (error) *error = "LZX: bad aligned tree";
                        return false;
                    }
                }
                if (!read_lzx_lengths(bits, main_lens, 0, 256) ||
                    !read_lzx_lengths(bits, main_lens, 256, int(main_symbols))) {
                    if (error) *error = "LZX: bad main lengths";
                    return false;
                }
                if (!main.build(main_lens, int(main_symbols))) {
                    if (error) *error = "LZX: bad main tree";
                    return false;
                }
                if (!read_lzx_lengths(bits, length_lens, 0, 249) ||
                    !length.build(length_lens, 249)) {
                    if (error) *error = "LZX: bad length tree";
                    return false;
                }
            } else if (block_type == 3) {
                bits.align_word();
                uint8_t stored[12];
                if (!bits.read_bytes(stored, 12)) {
                    if (error) *error = "LZX: truncated uncompressed header";
                    return false;
                }
                r0 = le32(stored);
                r1 = le32(stored + 4);
                r2 = le32(stored + 8);
            } else {
                if (error) *error = "LZX: unknown block type";
                return false;
            }
        }

        const size_t run = std::min<size_t>(block_remaining, out_size - produced);
        if (block_type == 3) {
            if (!bits.read_bytes(out->data() + produced, run)) {
                if (error) *error = "LZX: truncated uncompressed block";
                return false;
            }
            for (size_t i = 0; i < run; ++i) {
                window[window_pos] = out->at(produced + i);
                window_pos = (window_pos + 1) & (kLzxWindowSize - 1);
            }
            produced += run;
            block_remaining -= uint32_t(run);
            continue;
        }

        const size_t target = produced + run;
        while (produced < target) {
            // UE3's LZX streams pad each 32 KiB output frame to a 16-bit word
            // boundary; the reference decoder's input refill does the same.
            if (produced != 0 && (produced & 32767) == 0) bits.align_word();
            const int sym = main.decode(bits);
            if (sym < 0) {
                if (error) *error = "LZX: bad main symbol";
                return false;
            }
            if (sym < 256) {
                const uint8_t v = uint8_t(sym);
                out->at(produced++) = v;
                window[window_pos] = v;
                window_pos = (window_pos + 1) & (kLzxWindowSize - 1);
                continue;
            }
            int main_element = sym - 256;
            int match_length = main_element & 7;
            const int slot = main_element >> 3;
            if (match_length == 7) {
                if (length.empty) {
                    if (error) *error = "LZX: length tree needed but empty";
                    return false;
                }
                const int footer = length.decode(bits);
                if (footer < 0) {
                    if (error) *error = "LZX: bad length symbol";
                    return false;
                }
                match_length += footer;
            }
            match_length += 2;

            uint32_t match_offset = 0;
            switch (slot) {
            case 0:
                match_offset = r0;
                break;
            case 1:
                match_offset = r1;
                r1 = r0;
                r0 = match_offset;
                break;
            case 2:
                match_offset = r2;
                r2 = r0;
                r0 = match_offset;
                break;
            case 3:
                match_offset = 1;
                r2 = r1;
                r1 = r0;
                r0 = 1;
                break;
            default: {
                if (slot >= 51) {
                    if (error) *error = "LZX: bad position slot";
                    return false;
                }
                const int extra = kExtraBits[slot];
                match_offset = kPositionBase[slot] - 2;
                if (block_type == 2) {
                    if (extra > 3) {
                        match_offset += bits.read(extra - 3) << 3;
                        const int ab = aligned.decode(bits);
                        if (ab < 0) {
                            if (error) *error = "LZX: bad aligned symbol";
                            return false;
                        }
                        match_offset += uint32_t(ab);
                    } else if (extra == 3) {
                        const int ab = aligned.decode(bits);
                        if (ab < 0) {
                            if (error) *error = "LZX: bad aligned symbol";
                            return false;
                        }
                        match_offset += uint32_t(ab);
                    } else if (extra > 0) {
                        match_offset += bits.read(extra);
                    } else {
                        match_offset = 1;
                    }
                } else {
                    match_offset += bits.read(extra);
                }
                r2 = r1;
                r1 = r0;
                r0 = match_offset;
                break;
            }
            }
            if (!bits.ok() || match_offset == 0 || match_offset > uint32_t(kLzxWindowSize) ||
                match_offset > produced) {
                if (error) *error = "LZX: invalid match offset";
                return false;
            }
            if (produced + size_t(match_length) > target) {
                if (error) *error = "LZX: match past block end";
                return false;
            }
            for (int i = 0; i < match_length; ++i) {
                const uint8_t v =
                    window[(window_pos + kLzxWindowSize - match_offset) & (kLzxWindowSize - 1)];
                out->at(produced++) = v;
                window[window_pos] = v;
                window_pos = (window_pos + 1) & (kLzxWindowSize - 1);
            }
        }
        block_remaining -= uint32_t(run);
    }
    return bits.ok();
}

bool decompress_bulk_chunk(const uint8_t* src, size_t src_size, size_t out_size,
                           std::vector<uint8_t>* out, std::string* error) {
    if (!src || !out) return false;
    if (src_size < 16) {
        if (error) *error = "bulk chunk: truncated header";
        return false;
    }
    Reader r(src, src_size, true);
    const uint32_t tag = r.u32();
    const int32_t block_size = r.i32();
    const int32_t compressed = r.i32();
    const int32_t uncompressed = r.i32();
    if (tag != kChunkTag || block_size <= 0 || compressed < 0 || uncompressed < 0) {
        if (error) *error = "bulk chunk: bad header";
        return false;
    }
    if (size_t(uncompressed) != out_size) {
        if (error) *error = "bulk chunk: size mismatch";
        return false;
    }
    struct Block {
        int32_t compressed;
        int32_t uncompressed;
    };
    std::vector<Block> blocks;
    int64_t csum = 0, usum = 0;
    while (csum < compressed && usum < uncompressed) {
        const int32_t c = r.i32();
        const int32_t u = r.i32();
        if (!r.ok() || c <= 0 || u <= 0) {
            if (error) *error = "bulk chunk: bad block table";
            return false;
        }
        blocks.push_back({c, u});
        csum += c;
        usum += u;
    }
    if (csum != compressed || usum != uncompressed ||
        r.pos() + size_t(compressed) > src_size) {
        if (error) *error = "bulk chunk: block table does not match sizes";
        return false;
    }
    out->clear();
    out->reserve(out_size);
    size_t pos = r.pos();
    for (const Block& b : blocks) {
        // UE3 stores each LZX block as a run of segments, each prefixed by a
        // 2-byte compressed size, or 0xFF + 2-byte uncompressed size + 2-byte
        // compressed size. UE Viewer's mspack_read does the same stripping.
        std::vector<uint8_t> stream;
        size_t sp = 0;
        const uint8_t* sdata = src + pos;
        const size_t ssize = size_t(b.compressed);
        while (sp < ssize) {
            size_t n = 0;
            if (sdata[sp] == 0xFF) {
                if (sp + 5 > ssize) break;  // trailing padding
                n = (size_t(sdata[sp + 3]) << 8) | sdata[sp + 4];
                sp += 5;
            } else {
                if (sp + 2 > ssize) break;
                n = (size_t(sdata[sp]) << 8) | sdata[sp + 1];
                sp += 2;
            }
            if (n == 0) break;  // trailing padding
            if (n > ssize - sp) n = ssize - sp;
            stream.insert(stream.end(), sdata + sp, sdata + sp + n);
            sp += n;
        }
        std::vector<uint8_t> part;
        if (!lzx_decompress(stream.data(), stream.size(), size_t(b.uncompressed), &part,
                            error)) {
            return false;
        }
        out->insert(out->end(), part.begin(), part.end());
        pos += size_t(b.compressed);
    }
    if (out->size() != out_size) {
        if (error) *error = "bulk chunk: decompressed size mismatch";
        return false;
    }
    return true;
}

uint32_t xbox360_tiled_offset(int x, int y, int width_in_blocks, int log2_bytes_per_block) {
    const int aligned_width = (width_in_blocks + 31) & ~31;
    const int macro =
        ((x >> 5) + (y >> 5) * (aligned_width >> 5)) << (log2_bytes_per_block + 7);
    const int micro = ((x & 7) + ((y & 0xE) << 2)) << log2_bytes_per_block;
    const int offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
    return uint32_t((((offset & ~0x1FF) << 3) + ((y & 16) << 7) +
                     ((offset & 0x1C0) << 2) +
                     (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F)) >>
                    log2_bytes_per_block);
}

bool untile_xbox360(const uint8_t* src, size_t src_size, int width, int height,
                    TextureFormat format, std::vector<uint8_t>* out) {
    if (!src || !out) return false;
    const FormatInfo info = format_info(format);
    if (info.bytes_per_block <= 0 || width <= 0 || height <= 0) return false;
    const int aligned_w = align_up(width, info.align_x);
    const int aligned_h = align_up(height, info.align_y);
    const int tiled_w = aligned_w / info.block_w;
    const int tiled_h = aligned_h / info.block_h;
    const int blocks_w = (width + info.block_w - 1) / info.block_w;
    const int blocks_h = (height + info.block_h - 1) / info.block_h;
    const size_t needed = size_t(tiled_w) * size_t(tiled_h) * size_t(info.bytes_per_block);
    if (src_size < needed) return false;

    int sx_offset = 0, sy_offset = 0;
    // Small mips share one Xenos tile with the levels below them and are
    // aligned to its bottom-right corner; 16 texels is the documented case.
    if (tiled_w >= blocks_w * 2 && width == 16) sx_offset = blocks_w;
    if (tiled_h >= blocks_h * 2 && height == 16) sy_offset = blocks_h;
    int log_bpb = 0;
    while ((1 << log_bpb) < info.bytes_per_block) ++log_bpb;

    out->assign(size_t(blocks_w) * size_t(blocks_h) * size_t(info.bytes_per_block), 0);
    for (int dy = 0; dy < blocks_h; ++dy) {
        for (int dx = 0; dx < blocks_w; ++dx) {
            const uint32_t swz =
                xbox360_tiled_offset(dx + sx_offset, dy + sy_offset, tiled_w, log_bpb);
            if (swz >= uint32_t(tiled_w) * uint32_t(tiled_h)) return false;
            const size_t sy = swz / size_t(tiled_w);
            const size_t sx = swz % size_t(tiled_w);
            const size_t si = (sy * size_t(tiled_w) + sx) * size_t(info.bytes_per_block);
            const size_t di = (size_t(dy) * size_t(blocks_w) + size_t(dx)) *
                              size_t(info.bytes_per_block);
            std::memcpy(out->data() + di, src + si, size_t(info.bytes_per_block));
        }
    }
    return true;
}

void swap_texture_words(uint8_t* data, size_t size, TextureFormat format) {
    if (!data) return;
    if (format == TextureFormat::DXT1 || format == TextureFormat::DXT3 ||
        format == TextureFormat::DXT5) {
        for (size_t i = 0; i + 1 < size; i += 2) std::swap(data[i], data[i + 1]);
    } else if (format == TextureFormat::A8R8G8B8 || format == TextureFormat::B8G8R8A8) {
        for (size_t i = 0; i + 3 < size; i += 4) {
            std::swap(data[i], data[i + 3]);
            std::swap(data[i + 1], data[i + 2]);
        }
    }
}

namespace {

void rgb565(uint16_t c, uint8_t* r, uint8_t* g, uint8_t* b) {
    *r = uint8_t(((c >> 11) & 31) * 255 / 31);
    *g = uint8_t(((c >> 5) & 63) * 255 / 63);
    *b = uint8_t((c & 31) * 255 / 31);
}

void decode_bc1_colors(const uint8_t* block, bool force_four, uint8_t colors[4][4]) {
    const uint16_t c0 = uint16_t(block[0] | (block[1] << 8));
    const uint16_t c1 = uint16_t(block[2] | (block[3] << 8));
    rgb565(c0, &colors[0][0], &colors[0][1], &colors[0][2]);
    rgb565(c1, &colors[1][0], &colors[1][1], &colors[1][2]);
    colors[0][3] = colors[1][3] = 255;
    if (force_four || c0 > c1) {
        for (int i = 0; i < 3; ++i) {
            colors[2][i] = uint8_t((2 * colors[0][i] + colors[1][i]) / 3);
            colors[3][i] = uint8_t((colors[0][i] + 2 * colors[1][i]) / 3);
        }
        colors[2][3] = colors[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i)
            colors[2][i] = uint8_t((colors[0][i] + colors[1][i]) / 2);
        colors[2][3] = 255;
        colors[3][0] = colors[3][1] = colors[3][2] = 0;
        colors[3][3] = 0;
    }
}

void decode_dxt_block(const uint8_t* block, TextureFormat format, int bx, int by, int width,
                      int height, std::vector<uint8_t>* rgba) {
    uint8_t colors[4][4];
    if (format == TextureFormat::DXT1) {
        decode_bc1_colors(block, false, colors);
    } else {
        decode_bc1_colors(block + 8, true, colors);
    }
    uint8_t alpha[16];
    if (format == TextureFormat::DXT3) {
        uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) bits |= uint64_t(block[i]) << (8 * i);
        for (int p = 0; p < 16; ++p) alpha[p] = uint8_t(((bits >> (4 * p)) & 0xF) * 17);
    } else if (format == TextureFormat::DXT5) {
        const uint8_t a0 = block[0], a1 = block[1];
        uint64_t bits = 0;
        for (int i = 0; i < 6; ++i) bits |= uint64_t(block[2 + i]) << (8 * i);
        uint8_t table[8];
        table[0] = a0;
        table[1] = a1;
        if (a0 > a1) {
            for (int i = 0; i < 6; ++i) table[2 + i] = uint8_t(((6 - i) * a0 + (1 + i) * a1) / 7);
        } else {
            for (int i = 0; i < 4; ++i) table[2 + i] = uint8_t(((4 - i) * a0 + (1 + i) * a1) / 5);
            table[6] = 0;
            table[7] = 255;
        }
        for (int p = 0; p < 16; ++p) alpha[p] = table[(bits >> (3 * p)) & 7];
    } else {
        for (int p = 0; p < 16; ++p) alpha[p] = 255;
    }

    uint32_t indices = 0;
    const uint8_t* idx = (format == TextureFormat::DXT1) ? block + 4 : block + 12;
    for (int i = 0; i < 4; ++i) indices |= uint32_t(idx[i]) << (8 * i);
    for (int py = 0; py < 4; ++py) {
        const int y = by * 4 + py;
        if (y >= height) break;
        for (int px = 0; px < 4; ++px) {
            const int x = bx * 4 + px;
            if (x >= width) break;
            const int sel = int((indices >> (2 * (py * 4 + px))) & 3);
            uint8_t* dst = rgba->data() + (size_t(y) * size_t(width) + size_t(x)) * 4;
            dst[0] = colors[sel][0];
            dst[1] = colors[sel][1];
            dst[2] = colors[sel][2];
            dst[3] = (format == TextureFormat::DXT1) ? colors[sel][3] : alpha[py * 4 + px];
        }
    }
}

bool get_int_prop(const Object* o, const char* name, int32_t* out) {
    if (!o || !o->props || !o->cls) return false;
    const Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Int || p->array_dim < 1) return false;
    std::memcpy(out, o->props + p->offset, sizeof(int32_t));
    return true;
}

bool get_bool_prop(const Object* o, const char* name, bool* out) {
    if (!o || !o->props || !o->cls) return false;
    const Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Bool) return false;
    *out = bool_get(p, o->props + p->offset);
    return true;
}

bool get_name_prop(const Object* o, const char* name, Name* out) {
    if (!o || !o->props || !o->cls) return false;
    const Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Name) return false;
    std::memcpy(out, o->props + p->offset, sizeof(Name));
    return true;
}

struct ParsedTextureProps {
    int32_t size_x = -1;
    int32_t size_y = -1;
    int32_t mip_tail = -1;
    uint8_t format_index = 0xFF;
    bool has_format_name = false;
    bool srgb = false;
    std::string format_name;
    std::string cache_name;
};

// Reads the same tagged list instance.cpp parses, but only the six values the
// native tail and container need. This keeps the texture path independent of
// whether a class was linked and instantiated (the six LightMapTexture2D
// exports are skipped by the instancer).
bool read_texture_props(Package& pkg, Reader& r, ParsedTextureProps* out, std::string* error) {
    for (int guard = 0; guard < 100000; ++guard) {
        const Name tag_name = pkg.read_name(r);
        if (!r.ok()) {
            if (error) *error = "property tag read failed";
            return false;
        }
        if (tag_name.none()) return true;
        const Name tag_type = pkg.read_name(r);
        const int32_t size = r.i32();
        r.i32();  // ArrayIndex
        if (!r.ok() || size < 0) {
            if (error) *error = "bad property tag";
            return false;
        }
        bool bool_value = false;
        const std::string type = names().str(tag_type);
        if (type == "StructProperty") {
            pkg.read_name(r);
        } else if (type == "BoolProperty") {
            bool_value = pkg.summary().is_me() ? r.u32() != 0 : r.u8() != 0;
        } else if (type == "ByteProperty" && !pkg.summary().is_me()) {
            pkg.read_name(r);  // EnumName
        }
        if (!r.ok() || size_t(size) > r.remaining()) {
            if (error) *error = "property value past the export body";
            return false;
        }
        const size_t start = r.pos();
        const std::string name = names().str(tag_name);
        if (name == "SizeX" && type == "IntProperty" && size == 4) {
            out->size_x = r.i32();
        } else if (name == "SizeY" && type == "IntProperty" && size == 4) {
            out->size_y = r.i32();
        } else if (name == "MipTailBaseIdx" && type == "IntProperty" && size == 4) {
            out->mip_tail = r.i32();
        } else if (name == "SRGB" && type == "BoolProperty") {
            out->srgb = bool_value;
        } else if (name == "TextureFileCacheName" && type == "NameProperty" && size >= 8) {
            out->cache_name = names().str(pkg.read_name(r));
        } else if (name == "Format" && type == "ByteProperty") {
            if (size >= 8) {
                out->format_name = names().str(pkg.read_name(r));
                out->has_format_name = true;
            } else if (size == 1) {
                out->format_index = r.u8();
            }
        }
        r.seek(start + size_t(size));
    }
    if (error) *error = "property tag list too long";
    return false;
}

bool find_format_prop(const Object* o, TextureFormat* out, std::string* error) {
    if (!o || !o->props || !o->cls) return false;
    const Property* p = o->cls->find_prop(names().make("Format"));
    if (!p || p->pk != PropKind::Byte) {
        if (error) *error = "no Format property";
        return false;
    }
    const uint8_t index = *(o->props + p->offset);
    if (!p->ref || p->ref->kind != ObjKind::Enum) {
        if (error) *error = "Format has no Enum type";
        return false;
    }
    const auto* en = static_cast<const Enum*>(p->ref);
    if (size_t(index) >= en->values.size()) {
        if (error) *error = "Format enum index out of range";
        return false;
    }
    const std::string fmt = names().str(en->values[index]);
    *out = texture_format_from_name(fmt);
    if (*out == TextureFormat::Unknown) {
        if (error) *error = "unsupported texture format " + fmt;
        return false;
    }
    return true;
}

// Size of an inline FCompressedChunk at r.pos(), header and block table
// included. Used only to step over data; the actual read happens later.
size_t inline_chunk_size(Reader& r) {
    const size_t start = r.pos();
    const uint32_t tag = r.u32();
    r.i32();  // block size
    const int32_t compressed = r.i32();
    const int32_t uncompressed = r.i32();
    if (!r.ok() || tag != kChunkTag || compressed < 0 || uncompressed < 0) return 0;
    int64_t csum = 0, usum = 0;
    while (csum < compressed && usum < uncompressed) {
        const int32_t c = r.i32();
        const int32_t u = r.i32();
        if (!r.ok() || c <= 0 || u <= 0) return 0;
        csum += c;
        usum += u;
    }
    if (csum != compressed || usum != uncompressed) return 0;
    return size_t(r.pos() - start) + size_t(compressed);
}

#ifdef AMR_TEXTURE_PS3_ZLIB
constexpr size_t kPs3Block = 65536;

size_t ps3_header_bytes(size_t bytes) {
    return 16 + 8 * ((bytes + kPs3Block - 1) / kPs3Block);
}

// Each block is its own zlib stream, except an incompressible block stored
// verbatim. Bound both the compressed table and the output by the DXT grid.
bool unpack_ps3_chunk(const std::vector<uint8_t>& raw, TextureMip& m) {
    const size_t bytes = size_t(m.bulk_count);
    const size_t header = ps3_header_bytes(bytes);
    if (raw.size() < header) return false;
    Reader r(raw.data(), raw.size(), true);
    if (r.u32() != kChunkTag || r.u32() != kPs3Block ||
        r.u32() != raw.size() - header || r.u32() != bytes) return false;
    m.data.resize(bytes);
    size_t pos = header;
    for (size_t off = 0; off < bytes; off += kPs3Block) {
        const size_t packed = r.u32(), plain = r.u32();
        if (!packed || packed > plain || packed > raw.size() - pos ||
            plain != std::min(kPs3Block, bytes - off)) return false;
        if (packed == plain) {
            std::memcpy(m.data.data() + off, raw.data() + pos, plain);
        } else {
            uLong in = packed;
            uLongf out = plain;
            if (uncompress2(m.data.data() + off, &out, raw.data() + pos, &in) != Z_OK ||
                in != packed || out != plain) return false;
        }
        pos += packed;
    }
    return pos == raw.size();
}

// RSX power-of-two pixel grids use Morton order, X bit first. For a
// rectangle the longer axis supplies the remaining high bits. A8R8G8B8
// is already stored as B,G,R,A bytes.
void unpack_ps3_pixels(const uint8_t* src, unsigned stride, TextureMip& m) {
    m.data.resize(size_t(m.bulk_count));
    const unsigned w = unsigned(m.width), h = unsigned(m.height);
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            unsigned index = 0;
            unsigned dest = 0;
            for (unsigned mask = 1; mask < w || mask < h; mask <<= 1) {
                if (mask < w) index |= unsigned((x & mask) != 0) << dest++;
                if (mask < h) index |= unsigned((y & mask) != 0) << dest++;
            }
            std::memcpy(m.data.data() + stride * (y * w + x), src + stride * index, stride);
        }
    }
}

bool read_ps3_mips(Reader& r, int32_t serial_offset, int32_t count, TextureCacheSet& caches,
                   int max_dim, TextureData& tex, std::string* error) {
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };
    const bool dxt = tex.format == TextureFormat::DXT1 || tex.format == TextureFormat::DXT5;
    const bool weights = tex.class_name == "TerrainWeightMapTexture";
    const bool power_of_two = !(tex.width & (tex.width - 1)) && !(tex.height & (tex.height - 1));
    if (weights || caches.platform() == TexturePlatform::PS3TerrainWeights) {
        if (!weights || tex.format != TextureFormat::A8R8G8B8 || count != 1 || !tex.tfc_name.empty())
            return fail("expected one inline CookedPS3 TerrainWeightMapTexture in PF_A8R8G8B8");
        if (power_of_two && tex.width != tex.height)
            return fail("unsupported rectangular power-of-two CookedPS3 weights");
    } else if (!dxt) {
        if (tex.format != TextureFormat::G8 && tex.format != TextureFormat::A8R8G8B8)
            return fail("unsupported CookedPS3 texture format");
        if (!power_of_two) return fail("CookedPS3 pixel grids require power-of-two dimensions");
    }
    // Xenon exports can have the same dimensions and byte counts. Require
    // the CookedPS3 marker for separately stored mip levels.
    if (tex.mip_tail_base_idx != 255)
        return fail("CookedPS3 requires MipTailBaseIdx 255");
    if (tex.width > 4096 || tex.height > 4096)
        return fail("oversized CookedPS3 texture");
    int w = tex.width, h = tex.height;
    bool stored = false;
    for (int32_t i = 0; i < count; ++i) {
        TextureMip m;
        m.flags = r.u32();
        m.bulk_count = r.i32();
        m.bulk_size = r.i32();
        m.bulk_offset = r.i32();
        const bool unused = m.flags == (kBulkStoreInSeparateFile | kBulkUnused);
        const bool external = m.flags == (kBulkStoreInSeparateFile | kBulkCompressedZlib);
        if (!r.ok() || (m.flags != 0 && (weights || (!unused && !external))))
            return fail("bad CookedPS3 mip flags");
        const size_t bytes = vita_texture_level_bytes(uint8_t(tex.format), w, h);
        const uint8_t* payload = r.here();
        if (unused) {
            if (stored || m.bulk_count != 0 || m.bulk_size != -1 || m.bulk_offset != -1)
                return fail("invalid CookedPS3 unused mip");
        } else {
            stored = true;
            if (m.bulk_count != int32_t(bytes) || m.bulk_offset < 0)
                return fail("CookedPS3 mip size or offset mismatch");
            if (external) {
                if (tex.tfc_name.empty() || m.bulk_size <= 0 ||
                    size_t(m.bulk_size) <= ps3_header_bytes(bytes) ||
                    size_t(m.bulk_size) > ps3_header_bytes(bytes) + bytes)
                    return fail("invalid CookedPS3 external mip");
                m.in_tfc = m.compressed = true;
            } else {
                m.data_offset = uint64_t(serial_offset) + r.pos();
                if (m.bulk_size != m.bulk_count || uint64_t(m.bulk_offset) != m.data_offset ||
                    bytes > r.remaining()) return fail("invalid CookedPS3 inline mip");
                r.skip(bytes);
            }
        }
        m.width = r.i32();
        m.height = r.i32();
        const int block = dxt ? 4 : 1;
        if (!r.ok() || m.width != std::max(block, w) || m.height != std::max(block, h))
            return fail("bad CookedPS3 mip dimensions");
        // DXT uses a minimum 4x4 physical grid. The VTX1 level records the
        // logical extent, so narrow images and the final 2x2/1x1 levels
        // remain distinct. The payload still contains complete BC blocks.
        m.width = w;
        m.height = h;
        if (!unused && (max_dim <= 0 || std::max(w, h) <= max_dim)) {
            if (external) {
                std::vector<uint8_t> raw;
                if (!caches.read(tex.tfc_name, m.bulk_offset, m.bulk_size, &raw, error)) return false;
                if (!unpack_ps3_chunk(raw, m)) return fail("invalid CookedPS3 zlib chunk");
            }
            if (!dxt && power_of_two) {
                const auto swizzled = std::move(m.data);
                unpack_ps3_pixels(external ? swizzled.data() : payload,
                                  tex.format == TextureFormat::G8 ? 1 : 4, m);
            } else if (!external) {
                m.data.assign(payload, payload + bytes);
            }
            if (tex.mips.empty()) tex.first_mip = i;
            tex.mips.push_back(std::move(m));
        }
        if (i + 1 < count && w == 1 && h == 1) return fail("too many CookedPS3 mips");
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
    if (tex.mips.empty()) return fail("no stored CookedPS3 mip after the cap");
    return true;
}
#endif

bool pc_lzo(const std::vector<uint8_t>& packed, TextureMip& mip, std::string* error) {
#ifdef ME_TEXTURE_LZO
    auto fail = [&](const char* why) { if (error) *error = why; return false; };
    Reader r(packed.data(), packed.size(), false);
    constexpr uint32_t block = 131072;
    if (r.u32() != kPackageTag || r.u32() != block) return fail("PC LZO chunk magic or block size");
    const auto payload = r.u32(), size = r.u32();
    if (!r.ok() || !size || size != uint32_t(mip.bulk_count)) return fail("PC LZO chunk extent");
    const auto count = (size + block - 1) / block;
    if (16ull + count * 8ull + payload != packed.size()) return fail("PC LZO payload extent");
    size_t offset = 16 + count * 8;
    mip.data.resize(size);
    for (uint32_t i = 0; i < count; ++i) {
        const auto n = r.u32(), raw = r.u32();
        if (!n || n > packed.size() - offset || raw != std::min(block, size - i * block))
            return fail("PC LZO block extent");
        lzo_uint actual = raw;
        if (lzo1x_decompress_safe(packed.data() + offset, n, mip.data.data() + i * block,
                                  &actual, nullptr) != LZO_E_OK || actual != raw)
            return fail("PC LZO block decode failed");
        offset += n;
    }
    return offset == packed.size() || fail("PC LZO payload trailing bytes");
#else
    if (error) *error = "external PC mips require host liblzo2-dev";
    return false;
#endif
}

bool read_pc_mips(Reader& r, const ExportEntry& ex, const Object& object, TextureCacheSet& caches,
                  int max_dim, TextureData& tex, std::string* error) {
    auto fail = [&](const char* why) { if (error) *error = why; return false; };
    if (tex.width > 16384 || tex.height > 16384 || ex.serial_offset < 0)
        return fail("PC texture dimensions or offset");
    const auto base = uint64_t(ex.serial_offset);
    if (r.u32() || r.u32() || r.u32()) return fail("PC SourceArt is not empty");
    const auto source = r.u32();
    if (source != base + r.pos()) return fail("PC SourceArt offset");
    const auto count = r.u32();
    if (!r.ok() || !count || count > 32) return fail("PC mip count");
    const auto info = format_info(tex.format);
    if (!info.bytes_per_block) return fail("PC texture format");
    const Object* owner = &object;
    // Walk local UE3 exports only. The next outer is the map's synthetic
    // package object, not the original .upk containing the bulk payload.
    for (int i = 0; owner->outer && owner->outer->package == object.package; ++i) {
        if (i == 64) return fail("PC texture outer chain");
        owner = owner->outer;
    }
    const auto name = names().str(owner->name);
    for (uint32_t i = 0; i < count; ++i) {
        TextureMip m;
        m.flags = r.u32();
        m.bulk_count = r.i32();
        m.bulk_size = r.i32();
        m.bulk_offset = r.i32();
        if (!r.ok() || (m.flags != 0 && m.flags != 0x10 && m.flags != 0x11) || m.bulk_offset < 0 ||
            m.bulk_count <= 0 || m.bulk_count > 1 << 28 || m.bulk_size <= 0 || m.bulk_size > 1 << 28)
            return fail("PC mip header");
        m.compressed = (m.flags & 0x10) != 0;
        const bool external = (m.flags & 1) != 0;  // else in this package, as the small pictures of the interface
        const auto* inline_data = r.here();
        if (!external) {
            m.data_offset = base + r.pos();
            if (m.data_offset != uint32_t(m.bulk_offset) || (!m.compressed && m.bulk_count != m.bulk_size) ||
                size_t(m.bulk_size) > r.remaining()) return fail("PC inline mip extent");
            r.skip(size_t(m.bulk_size));
        }
        m.width = r.i32();
        m.height = r.i32();
        if (!r.ok() || m.width != std::max(info.block_w, tex.width >> i) ||
            m.height != std::max(info.block_h, tex.height >> i) ||
            vita_texture_level_bytes(uint8_t(tex.format), m.width, m.height) != size_t(m.bulk_count))
            return fail("PC mip dimensions");
        if (max_dim > 0 && std::max(m.width, m.height) > max_dim && i + 1 < count) continue;
        if (m.compressed) {
            std::vector<uint8_t> bytes;
            if (!external) bytes.assign(inline_data, inline_data + m.bulk_size);
            if ((external && !caches.read(name, m.bulk_offset, m.bulk_size, &bytes, error)) ||
                !pc_lzo(bytes, m, error)) return false;
        } else m.data.assign(inline_data, inline_data + m.bulk_size);
        if (tex.mips.empty()) tex.first_mip = int(i);
        tex.mips.push_back(std::move(m));
    }
    tex.mip_tail_base_idx = -1;
    return r.remaining() == 0 || fail("unexpected PC mip tail");
}

bool class_is_texture(const Object* o) {
    if (!o || !o->cls) return false;
    for (const Struct* s = o->cls; s; s = s->super) {
        const std::string n = names().str(s->name);
        if (n == "Texture2D" || n == "LightMapTexture2D") return true;
    }
    return false;
}

}  // namespace

bool is_texture_object(const Object* object) { return class_is_texture(object); }

bool load_texture(Object* object, TextureCacheSet& caches, int max_dim, TextureData* out,
                  std::string* error) {
    if (!object || !out) return false;
    auto fail = [&](const std::string& s) {
        if (error) *error = s;
        return false;
    };
    if (!class_is_texture(object)) return fail("not a Texture2D");
    if (!object->package || object->export_index < 0 ||
        size_t(object->export_index) >= object->package->exports().size())
        return fail("texture object has no package export");

    Package& pkg = *object->package;
    const ExportEntry& ex = pkg.exports()[size_t(object->export_index)];
    if (ex.serial_size <= 0) return fail("empty texture export");
    const bool pc = pkg.summary().is_me();
    if (pc != (caches.platform() == TexturePlatform::GogPC)) return fail("texture profile mismatch");
    const bool ps3 = !pc && caches.platform() != TexturePlatform::Xenon;
    if (ps3 && !ps3_texture_support()) return fail("CookedPS3 requires host zlib support");
    if (ps3 && (ex.serial_size > 64 * 1024 * 1024 || ex.serial_offset < 0 ||
                uint64_t(ex.serial_offset) + size_t(ex.serial_size) > pkg.file_size()))
        return fail("invalid CookedPS3 texture export range");
    std::vector<uint8_t> body(size_t(ex.serial_size));
    if (!pkg.read_range(uint64_t(ex.serial_offset), body.data(), body.size()))
        return fail("cannot read the texture export body");

    Reader r(body.data(), body.size(), pkg.summary().big_endian());
    r.i32();  // NetIndex
    ParsedTextureProps parsed;
    if (!read_texture_props(pkg, r, &parsed, error)) return false;

    TextureData tex;
    tex.name = names().str(object->name);
    tex.path = object->path();
    tex.class_name = object->cls ? names().str(object->cls->name)
                                 : pkg.class_name_of_export(size_t(object->export_index));
    int32_t width = parsed.size_x, height = parsed.size_y;
    if ((width <= 0 || height <= 0) &&
        (!get_int_prop(object, "SizeX", &width) || !get_int_prop(object, "SizeY", &height)))
        return fail("SizeX/SizeY missing");
    if (width <= 0 || height <= 0) return fail("bad texture dimensions");
    int32_t tail = parsed.mip_tail;
    if (tail < 0) get_int_prop(object, "MipTailBaseIdx", &tail);
    bool srgb = parsed.srgb;
    if (!srgb) get_bool_prop(object, "SRGB", &srgb);
    tex.tfc_name = parsed.cache_name;
    if (tex.tfc_name.empty()) {
        Name cache_name;
        if (get_name_prop(object, "TextureFileCacheName", &cache_name))
            tex.tfc_name = names().str(cache_name);
    }
    if (tex.tfc_name == "None") tex.tfc_name.clear();

    if (parsed.has_format_name) {
        tex.format = texture_format_from_name(parsed.format_name);
        if (tex.format == TextureFormat::Unknown)
            return fail("unsupported texture format " + parsed.format_name);
    } else if (parsed.format_index != 0xFF) {
        tex.format = format_from_epixel(parsed.format_index);
        if (tex.format == TextureFormat::Unknown)
            return fail("unsupported EPixelFormat " + std::to_string(parsed.format_index));
    } else if (!find_format_prop(object, &tex.format, error)) {
        return false;
    }
    tex.width = width;
    tex.height = height;
    tex.mip_tail_base_idx = tail;
    tex.srgb = srgb;
    if (pc) {
        if (!read_pc_mips(r, ex, *object, caches, max_dim, tex, error)) return false;
        *out = std::move(tex);
        return true;
    }

    // SourceArt: empty in the cooked packages, but keep the reader aligned.
    const uint32_t source_flags = r.u32();
    const int32_t source_count = r.i32();
    r.i32();  // size on disk
    const int32_t source_offset = r.i32();
    if (!r.ok()) return fail("bad SourceArt header");
    if (!(source_flags & kBulkUnused) && source_count > 0 &&
        !(source_flags & kBulkStoreInSeparateFile) && !(source_flags & kBulkSeparateData)) {
        if (source_flags & kBulkCompressedMask) {
            const size_t n = inline_chunk_size(r);
            if (!n) return fail("bad inline SourceArt chunk");
            r.skip(n);
        } else {
            r.skip(size_t(source_count));
        }
    } else if (!(source_flags & kBulkUnused) && (source_flags & kBulkSeparateData)) {
        (void)source_offset;
    }

    const int32_t mip_count = r.i32();
    if (!r.ok() || mip_count <= 0 || mip_count > 64) return fail("bad mip count");

#ifdef AMR_TEXTURE_PS3_ZLIB
    if (ps3) {
        if (!read_ps3_mips(r, ex.serial_offset, mip_count, caches, max_dim, tex, error)) return false;
        *out = std::move(tex);
        return true;
    }
#endif

    struct Pending {
        TextureMip mip;
        size_t bytes_on_disk = 0;
    };
    std::vector<Pending> pending;
    pending.reserve(size_t(mip_count));
    for (int32_t i = 0; i < mip_count; ++i) {
        Pending p;
        p.mip.flags = r.u32();
        p.mip.bulk_count = r.i32();
        p.mip.bulk_size = r.i32();
        p.mip.bulk_offset = r.i32();
        if (!r.ok()) return fail("bad mip bulk header");
        p.mip.in_tfc = (p.mip.flags & kBulkStoreInSeparateFile) != 0;
        p.mip.compressed = (p.mip.flags & kBulkCompressedMask) != 0;
        if (!(p.mip.flags & kBulkUnused)) {
            if (p.mip.in_tfc) {
                if (p.mip.bulk_offset < 0 || p.mip.bulk_size < 0)
                    return fail("bad TFC mip offset");
            } else if (p.mip.flags & kBulkSeparateData) {
                if (p.mip.bulk_offset < 0) return fail("bad separate mip offset");
                p.mip.data_offset = uint64_t(p.mip.bulk_offset);
                p.bytes_on_disk = size_t(p.mip.bulk_size);
            } else {
                p.mip.data_offset = uint64_t(ex.serial_offset) + r.pos();
                if (p.mip.compressed) {
                    const size_t n = inline_chunk_size(r);
                    if (!n) return fail("bad inline compressed mip");
                    p.bytes_on_disk = n;
                    r.skip(n);
                } else {
                    if (p.mip.bulk_count < 0) return fail("bad inline mip size");
                    p.bytes_on_disk = size_t(p.mip.bulk_count);
                    r.skip(size_t(p.mip.bulk_count));
                }
            }
        }
        p.mip.width = r.i32();
        p.mip.height = r.i32();
        if (!r.ok() || p.mip.width <= 0 || p.mip.height <= 0)
            return fail("bad mip dimensions");
        pending.push_back(std::move(p));
    }

    for (Pending& p : pending) {
        TextureMip& m = p.mip;
        if (m.flags & kBulkUnused) continue;
        if (max_dim > 0 && std::max(m.width, m.height) > max_dim) continue;
        const FormatInfo info = format_info(tex.format);
        if (info.bytes_per_block == 0) return fail("unsupported format for tiling");
        // The sub-16 levels are packed into the last stored tile, not stored
        // as independent mip records.
        if (m.width < info.block_w || m.height < info.block_h) continue;
        if (info.block_w == 4 && (m.width < 4 || m.height < 4)) continue;

        std::vector<uint8_t> raw;
        if (m.in_tfc) {
            if (tex.tfc_name.empty()) return fail("mip names a TFC but the texture has none");
            if (!caches.read(tex.tfc_name, m.bulk_offset, m.bulk_size, &raw, error))
                return false;
        } else {
            if (p.bytes_on_disk == 0) continue;
            if (m.data_offset + p.bytes_on_disk > pkg.file_size())
                return fail("mip data past the package end");
            raw.resize(p.bytes_on_disk);
            if (!pkg.read_range(m.data_offset, raw.data(), raw.size()))
                return fail("cannot read mip data");
        }

        std::vector<uint8_t> plain;
        if (m.compressed) {
            if (!decompress_bulk_chunk(raw.data(), raw.size(), size_t(m.bulk_count), &plain,
                                       error))
                return false;
        } else {
            if (raw.size() < size_t(m.bulk_count))
                return fail("mip data shorter than the bulk header says");
            plain = std::move(raw);
        }
        if (!untile_xbox360(plain.data(), plain.size(), m.width, m.height, tex.format,
                            &m.data))
            return fail("untile failed");
        swap_texture_words(m.data.data(), m.data.size(), tex.format);
        tex.mips.push_back(std::move(m));
    }

    if (tex.mips.empty()) return fail("no stored mips after the cap");
    int level = 0;
    int w = width, h = height;
    while (level < 32 && (w != tex.mips[0].width || h != tex.mips[0].height)) {
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
        ++level;
    }
    tex.first_mip = level;
    *out = std::move(tex);
    return true;
}

// EXT_texture_shared_exponent conversion: decoded before native filtering.
uint32_t encode_rgb9e5(float r, float g, float b) {
    auto finite_range=[](float v) { return !(v>=0) ? 0.0f : std::min(v,65408.0f); };
    float values[3]={finite_range(r),finite_range(g),finite_range(b)};
    const float peak=std::max({values[0],values[1],values[2]});
    if(peak==0)return 0;
    int exponent=0;
    std::frexp(peak,&exponent);
    exponent=std::max(0,exponent+15);
    float step=std::ldexp(1.0f,exponent-24);
    if(std::floor(peak/step+.5f)>=512) { ++exponent;step*=2; }
    uint32_t packed=uint32_t(exponent)<<27;
    for(int k=0;k<3;++k)packed|=uint32_t(std::floor(values[k]/step+.5f))<<(k*9);
    return packed;
}
void decode_rgb9e5(uint32_t packed,float* rgb) {
    const float step=std::ldexp(1.0f,int(packed>>27)-24);
    for(int k=0;k<3;++k)rgb[k]=float((packed>>(k*9))&511)*step;
}

bool decode_texture_mip_float(const TextureMip& mip, TextureFormat format,
                              std::vector<float>* rgba, std::string* error) {
    if(!rgba || mip.width<=0 || mip.height<=0)return false;
    const uint64_t count=uint64_t(mip.width)*mip.height*4;
    if(count>SIZE_MAX/sizeof(float))return false;
    const bool half=format==TextureFormat::RGBA16F, shared=format==TextureFormat::RGB9E5;
    if((half && count>mip.data.size()/2) || (shared && count>mip.data.size())) {
        if(error)*error="HDR mip is short";
        return false;
    }
    std::vector<float> result(size_t(count),0);
    if(format==TextureFormat::RGBA16F) {
        for(size_t i=0;i<size_t(count);++i) {
            result[i]=half_to_float(uint16_t(mip.data[i*2])|(uint16_t(mip.data[i*2+1])<<8));
            if(!std::isfinite(result[i])){if(error)*error="nonfinite RGBA16F texel";return false;}
        }
    } else if(shared) {
        for(size_t i=0;i<size_t(count)/4;++i) {
            const uint8_t* p=mip.data.data()+i*4;
            const uint32_t word=uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
            decode_rgb9e5(word,result.data()+i*4);result[i*4+3]=1;
        }
    } else {
        std::vector<uint8_t> bytes;
        if(!decode_texture_mip(mip,format,&bytes,error))return false;
        for(size_t i=0;i<bytes.size();++i)result[i]=bytes[i]/255.0f;
    }
    *rgba=std::move(result);return true;
}

bool decode_texture_mip(const TextureMip& mip, TextureFormat format,
                        std::vector<uint8_t>* rgba, std::string* error) {
    if (!rgba || mip.width <= 0 || mip.height <= 0) return false;
    const size_t pixels = size_t(mip.width) * size_t(mip.height);
    rgba->assign(pixels * 4, 255);
    if (format == TextureFormat::RGBA16F || format == TextureFormat::RGB9E5) {
        std::vector<float> values;
        if(!decode_texture_mip_float(mip,format,&values,error))return false;
        for(size_t i=0;i<values.size();++i)(*rgba)[i]=uint8_t(std::clamp(values[i]*255.0f,0.0f,255.0f));
        return true;
    }
    if (format == TextureFormat::G8) {
        if (mip.data.size() < pixels) {
            if (error) *error = "G8 mip is short";
            return false;
        }
        for (size_t i = 0; i < pixels; ++i) {
            const uint8_t v = mip.data[i];
            (*rgba)[i * 4 + 0] = v;
            (*rgba)[i * 4 + 1] = v;
            (*rgba)[i * 4 + 2] = v;
            (*rgba)[i * 4 + 3] = 255;
        }
        return true;
    }
    if (format == TextureFormat::A8R8G8B8 || format == TextureFormat::B8G8R8A8) {
        if (mip.data.size() < pixels * 4) {
            if (error) *error = "32-bit mip is short";
            return false;
        }
        for (size_t i = 0; i < pixels; ++i) {
            const uint8_t* s = mip.data.data() + i * 4;
            uint8_t* d = rgba->data() + i * 4;
            if (format == TextureFormat::A8R8G8B8) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = s[3];
            } else {
                d[0] = s[1];
                d[1] = s[2];
                d[2] = s[3];
                d[3] = s[0];
            }
        }
        return true;
    }
    if (format != TextureFormat::DXT1 && format != TextureFormat::DXT3 &&
        format != TextureFormat::DXT5) {
        if (error) *error = "unsupported decode format";
        return false;
    }
    const int blocks_x = (mip.width + 3) / 4;
    const int blocks_y = (mip.height + 3) / 4;
    const size_t need = size_t(blocks_x) * size_t(blocks_y) *
                        (format == TextureFormat::DXT1 ? 8u : 16u);
    if (mip.data.size() < need) {
        if (error) *error = "DXT mip is short";
        return false;
    }
    size_t pos = 0;
    for (int by = 0; by < blocks_y; ++by) {
        for (int bx = 0; bx < blocks_x; ++bx) {
            decode_dxt_block(mip.data.data() + pos, format, bx, by, mip.width, mip.height,
                             rgba);
            pos += format == TextureFormat::DXT1 ? 8 : 16;
        }
    }
    return true;
}

void TextureCacheSet::add_pc_owner(const std::string& stem, const std::string& path) {
    auto entry = pc_owners_.emplace(NameTable::lower(stem), path);
    if (!entry.second && entry.first->second != path) entry.first->second.clear();
}

bool TextureCacheSet::read(const std::string& cache_name, int32_t offset, int32_t size,
                           std::vector<uint8_t>* out, std::string* error) const {
    if (!out || cache_name.empty() || offset < 0 || size < 0) {
        if (error) *error = "bad TFC read";
        return false;
    }
    std::string path = dir_;
    if (!path.empty() && path.back() != '/') path += '/';
    if (platform_ == TexturePlatform::GogPC) {
        const auto owner = pc_owners_.find(NameTable::lower(cache_name));
        if (owner == pc_owners_.end() || owner->second.empty()) {
            if (error) *error = "missing or ambiguous PC mip owner: " + cache_name;
            return false;
        }
        path = owner->second;
    } else if (platform_ == TexturePlatform::PS3) {
        // Disc files use uppercase names even on case-sensitive hosts.
        for (char c : cache_name) {
            if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
            if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '_') {
                if (error) *error = "invalid CookedPS3 cache name";
                return false;
            }
            path += c;
        }
        path += ".TFC";
    } else {
        path += cache_name;
        if (path.size() < 4 || path.compare(path.size() - 4, 4, ".tfc") != 0) path += ".tfc";
    }
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    if ((platform_ == TexturePlatform::PS3 || platform_ == TexturePlatform::GogPC) &&
        (std::fseek(f, 0, SEEK_END) != 0 || std::ftell(f) < int64_t(offset) + size)) {
        std::fclose(f);
        if (error) *error = "external mip outside " + path;
        return false;
    }
    if (std::fseek(f, long(offset), SEEK_SET) != 0) {
        std::fclose(f);
        if (error) *error = "seek failed in " + path;
        return false;
    }
    out->resize(size_t(size));
    const size_t got = size ? std::fread(out->data(), 1, size_t(size), f) : 0;
    std::fclose(f);
    if (got != size_t(size)) {
        if (error) *error = "short read from " + path;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Offline container
// ---------------------------------------------------------------------------

namespace {

void put_u16(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x & 0xFF));
    v->push_back(uint8_t(x >> 8));
}

uint16_t get_u16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

uint32_t get_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}

// The cooker stores every mip below 16 texels in one last tile and records its
// index as MipTailBaseIdx. That tile is not an image: it decodes to flat black
// (an all-zero payload in this cook), and a GPU that samples it returns black.
// A real level of a real texture is never all zero, so an all-zero trailing
// payload identifies the tile in a container written before the container
// writer below stopped emitting it.
bool all_zero_payload(const std::vector<uint8_t>& data) {
    for (uint8_t b : data)
        if (b) return false;
    return true;
}

// Levels a GPU may sample: everything above the packed tail tile.
size_t usable_mip_levels(const TextureData& tex) {
    size_t levels = tex.mips.size();
    if (tex.mip_tail_base_idx >= 0 && tex.first_mip >= 0) {
        const int relative = tex.mip_tail_base_idx - tex.first_mip;
        if (relative > 0 && size_t(relative) < levels) levels = size_t(relative);
    }
    while (levels > 1 && all_zero_payload(tex.mips[levels - 1].data)) --levels;
    return levels;
}

}  // namespace

bool write_vita_texture(const TextureData& tex, const std::string& path,
                        std::string* error) {
    if (tex.mips.empty()) {
        if (error) *error = "texture has no mips";
        return false;
    }
    if (tex.name.size() > 0xFFFF || tex.mips.size() > 64 || tex.width > 0xFFFF ||
        tex.height > 0xFFFF) {
        if (error) *error = "texture does not fit the container header";
        return false;
    }
    // Stop before the cooker's packed tail tile (see usable_mip_levels): a GPU
    // sampling it would read black, which is what made Alice's eyes, and every
    // distant surface, a dark socket.
    const size_t levels = usable_mip_levels(tex);
    std::vector<uint8_t> image;
    image.insert(image.end(), {'V', 'T', 'X', '1'});
    put_u16(&image, 1);
    image.push_back(uint8_t(tex.format));
    image.push_back(tex.storage_flags());
    put_u16(&image, uint16_t(tex.mips[0].width));
    put_u16(&image, uint16_t(tex.mips[0].height));
    put_u16(&image, uint16_t(levels));
    put_u16(&image, uint16_t(tex.name.size()));
    put_u16(&image, uint16_t(tex.width));
    put_u16(&image, uint16_t(tex.height));
    put_u16(&image, uint16_t(tex.first_mip));
    put_u16(&image, 0);
    image.insert(image.end(), tex.name.begin(), tex.name.end());

    const size_t table = image.size();
    const size_t data_start = (table + levels * 16 + 15) / 16 * 16;
    size_t data = data_start;
    std::vector<uint32_t> offsets(levels), sizes(levels);
    for (size_t i = 0; i < levels; ++i) {
        const TextureMip& m = tex.mips[i];
        if (m.width <= 0 || m.height <= 0 || m.data.empty()) {
            if (error) *error = "empty mip in the container";
            return false;
        }
        data = (data + 15) / 16 * 16;
        if (data > 0xFFFFFFFFu || m.data.size() > 0xFFFFFFFFu) {
            if (error) *error = "container offset overflow";
            return false;
        }
        offsets[i] = uint32_t(data);
        sizes[i] = uint32_t(m.data.size());
        data += m.data.size();
    }
    if (data > 0xFFFFFFFFu) {
        if (error) *error = "container too large";
        return false;
    }
    image.resize(data, 0);
    for (size_t i = 0; i < levels; ++i) {
        const TextureMip& m = tex.mips[i];
        uint8_t* e = image.data() + table + i * 16;
        const uint32_t off = offsets[i], size = sizes[i];
        for (int b = 0; b < 4; ++b) e[b] = uint8_t((off >> (8 * b)) & 0xFF);
        for (int b = 0; b < 4; ++b) e[4 + b] = uint8_t((size >> (8 * b)) & 0xFF);
        e[8] = uint8_t(m.width & 0xFF);
        e[9] = uint8_t(m.width >> 8);
        e[10] = uint8_t(m.height & 0xFF);
        e[11] = uint8_t(m.height >> 8);
        for (int b = 12; b < 16; ++b) e[b] = 0;
        std::memcpy(image.data() + off, m.data.data(), m.data.size());
    }

    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const size_t wrote = std::fwrite(image.data(), 1, image.size(), f);
    std::fclose(f);
    if (wrote != image.size()) {
        if (error) *error = "short write to " + path;
        return false;
    }
    return true;
}

bool read_vita_texture(const std::string& path, TextureData* tex, std::string* error) {
    if (!tex) return false;
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    for (;;) {
        const size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n) d.insert(d.end(), buf, buf + n);
        if (n < sizeof buf) break;
    }
    std::fclose(f);
    if (d.size() < 24 || std::memcmp(d.data(), "VTX1", 4) != 0) {
        if (error) *error = "bad VTX1 header";
        return false;
    }
    const uint16_t version = get_u16(&d[4]);
    const uint16_t name_len = get_u16(&d[14]);
    const uint16_t mip_count = get_u16(&d[12]);
    if (version != 1 || mip_count == 0 || mip_count > 64 || d[6] < 1 || d[6] > 8 ||
        24 + size_t(name_len) + size_t(mip_count) * 16 > d.size()) {
        if (error) *error = "bad VTX1 fields";
        return false;
    }
    TextureData t;
    t.format = TextureFormat(d[6]);
    t.srgb = (d[7] & 1) != 0;
    t.hardware_srgb = (d[7] & 5) == 5;
    t.clamp_v = (d[7] & 2) != 0;
    t.width = get_u16(&d[16]);
    t.height = get_u16(&d[18]);
    t.first_mip = get_u16(&d[20]);
    t.name.assign(reinterpret_cast<const char*>(d.data() + 24), name_len);
    const size_t table = 24 + size_t(name_len);
    for (int i = 0; i < int(mip_count); ++i) {
        const uint8_t* e = d.data() + table + size_t(i) * 16;
        TextureMip m;
        const uint32_t off = get_u32(e);
        const uint32_t size = get_u32(e + 4);
        m.width = get_u16(e + 8);
        m.height = get_u16(e + 10);
        if (off > d.size() || size > d.size() || size_t(off) + size > d.size() ||
            m.width <= 0 || m.height <= 0) {
            if (error) *error = "bad VTX1 mip entry";
            return false;
        }
        m.data.assign(d.begin() + off, d.begin() + off + size);
        t.mips.push_back(std::move(m));
    }
    // Drop the packed tail tile a container written before the writer skipped
    // it still lists: the GPU must never sample it (see usable_mip_levels).
    while (t.mips.size() > 1 && all_zero_payload(t.mips.back().data)) t.mips.pop_back();
    *tex = std::move(t);
    return true;
}

size_t vita_texture_level_bytes(uint8_t format, int width, int height) {
    if (width <= 0 || height <= 0) return 0;
    const size_t block_w = size_t((width + 3) / 4);
    const size_t block_h = size_t((height + 3) / 4);
    switch (format) {
        case 1: return block_w * block_h * 8;
        case 2:
        case 3: return block_w * block_h * 16;
        case 4:
        case 5: return size_t(width) * size_t(height) * 4;
        case 6: return size_t(width) * size_t(height);
        case 7: return size_t(width) * size_t(height) * 8;
        case 8: return size_t(width) * size_t(height) * 4;
        default: return 0;
    }
}

bool vita_texture_mip_capable(uint8_t format) {
    // DXT1/DXT3/DXT5, A8R8G8B8, B8G8R8A8 and G8 are plain grids. The RGB9E5 and
    // RGBA16F containers are per-component chart atlases (docs/LIGHTING.md).
    return format >= 1 && format <= 6;
}

bool vita_texture_scene_chain(const VitaTextureChain& chain, bool mips) {
    return mips && chain.levels.size() > 1 && vita_texture_mip_capable(chain.format);
}

size_t vita_texture_scene_arena_bytes(const VitaTextureChain& chain, bool mips) {
    if (chain.levels.empty()) return 0;
    if (vita_texture_scene_chain(chain, mips)) return chain.chain_bytes;
    return (size_t(chain.levels.front().bytes) + 15) / 16 * 16;
}

bool scan_vita_texture_chain(const std::string& path, VitaTextureChain* chain,
                             std::string* error) {
    if (!chain) return false;
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    uint8_t h[24];
    if (std::fread(h, 1, sizeof h, f) != sizeof h || std::memcmp(h, "VTX1", 4) != 0) {
        std::fclose(f);
        if (error) *error = "not a VTX1 file: " + path;
        return false;
    }
    const uint16_t version = get_u16(&h[4]);
    const uint16_t mip_count = get_u16(&h[12]);
    const uint16_t name_len = get_u16(&h[14]);
    const uint8_t format = h[6];
    if (version != 1 || mip_count == 0 || mip_count > 64 || format < 1 || format > 8) {
        std::fclose(f);
        if (error) *error = "bad VTX1 fields: " + path;
        return false;
    }
    const long table = 24 + long(name_len);
    std::vector<uint8_t> entries(size_t(mip_count) * 16);
    long file_size = 0;
    bool read_ok = std::fseek(f, table, SEEK_SET) == 0 &&
                   std::fread(entries.data(), 1, entries.size(), f) == entries.size() &&
                   std::fseek(f, 0, SEEK_END) == 0 && (file_size = std::ftell(f)) > 0;
    // The cooker's packed tail tile is the last level of a container written
    // before write_vita_texture skipped it: all-zero payload, never sampled.
    bool drop_tail = false;
    if (read_ok && mip_count > 1) {
        const uint8_t* last = entries.data() + size_t(mip_count - 1) * 16;
        const uint32_t at = get_u32(last);
        const uint32_t bytes = get_u32(last + 4);
        std::vector<uint8_t> payload;
        if (bytes > 0 && size_t(bytes) <= 4096 && size_t(at) + bytes <= size_t(file_size) &&
            std::fseek(f, long(at), SEEK_SET) == 0) {
            payload.resize(bytes);
            if (std::fread(payload.data(), 1, payload.size(), f) == payload.size())
                drop_tail = all_zero_payload(payload);
        }
    }
    std::fclose(f);
    if (!read_ok || file_size < table + long(entries.size())) {
        if (error) *error = "short VTX1 mip table: " + path;
        return false;
    }
    VitaTextureChain c;
    c.format = format;
    c.flags = h[7];
    size_t previous_end = size_t(table) + entries.size();
    const size_t usable = drop_tail ? size_t(mip_count) - 1 : size_t(mip_count);
    for (size_t i = 0; i < usable; ++i) {
        const uint8_t* e = entries.data() + i * 16;
        VitaTextureLevel level;
        level.width = int(get_u16(e + 8));
        level.height = int(get_u16(e + 10));
        level.bytes = get_u32(e + 4);
        const size_t at = size_t(get_u32(e));
        const size_t expect = vita_texture_level_bytes(format, level.width, level.height);
        if (level.width <= 0 || level.height <= 0 || level.bytes == 0 ||
            (expect != 0 && expect != level.bytes) || at % 16 != 0 || at < previous_end ||
            at + size_t(level.bytes) > size_t(file_size)) {
            if (error) {
                *error = "bad VTX1 mip level " + std::to_string(i) + " " +
                         std::to_string(level.width) + "x" + std::to_string(level.height) +
                         " " + std::to_string(level.bytes) + " B in " + path;
            }
            return false;
        }
        previous_end = at + size_t(level.bytes);
        c.payload_bytes += size_t(level.bytes);
        c.chain_bytes += (size_t(level.bytes) + 15) / 16 * 16;
        c.levels.push_back(level);
    }
    c.file_bytes = previous_end;
    *chain = std::move(c);
    return true;
}

}  // namespace amr
