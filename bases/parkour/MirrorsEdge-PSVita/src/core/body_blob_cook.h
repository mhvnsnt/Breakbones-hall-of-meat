// Cook of the AMB1 body blob (see body_blob.h for the format and why).
//
// Host only, and deterministic: the same package bytes, core revision and pack
// id always produce the same .amb bytes. The cook walks every export once and
// asks the package reader for the bytes it would serve -- a field's whole body
// or an instance's tagged prefix -- so the blob cannot disagree with the file
// path about what a parser sees.
#pragma once

#include <cstdint>
#include <string>

namespace amr {

struct BodyCookInfo {
    std::string name;
    uint64_t source_bytes = 0;
    uint64_t raw[3] = {};     // tables+index, fields, prefixes
    uint64_t stored[3] = {};
    uint32_t blocks[3] = {};
    uint32_t exports = 0;
    uint32_t wholes = 0;      // section 1 entries
    uint32_t prefixes = 0;    // section 2 entries
    uint32_t none = 0;        // exports without a body
    uint64_t file_bytes = 0;
    std::string sha256;       // of the bytes written (or that would be)
};

// Cooks one package. `pack_id` is 64 ASCII hex, or empty for an unbound draft
// (the stage tool binds it to the staged pack). `revision` empty means the
// compiled core revision. `write` false computes the bytes and digest only.
bool body_cook_package(const std::string& upk_path, const std::string& pack_id,
                       const std::string& revision, const std::string& out_path, bool write,
                       BodyCookInfo* info, std::string* error);

}  // namespace amr
