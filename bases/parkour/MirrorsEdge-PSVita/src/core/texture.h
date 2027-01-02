// Reads the cooked native tail of UE3 Texture2D/LightMapTexture2D exports:
// the mip table, FByteBulkData headers, texture file cache (TFC) fetches and
// LZX decompression, the Xbox 360 (Xenos) tiling, and the big-endian to
// little-endian block swap. Also writes and reads the offline Vita container.
//
// The serialised layout is the one UE Viewer reads for package version 690
// (MIT, Unreal/UnrealMaterial/UnTexture3.cpp and UnCoreSerialize.cpp):
//
//   tagged properties (parsed by instance.cpp), then
//   SourceArt        FByteBulkData   (flags,count,size,offset)
//   mip count        int32
//   per mip          FByteBulkData, then SizeX, SizeY
//   TextureFileCacheGuid 16 bytes
//   CachedPVRTC mips, CachedATITC/CachedETC for newer versions
//
// FByteBulkData is flags, element count, size on disk, offset (all int32).
// Flags: 0x01 separate file (TFC), 0x02 zlib, 0x10 LZO, 0x20 unused,
// 0x40 separate data in the same package, 0x80 LZX.
//
// The tiling address is XGAddress2DTiledOffset() from the Xbox 360 XDK as
// reproduced by UE Viewer (Unreal/UnrealMaterial/UnTexture.cpp,
// GetXbox360TiledOffset); the same function is documented in public Xbox 360
// tiling notes. It is used here with the documented DXT/G8 alignment.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "objects.h"
#include "package.h"

