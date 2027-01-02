#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "image.h"

namespace amr {
class Linker;
class Package;

namespace sphinx {

struct CompileResult {
    std::shared_ptr<const Image> image;
    std::string error;
};

// Run after instantiation and default inheritance, before publishing a level
// to the AI. An optional pawn-class filter builds a family-only projection for
// measurement, excluding shared world-level configuration.
CompileResult compile_level(const Linker& linker, const Package& level,
                            std::string_view pawn_class = {});

}  // namespace sphinx
}  // namespace amr
