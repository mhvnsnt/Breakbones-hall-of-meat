#pragma once
#include <cstdint>
#include <vector>

// Decodes GX vertex streams (VCD/VAT, direct and indexed attributes) into a
// fixed host layout consumed by the generated vertex shaders.
namespace vtxload {

struct HostVertex {
    float pos[3];
    float nrm[3];
    float binrm[3];
    float tangent[3];
    uint8_t col[2][4];
    float tex[8][2];
    uint8_t mtx[12];  // [0] position/normal matrix row, [1..8] texture matrix rows
};
static_assert(sizeof(HostVertex) == 4 * 12 + 8 + 64 + 12, "layout");

struct Present {
    bool nrm, nbt, col[2], tex[8];
};

// Decodes `count` vertices into out[0..count) and reports which attributes
// the stream carries.
void load(const uint8_t* data, uint32_t count, int vat, HostVertex* out, Present& present);

// Everything the decoded vertices depend on besides the stream itself: a hash
// of the format registers, and the parts of the indexed arrays that `count`
// vertices of the stream refer to (guest physical address, bytes).
uint64_t format_key(int vat);
struct Range { uint32_t addr, len; };
int array_ranges(const uint8_t* data, uint32_t count, int vat, Range out[12]);  // -1: not cacheable

}  // namespace vtxload