namespace amr {

enum class TextureFormat : uint8_t {
    Unknown = 0,
    DXT1,
    DXT3,
    DXT5,
    A8R8G8B8,
    B8G8R8A8,
    G8,
    RGBA16F, // offline linear HDR reference, native GXM F16x4
    RGB9E5,  // offline shared-exponent irradiance, native GXM SE5M9M9M9
};

const char* texture_format_name(TextureFormat f);
TextureFormat texture_format_from_name(const std::string& name);

struct TextureMip {
    int width = 0;
    int height = 0;
    uint32_t flags = 0;
    int32_t bulk_count = 0;    // uncompressed bytes in the bulk
    int32_t bulk_size = 0;     // bytes on disk
    int32_t bulk_offset = 0;   // TFC offset, or package offset for kSeparateData
    bool in_tfc = false;
    bool compressed = false;
    uint64_t data_offset = 0;  // absolute package offset for inline data
    std::vector<uint8_t> data; // untiled, little-endian blocks
};

struct TextureData {
    std::string name;      // export name
    std::string path;      // Package.Outer.Name
    std::string class_name;
    TextureFormat format = TextureFormat::Unknown;
    int width = 0;         // original texture size from the properties
    int height = 0;
    int mip_tail_base_idx = -1;
    bool srgb = false;
    bool clamp_v = false;
    bool hardware_srgb = false;
    // VTX1 bit 0 marks colour. Bit 2 selects hardware sRGB instead of the legacy shader.
    bool shader_gamma() const { return srgb && !hardware_srgb; }
    uint8_t storage_flags() const { return uint8_t(srgb | (clamp_v << 1) | (hardware_srgb << 2)); }
    std::string tfc_name;  // "None" for inline
    int first_mip = 0;     // level of mips[0] in the original chain
    std::vector<TextureMip> mips;  // stored mips only, largest first
};

// CookedPS3 is opt-in and requires a host build with zlib. The mesh cooker
// has a separate mode for single-level, inline terrain weight maps.
enum class TexturePlatform { Xenon, PS3, PS3TerrainWeights, GogPC };
bool ps3_texture_support();

// One folder of <Name>.tfc caches. read() returns the raw bytes at an offset;
// decompression is done by load_texture().
class TextureCacheSet {
public:
    explicit TextureCacheSet(std::string dir, TexturePlatform platform = TexturePlatform::Xenon)
        : dir_(std::move(dir)), platform_(platform) {}
    bool read(const std::string& cache_name, int32_t offset, int32_t size,
              std::vector<uint8_t>* out, std::string* error) const;
    // Original PC .upk files, not the expanded level packages. Duplicate
    // basenames remain ambiguous instead of depending on directory order.
    void add_pc_owner(const std::string& stem, const std::string& path);
    const std::string& dir() const { return dir_; }
    TexturePlatform platform() const { return platform_; }

private:
    std::string dir_;
    TexturePlatform platform_;
    std::map<std::string, std::string> pc_owners_;
};

// Reads one texture object (class Texture2D or LightMapTexture2D) whose tagged
// properties were already instantiated. `max_dim` keeps mips whose larger
// dimension is <= max_dim (0 keeps all). Mips flagged unused are skipped; the
// Xenon sub-16 texel mips packed into the last tile are skipped. CookedPS3
// has independent levels, linear DXT1/5 blocks and Morton-ordered G8/BGRA
// pixels. Terrain weights with non-power-of-two dimensions are linear.
bool load_texture(Object* object, TextureCacheSet& caches, int max_dim, TextureData* out,
                  std::string* error);

// True when the object's class is Texture2D or a subclass.
bool is_texture_object(const Object* object);

// Decodes one stored mip into RGBA8, top-down, 4 bytes per pixel.
bool decode_texture_mip(const TextureMip& mip, TextureFormat format,
                        std::vector<uint8_t>* rgba, std::string* error);

// RGB9_E5: unsigned 9-bit R/G/B mantissas, shared 5-bit exponent, R low.
// Components are clamped to [0,65408]; nearest rounding, no gamma encoding.
uint32_t encode_rgb9e5(float r, float g, float b);
void decode_rgb9e5(uint32_t packed, float* rgb);

// Float decoder preserves the HDR range of offline float textures.
bool decode_texture_mip_float(const TextureMip& mip, TextureFormat format,
                              std::vector<float>* rgba, std::string* error);

// Xenos 2D tiling address, in blocks of 2^log2_bpb bytes. x/y are block
// coordinates, width is the tile width in blocks. Public formula above.
uint32_t xbox360_tiled_offset(int x, int y, int width_in_blocks,
                              int log2_bytes_per_block);

// Copies the logical width x height blocks out of a Xenos-tiled buffer.
bool untile_xbox360(const uint8_t* src, size_t src_size, int width, int height,
                    TextureFormat format, std::vector<uint8_t>* out);

// Big-endian to little-endian conversion inside each block: 16-bit words for
// DXT, 32-bit words for A8R8G8B8/B8G8R8A8, nothing for G8.
void swap_texture_words(uint8_t* data, size_t size, TextureFormat format);

// UE3 FCompressedChunkHeader (tag 0x9E2A83C1, block size, compressed size,
// uncompressed size, then compressed/uncompressed pairs) holding LZX blocks.
bool decompress_bulk_chunk(const uint8_t* src, size_t src_size, size_t out_size,
                           std::vector<uint8_t>* out, std::string* error);

// LZX decoder for one block stream (window 2^17, the UE3 window for these
// packages). Exposed for the chunk reader and for tests.
bool lzx_decompress(const uint8_t* src, size_t src_size, size_t out_size,
                    std::vector<uint8_t>* out, std::string* error);

// Offline container: little-endian header + mip table + decoded blocks.
// Flags bit 0 selects sRGB, bit 1 clamps V at both ends of a baked gradient.
//   "VTX1", version u16, format u8, flags u8, base w/h u16,
//   mip count u16, name length u16, original w/h u16, first level u16,
//   reserved u16, name, mip table (offset,size,w,h,reserved) x count.
bool write_vita_texture(const TextureData& tex, const std::string& path, std::string* error);
bool read_vita_texture(const std::string& path, TextureData* tex, std::string* error);

// Payload bytes of one container level from its format and dimensions, or 0
// for a format the container never carries.
size_t vita_texture_level_bytes(uint8_t format, int width, int height);

// True for a container format whose levels are one image and may be sampled as
// a mip chain. The offline float reference (RGBA16F) and the irradiance atlas
// (RGB9E5) are charts packed with private one-texel gutters and a single stored
// level; a filtered level would average across chart owners and their scales.
bool vita_texture_mip_capable(uint8_t format);

// One stored level of a container: what the GPU must receive as one mip.
struct VitaTextureLevel {
    int width = 0;
    int height = 0;
    uint32_t bytes = 0;
};

// A container's stored chain as an uploader needs it, from the header and mip
// table alone (no payload read): the levels largest first, the chain size with
// every level on a 16-byte boundary (the alignment write_vita_texture pads
// level starts to), and the bytes the file itself occupies.
struct VitaTextureChain {
    uint8_t format = 0;
    uint8_t flags = 0;
    std::vector<VitaTextureLevel> levels;
    size_t payload_bytes = 0;  // sum of the level payloads
    size_t chain_bytes = 0;    // payloads, each rounded up to 16 B
    size_t file_bytes = 0;     // header, level-start padding and payload
};

bool scan_vita_texture_chain(const std::string& path, VitaTextureChain* chain,
                             std::string* error);

// The scene uploader's choice for one container: its whole chain when mips are
// enabled and the format is mip capable, otherwise the base level.
bool vita_texture_scene_chain(const VitaTextureChain& chain, bool mips);

// Bytes that container reserves in the renderer's arena under that choice: the
// chain total, or the base level on its 16-byte boundary.
size_t vita_texture_scene_arena_bytes(const VitaTextureChain& chain, bool mips);

}  // namespace amr
